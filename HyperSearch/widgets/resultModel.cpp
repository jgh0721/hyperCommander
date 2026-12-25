#include "stdafx.h"
#include "resultModel.hpp"

/// 모듈
#include "runtime/snippetRequests.hpp"

/// 고유 라이브러리
#include "UniqueLibs/quickFindHighlight.hpp"

/// 외부 라이브러리
#include <fmfilelist/FileRoles.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commoncontrols.h>
#include <wrl/client.h>

namespace hc::search
{
    // 셸에는 파일명 대신 확장자와 속성만 넘긴다. 네트워크·자리표시 파일을 열지 않는다.
    QIcon ShellIcon(QString Ext, bool Folder, int Pixels)
    {
        SHFILEINFOW Info{};
        const auto Name = "item." + Ext;
        if (!SHGetFileInfoW(reinterpret_cast<LPCWSTR>(Name.utf16()),Folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
            &Info,sizeof Info,SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX)) return {};
        Microsoft::WRL::ComPtr<IImageList> List;
        if (FAILED(SHGetImageList(Pixels <= 16 ? SHIL_SMALL : Pixels == 48 ? SHIL_EXTRALARGE : SHIL_LARGE,IID_PPV_ARGS(&List)))) return {};
        HICON Handle = nullptr;
        if (FAILED(List->GetIcon(Info.iIcon,ILD_TRANSPARENT,&Handle))) return {};
        const auto Icon = QIcon(QPixmap::fromImage(QImage::fromHICON(Handle)));
        DestroyIcon(Handle);
        return Icon;
    }

    QString ResultSize(quint64 Bytes)
    {
        if (Bytes < 1024) return QString::number(Bytes) + " B";
        const QStringList Units{"KB","MB","GB","TB"};
        double Value = Bytes / 1024.;
        int Unit = 0;
        while (Value >= 1024 && Unit+1 < Units.size()) { ++Unit; Value /= 1024; }
        return QString::number(Value,'f',2) + ' ' + Units[Unit];
    }

    ResultModel::ResultModel(const ResultCache& Cache, QObject* Parent)
        : QAbstractTableModel(Parent), icon_(ShellIcon), cache_(&Cache) {}

    void ResultModel::SetCache(const ResultCache& Cache)
    {
        replaced_ |= cache_ != &Cache;
        cache_ = &Cache;
    }

    void ResultModel::Sync(const Query& Input)
    {
        const int Rows = int(cache_->Rows().size());
        if (Input.Valid() && Input.content_ != query_.content_) {
            query_ = Input;
            emit headerDataChanged(Qt::Horizontal,Name,Path);
        }
        if (view_ != cache_->View() || replaced_) {
            replaced_ = false;
            view_ = cache_->View();
            beginResetModel();
            count_ = Rows;
            query_ = Input;
            endResetModel();
            return;
        }
        if (!Rows) {
            if (Input.Valid()) query_ = Input;
            if (!count_) return;
            beginResetModel();
            count_ = 0;
            endResetModel();
        } else if (Rows > count_) {
            if (!count_) query_ = Input;
            beginInsertRows({},count_,Rows-1);
            count_ = Rows;
            endInsertRows();
        }
    }

    QString ResultModel::Caption(int Column)
    {
        return QStringList{"이름","경로","크기","수정한 날짜","속성","PC"}.value(Column);
    }

    QString ResultModel::Heading(int Column, bool Two) const
    {
        if (Column == Name && Two) return Content() ? tr("이름 · 일치한 내용") : tr("이름 · 경로");
        return Content() && Column == Path ? tr("일치한 내용") : Caption(Column);
    }

    index::SnippetRow ResultModel::Snippet(int Row) const
    {
        const auto* Requests = snippets_.value(Source(Row));
        return Requests ? Requests->At(Row) : index::SnippetRow{};
    }

    QVariant ResultModel::headerData(int Section, Qt::Orientation Direction, int Role) const
    {
        if (Direction == Qt::Horizontal && Role == Qt::DisplayRole) return Heading(Section);
        return {};
    }

    QVariant ResultModel::data(const QModelIndex& Cell, int Role) const
    {
        using namespace fm::filelist;
        if (!Cell.isValid() || Cell.row() >= count_ || Cell.row() >= cache_->Rows().size()) return {};
        const auto& Row = cache_->Rows().at(Cell.row());
        const bool Folder = Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
        if (Role == Qt::ToolTipRole && Content()) return QDir::toNativeSeparators(Row.path_);
        if (Role == FilePathRole) return Row.path_;
        if (Role == IsDirRole) return Folder;
        if (Role == SecondLineRole || (Role == Qt::DisplayRole && Cell.column() == Path)) {
            if (Content()) return Snippet(Cell.row()).text_;
            const auto Slash = Row.path_.lastIndexOf('/');
            return QDir::toNativeSeparators(Row.path_.left(Slash == 2 ? 3 : Slash));
        }
        if (Role == ShellIcon24Role || Role == ShellIcon48Role) {
            const int Pixels = Role == ShellIcon24Role ? 24 : 48;
            const auto Ext = Folder ? QString{} : QFileInfo(Row.path_).suffix().toLower();
            const auto Key = QString::number(Pixels) + (Folder ? "/" : ".") + Ext;
            if (auto* Found = icons_.object(Key)) return *Found;
            const auto Icon = icon_(Ext,Folder,Pixels);
            icons_.insert(Key,new QIcon(Icon));
            return Icon;
        }
        if (Role != Qt::DisplayRole) return {};
        switch (Cell.column()) {
        case Name: return FileName(Row.path_);
        case Pc: return names_.value(Row.source_);
        case Size: return Folder ? tr("<폴더>") : ResultSize(Row.size_);
        case Modified: return QDateTime::fromMSecsSinceEpoch(qint64(Row.modified_/10000)-11644473600000LL).toString("yyyy-MM-dd HH:mm");
        case Attributes: {
            QString Flags("----");
            if (!Folder) {
                if (Row.attributes_ & FILE_ATTRIBUTE_READONLY) Flags[0] = 'r';
                if (Row.attributes_ & FILE_ATTRIBUTE_ARCHIVE) Flags[1] = 'a';
                if (Row.attributes_ & FILE_ATTRIBUTE_HIDDEN) Flags[2] = 'h';
                if (Row.attributes_ & FILE_ATTRIBUTE_SYSTEM) Flags[3] = 's';
            }
            return Flags;
        }
        default: return {};
        }
    }

    QList<Range> ResultModel::Matches(const QString& Text, bool Folder) const
    {
        QList<Range> Found, Merged;
        for (qsizetype I = -1; I < steps_.size(); ++I) {
            const auto& Search = I < 0 ? query_ : steps_[I];
            if (Search.content_) continue;
            const auto Flags = Search.options_;
            for (const auto& Term : Search.tokens_) {
                if (Term.negative_ || Term.value_.isEmpty()) continue;
                const bool Path = Term.key_ == "path" || Term.key_ == "parent";
                const bool Raw = Term.key_ == "regex" || (Flags & index::MatchRegex);
                if (Folder && !Path && !(Flags & index::MatchPath)) continue;
                if (!Term.key_.isEmpty() && !Path && !Raw && Term.key_ != "name" && Term.key_ != "ext") continue;
                auto Word = Term.value_;
                if (Word.startsWith('"') && Word.endsWith('"')) Word = Word.mid(1,Word.size()-2);
                if (!Raw && !(Flags & (index::MatchWord | index::MatchCase))) {
                    for (const auto& Hit : quickfind::HighlightRanges(Text,Word)) Found.append({Hit.first,Hit.second});
                }
                auto Source = Raw ? Word : quickfind::KoreanSearchPattern(Word,"contains",-1,!(Flags & index::DisableInitials));
                if (Flags & index::MatchWord) Source = "\\b(?:" + Source + ")\\b";
                QRegularExpression Pattern(Source,QRegularExpression::UseUnicodePropertiesOption);
                if (!(Flags & index::MatchCase)) Pattern.setPatternOptions(Pattern.patternOptions() | QRegularExpression::CaseInsensitiveOption);
                if (!Pattern.isValid()) continue;
                auto Hits = Pattern.globalMatch(Text);
                while (Hits.hasNext()) {
                    const auto Hit = Hits.next();
                    if (Hit.capturedLength()) Found.append({Hit.capturedStart(),Hit.capturedLength()});
                }
            }
        }
        std::sort(Found.begin(),Found.end(),[](Range A, Range B) { return A.start_ < B.start_; });
        for (const auto& Hit : Found) {
            if (Merged.empty() || Hit.start_ > Merged.last().End()) Merged.append(Hit);
            else Merged.last().length_ = std::max(Hit.End(),Merged.last().End()) - Merged.last().start_;
        }
        return Merged;
    }
}
