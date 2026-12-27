#include "stdafx.h"
#include "tagGridModel.hpp"
#include "fieldPresentation.hpp"
#include "online/workEstimate.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
#include <QFileInfo>
#include <QDir>
#include <QCollator>
#include <QFontInfo>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QWidget>
#include <QCoreApplication>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagGridModel, "hc.tag.tagGridModel")

namespace hc::tag
{
    Kind MediaKind(const QString& Path)
    {
        const auto Ext=QFileInfo(Path).suffix();
        if (Video.Accepts(Ext)) return Kind::Video;
        if (Audio.Accepts(Ext)) return Kind::Audio;
        if (Heif.Accepts(Ext) || Wic.Accepts(Ext) || Tiny.Accepts(Ext) || Raw.Accepts(Ext)) return Kind::Photo;
        return Kind::Other;
    }

    QString Caption(const QString& Key) { return FieldCaption(Key); }
    QStringList FormKeys(Kind Type,bool Extended) { return EditableFields(Type,Extended); }

    bool Supports(const QString& Path,const QString& Key)
    {
        const auto Type=MediaKind(Path);
        if (Type==Kind::Other || (Type==Kind::Video && !QStringList{"mp4","mov","m4v","mkv"}.contains(QFileInfo(Path).suffix().toLower()))) return false;
        if (const auto Raw=ParseRawId(Key)) return RawIssue(QFileInfo(Path).suffix(),*Raw).isEmpty();
        return Key=="tag.artwork" ? Type!=Kind::Photo : FormKeys(Type,true).contains(Key);
    }

    static QChar separator()
    {
        return QStringLiteral(";,|").at(qBound(0,qApp ? qApp->property("hc.tag.separator").toInt() : 0,2));
    }

    QString FieldText(const QString& Key,const Values& Items)
    {
        auto Parts=Strings(Items);
        if (const auto* F=Definition(Key); F && F->multiple_)
            for (auto& S : Parts) S.replace("\\","\\\\").replace(separator(),QString("\\")+separator());
        return Parts.join(QString(separator())+" ");
    }

    std::optional<Values> ParseField(const QString& Key,const QString& Input)
    {
        const auto* F=Definition(Key);
        if (!F || F->technical_ || F->type_==meta::Type::Binary || Input.isEmpty()) return {};
        Values List;
        bool Ok=false;
        if (F->multiple_) {
            QString Part;
            for (int I=0;I<Input.size();++I) {
                const auto C=Input[I];
                if (C=='\\' && I+1<Input.size() && (Input[I+1]==separator() || Input[I+1]=='\\')) Part+=Input[++I];
                else if (C==separator()) {
                    List.append({Part});
                    Part.clear();
                    if (I+1<Input.size() && Input[I+1]==' ') ++I;
                } else Part+=C;
            }
            List.append({Part});
        } else if (F->type_==meta::Type::Integer) {
            const auto N=Input.toLongLong(&Ok);
            if (!Ok) return {};
            List.append({N});
        } else if (F->type_==meta::Type::Real) {
            const auto N=Input.toDouble(&Ok);
            if (!Ok) return {};
            List.append({N});
        } else if (F->type_==meta::Type::DateTime) {
            const auto Date=QDateTime::fromString(Input,Qt::ISODate);
            if (!Date.isValid()) return {};
            List.append({Date});
        } else List.append({Input});
        if (!ValidValues(Key,List)) return {};
        return List;
    }

    QString TagRow::LrcPath() const
    {
        const QFileInfo File(path_);
        return File.dir().filePath(File.completeBaseName()+".lrc");
    }

    meta::ChangeSet TagRow::Changes() const
    {
        meta::ChangeSet Set{original_.key_};
        auto Keys=pending_.keys();
        Keys.sort();
        for (const auto& Key : Keys)
            Set.changes_.append({Key,Definition(Key)->type_,original_.fields_.value(Key),pending_.value(Key),ParseRawId(Key)});
        return Set;
    }

    TagGridModel::TagGridModel(QObject* Parent) : QAbstractTableModel(Parent)
    {
        poll_.setInterval(25);
        orderTimer_.setInterval(90);
        orderTimer_.setSingleShot(true);
        connect(this,&TagGridModel::changed,this,[this] {
            if (orderColumn_>=0 && !orderTimer_.isActive()) orderTimer_.start();
        });
        connect(&orderTimer_,&QTimer::timeout,this,[this]{Order(orderColumn_,descending_);});
        connect(&poll_,&QTimer::timeout,this,&TagGridModel::collect);
    }
    TagGridModel::~TagGridModel() { stop_.request_stop(); }

    void TagGridModel::Load(const QStringList& Paths,std::shared_ptr<meta::Service> Service,QList<TagRow> Rows)
    {
        service_=std::move(Service);
        QSet<QString> Seen;
        for (const auto& Raw : Paths) {
            const auto Path=QDir::cleanPath(QDir::fromNativeSeparators(Raw));
            if (Seen.contains(Path)) continue;
            Seen.insert(Path);
            const QFileInfo Info(Path);
            Rows.append(TagRow{Path,Info.fileName(),Info.suffix().toLower(),MediaKind(Path)});
        }
        Publish(std::move(Rows),false);
    }

    void TagGridModel::Publish(QList<TagRow> Rows,bool Preserve)
    {
        stop_.request_stop();
        stop_=std::stop_source{};
        ++generation_;
        requests_.clear();
        next_=0;
        orderTimer_.stop();
        beginResetModel();
        if (Preserve) {
            // Keep the original key for conflict checking, including a temporary
            // disappearance. Only a detailed read can validate a returning file.
            QHash<QString,int> Pending;
            for (int I=0;I<rows_.size();++I)
                if (rows_[I].Dirty()) Pending.insert(rows_[I].path_,I);
            for (auto& R : Rows) {
                const auto It=Pending.find(R.path_);
                if (It==Pending.end()) continue;
                auto& Old=rows_[*It];
                R.pending_=std::move(Old.pending_);
                R.pendingLrc_=std::move(Old.pendingLrc_);
                R.original_=std::move(Old.original_);
                R.images_=std::move(Old.images_);
                R.artworkLoaded_=Old.artworkLoaded_;
                R.original_.state_=R.Media() ? meta::ReadState::Miss : meta::ReadState::Stale;
                Pending.erase(It);
            }
            for (auto& R : rows_) if (Pending.contains(R.path_)) {
                R.missing_=true;
                Rows.append(std::move(R));
            }
        }
        rows_=std::move(Rows);
        ranks_.clear();
        orderColumn_=-1;
        columnKind_=Kind::Audio;
        for (auto K : {Kind::Photo,Kind::Video}) if (Count(K)>Count(columnKind_)) columnKind_=K;
        const auto KindOfList=columnKind_;
        keys_={"name"};
        if (KindOfList==Kind::Video) keys_+=QStringList{"tag.video.duration","work"};
        keys_+=FormKeys(KindOfList,false);
        // 곡을 훑을 때 견주는 재생 시간과 음량을 앞에 두고, 덜 보는 디스크·평점·형식은 뒤로 보낸다.
        if (KindOfList==Kind::Audio) {
            for (const auto* Key : {"tag.albumArtist","tag.disc"}) keys_.removeAll(Key);
            keys_+=QStringList{"tag.duration","tag.replayGain.trackGain","tag.disc","tag.rating"};
        }
        keys_.append("format");
        defaults_=int(keys_.size());
        updateSupport();
        endResetModel();
        if (service_) {
            QList<int> Pending;
            for (int I=0;I<rows_.size();++I) if (rows_[I].Dirty()) Pending.append(I);
            Details(Pending);
            poll_.start();
            collect();
        }
    }

    int TagGridModel::MissingCount() const
    {
        return int(std::count_if(rows_.cbegin(),rows_.cend(),[](const TagRow& R){return R.missing_;}));
    }

    QList<int> TagGridModel::Targets(const QList<int>& Rows,Kind Type,const QString& Field) const
    {
        QList<int> Result;
        for (int I : Rows) {
            if (I<0 || I>=rows_.size()) continue;
            const auto& R=rows_[I];
            if (!R.Media() || R.missing_ || (Type!=Kind::All && R.kind_!=Type)) continue;
            if (Field.isEmpty() || Supports(R.path_,Field)) Result.append(I);
        }
        return Result;
    }

    QStringList TagGridModel::ExtraFields() const
    {
        auto Fields=FormKeys(columnKind_,true);
        for (const auto& Key : keys_) Fields.removeAll(Key);
        return Fields;
    }

    bool TagGridModel::AppendField(const QString& Key)
    {
        if (!ExtraFields().contains(Key)) return false;
        beginInsertColumns({},columnCount(),columnCount());
        keys_.append(Key);
        updateSupport();
        endInsertColumns();
        // A detailed reply already covers every field. Replace only outstanding
        // list reads and reuse the bounded batches for the new projection.
        requests_.removeIf([](const Pending& P){return !P.detailed_;});
        next_=0;
        if (service_) { poll_.start(); collect(); }
        return true;
    }

    void TagGridModel::ResetFields()
    {
        if (columnCount()==defaults_) return;
        beginRemoveColumns({},defaults_,columnCount()-1);
        keys_.resize(defaults_);
        if (orderColumn_>=defaults_) orderColumn_=-1;
        updateSupport();
        endRemoveColumns();
    }

    void TagGridModel::updateSupport()
    {
        // Supports parses the file type and field. Do it once per format, outside paint.
        unsupported_.clear();
        for (const auto& R : std::as_const(rows_)) {
            if (R.Directory() || unsupported_.contains(R.extension_)) continue;
            auto& Missing=unsupported_[R.extension_];
            for (int I=0;I<keys_.size();++I) {
                const auto& Key=keys_[I];
                if (Key=="work" && R.kind_!=Kind::Video) Missing.insert(I);
                else if (Key=="tag.duration" || Key=="tag.video.duration") {
                    if (R.kind_!=(Key=="tag.duration" ? Kind::Audio : Kind::Video)) Missing.insert(I);
                } else if (Key.startsWith("tag.") && !Supports(R.path_,Key)) Missing.insert(I);
            }
        }
    }

    void TagGridModel::request(const QList<int>& Indexes,bool Detailed)
    {
        if (!service_ || Indexes.isEmpty()) return;
        QList<meta::Request> Files;
        for (const int I : Indexes) Files.append(meta::Request{rows_[I].path_});
        auto Columns=keys_.filter("tag.");
        auto Tickets=service_->RequestBatch(Files,Detailed ? meta::FieldScope{{},true} : meta::FieldScope{Columns},
            stop_.get_token(),generation_);
        for (int I=0;I<Tickets.size();++I) requests_.append({Indexes[I],Detailed,Tickets[I]});
        poll_.start();
    }

    void TagGridModel::Details(const QList<int>& Rows)
    {
        QList<int> Missing;
        QSet<int> Loading;
        for (const auto& R : requests_) if (R.detailed_) Loading.insert(R.index_);
        for (int I : Targets(Rows)) if (!rows_[I].detailed_ && !Loading.contains(I)) Missing.append(I);
        request(Missing,true);
    }

    void TagGridModel::Renamed(const QHash<QString,QString>& Paths)
    {
        QList<int> Read;
        // Apply all destinations against the original row paths (cycles included).
        for (int I=0;I<rowCount();++I) {
            auto& R=rows_[I];
            const auto It=Paths.constFind(R.path_);
            if (It==Paths.cend()) continue;
            R.path_=*It;
            const QFileInfo Info(R.path_);
            R.name_=Info.fileName();
            if (R.Directory()) { Notify(I); continue; }
            R.extension_=Info.suffix().toLower();
            R.kind_=MediaKind(R.path_);
            R.detailed_=false;
            R.cached_=false;
            R.original_.state_=meta::ReadState::Miss;
            if (R.Media()) Read.append(I);
            else Notify(I);
        }
        if (Read.isEmpty()) return;
        updateSupport();
        const QSet<int> Changed(Read.begin(),Read.end());
        requests_.removeIf([&](const Pending& P){return Changed.contains(P.index_);});
        request(Read,true);
        for (int I : Read) Notify(I);
    }

    void TagGridModel::Reload(int Index)
    {
        auto& R=rows_[Index];
        R.original_={};
        R.pending_.clear();
        R.images_.clear();
        R.detailed_=R.artworkLoaded_=false;
        requests_.removeIf([Index](const Pending& P){return P.index_==Index;});
        request({Index},true);
        Notify(Index);
    }

    void TagGridModel::collect()
    {
        if (requests_.size()<128 && next_<rows_.size()) {
            QList<int> Batch;
            while (next_<rows_.size() && Batch.size()<256) {
                if (rows_[next_].Media() && !rows_[next_].missing_ && !rows_[next_].detailed_ && !rows_[next_].Dirty()) Batch.append(next_);
                ++next_;
            }
            request(Batch,false);
        }
        bool Changed=false;
        for (int I=int(requests_.size())-1;I>=0;--I) {
            if (requests_[I].ticket_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) continue;
            auto P=requests_.takeAt(I);
            const auto& Reply=P.ticket_.get();
            auto& R=rows_[P.index_];
            if (R.detailed_ || Reply.result_.generation_!=generation_) continue;
            R.detailed_=P.detailed_;
            if (!P.detailed_ && R.Dirty()) continue;
            auto Fresh=Reply.result_;
            if (R.Dirty() && !R.original_.key_.path_.isEmpty()) {
                // Rename changes ChangeTime. Keep the before-values used by the
                // writer's conflict check, and never rebase edits onto a replacement.
                const auto& Old=R.original_.key_;
                const auto& New=Fresh.key_;
                if (Old.fileId_!=New.fileId_ || Old.volumeSerial_!=New.volumeSerial_
                    || Old.rev_.size_!=New.rev_.size_ || Old.rev_.mtime_!=New.rev_.mtime_) {
                    Fresh.key_=Old;
                    Fresh.state_=meta::ReadState::Stale;
                    Fresh.errorCode_="tag-write-changed";
                }
                for (const auto& Key : R.pending_.keys()) Fresh.fields_[Key]=R.original_.fields_.value(Key);
            }
            R.original_=std::move(Fresh);
            R.cached_=Reply.cached_;
            const auto Index=index(P.index_,0);
            emit dataChanged(Index,index(P.index_,columnCount()-1));
            if (P.detailed_) emit loaded(P.index_);
            Changed=true;
        }
        if (requests_.isEmpty() && next_>=rows_.size()) poll_.stop();
        if (Changed) emit changed();
    }

    int TagGridModel::rowCount(const QModelIndex& Parent) const { return Parent.isValid() ? 0 : int(rows_.size()); }
    int TagGridModel::columnCount(const QModelIndex& Parent) const { return Parent.isValid() ? 0 : int(keys_.size()); }
    QVariant TagGridModel::headerData(int Section,Qt::Orientation O,int Role) const
    {
        if (O!=Qt::Horizontal || Role!=Qt::DisplayRole) return {};
        const auto Key=keys_.value(Section);
        if (Key=="work") return tr("작품");
        return Caption(Key);
    }
    QVariant TagGridModel::data(const QModelIndex& Index,int Role) const
    {
        if (!Index.isValid() || Index.row()>=rows_.size() || Index.column()>=keys_.size()) return {};
        const auto& R=rows_[Index.row()];
        const auto& Key=keys_[Index.column()];
        if (Role==Qt::UserRole) return Index.row();
        if (Role==UnsupportedRole) return !R.Directory() && unsupported_.value(R.extension_).contains(Index.column());
        if (Role==Qt::ForegroundRole && (R.Directory() || R.kind_==Kind::Other || R.missing_)) {
            const auto& Colors=fm::style::themeColorsFor(qobject_cast<QWidget*>(QObject::parent()));
            return Colors[R.missing_ ? fm::style::Token::Warn : R.Directory() ? fm::style::Token::Danger : fm::style::Token::Fg2];
        }
        if ((Role==Qt::BackgroundRole || Role==Qt::ForegroundRole) && (R.pending_.contains(Key) || (Key=="name" && !R.pendingLrc_.isEmpty()))) {
            const auto& Colors=fm::style::themeColorsFor(qobject_cast<QWidget*>(QObject::parent()));
            return Colors[Role==Qt::BackgroundRole ? fm::style::Token::WarnBg : fm::style::Token::Warn];
        }
        if (Role==Qt::FontRole) return Index.column() ? valueFont_ : nameFont_;
        if (Role==SortRole) return Index.column()==orderColumn_ ? ranks_.value(Index.row()) : Index.row();
        if (Role!=Qt::DisplayRole && Role!=Qt::EditRole && Role!=Qt::ToolTipRole) return {};
        if (Key=="name") return Role==Qt::ToolTipRole ? R.path_ : R.missing_ ? tr("%1 · 원본 없음").arg(R.name_) : R.name_;
        if (R.Directory() || unsupported_.value(R.extension_).contains(Index.column())) return {};
        if (Key=="work") {
            const auto Guess=online::Guess(R.path_);
            if (Guess.personal_) return tr("개인 영상 · 조회 안 함");
            if (Guess.episode_>0) return QString("%1 S%2E%3").arg(Guess.title_).arg(Guess.season_).arg(Guess.episode_);
            return Guess.year_.isEmpty() ? QString("—") : Guess.title_+" ("+Guess.year_+")";
        }
        if (Key=="format") return R.extension_.toUpper();
        if (R.original_.state_!=meta::ReadState::Hit)
            return Role==Qt::ToolTipRole ? R.original_.errorCode_ : R.original_.state_==meta::ReadState::Miss ? QString("…") : QString("!");
        const auto Values=R.Value(Key);
        if (Values.isEmpty()) return QString("—");
        if (Key.endsWith("duration")) {
            const auto S=std::get<qint64>(Values.first().value_)/1000;
            if (S<=0) return QString("—");
            if (S>=3600) return QString("%1:%2:%3").arg(S/3600).arg(S/60%60,2,10,QChar('0')).arg(S%60,2,10,QChar('0'));
            return QString("%1:%2").arg(S/60).arg(S%60,2,10,QChar('0'));
        }
        const auto Text=Strings(Values).join("; ");
        if (Role==Qt::EditRole) return Text;
        if (Key=="tag.track" || Key=="tag.disc") {
            const auto Total=Strings(R.Value(Key+"Total")).value(0);
            return Total.isEmpty() ? Text : Text+" / "+Total;
        }
        if (Key.startsWith("tag.replayGain.") && Key.endsWith("Gain")) {
            bool Ok=false;
            const auto Gain=Strings(Values).value(0).toDouble(&Ok);
            return Ok ? QString::number(Gain,'f',1).replace('-',QChar(0x2212))+" dB" : Text;
        }
        return Text;
    }

    QString TagRow::TagFormat() const
    {
        const auto Stored=Strings(Value(RawId({"hc",{},"TagFormat"}))).value(0);
        if (!Stored.isEmpty()) return Stored;
        if (QStringList{"flac","ogg","opus","oga"}.contains(extension_)) return "Vorbis comment";
        if (QStringList{"m4a","mp4","m4v","mov"}.contains(extension_)) return "MP4";
        if (QStringList{"ape","wv"}.contains(extension_)) return "APEv2";
        if (extension_=="wma") return "ASF";
        if (extension_=="mkv") return "Matroska";
        if (kind_==Kind::Photo) return "EXIF / XMP";
        return {};
    }

    QString TagRow::Technical() const
    {
        const auto Get=[this](const QString& Key){return Strings(Value(Key)).value(0);};
        QStringList Parts{extension_.toUpper()};
        if (kind_==Kind::Audio) {
            const auto Rate=Get(RawId({"hc",{},"SampleRate"})).toInt();
            const auto Bits=Get(RawId({"hc",{},"BitDepth"})).toInt();
            const auto BitRate=Get("tag.bitrate").toInt();
            if (!TagFormat().isEmpty()) Parts.append(TagFormat());
            QStringList Audio;
            if (Rate>0) Audio.append(QString::number(Rate/1000.0)+" kHz");
            if (Bits>0) Audio.append(QString::number(Bits)+" bit");
            else if (BitRate>0) Audio.append(QString::number(BitRate)+" kbps");
            if (!Audio.isEmpty()) Parts.append(Audio.join(" / "));
        } else {
            const auto Prefix=kind_==Kind::Photo ? "tag.photo." : "tag.video.";
            const auto Width=Get(QString(Prefix)+"width"), Height=Get(QString(Prefix)+"height");
            if (!Width.isEmpty() && !Height.isEmpty()) Parts.append(Width+"×"+Height);
            const auto Camera=Get("tag.photo.camera");
            if (!Camera.isEmpty()) Parts.append(Camera);
            const auto Duration=Get("tag.video.duration");
            if (!Duration.isEmpty()) {
                const auto Seconds=Duration.toLongLong()/1000;
                Parts.append(QString("%1:%2").arg(Seconds/60).arg(Seconds%60,2,10,QChar('0')));
            }
        }
        return Parts.join(" · ");
    }

    void TagGridModel::SetListFont(const QFont& Font, int OtherPx, const QString& OtherFamily)
    {
        nameFont_=Font;
        valueFont_=fm::style::pixelFontExact(Font,qMax(1,OtherPx),Font.weight());
        if (!OtherFamily.isEmpty()) valueFont_.setFamily(OtherFamily);
        if (rowCount()) emit dataChanged(index(0,0),index(rowCount()-1,columnCount()-1),{Qt::FontRole});
    }

    void TagGridModel::Order(int Column,bool Descending)
    {
        if (Column<0) { orderColumn_=-1; orderTimer_.stop(); ranks_.clear(); return; }
        if (Column>=columnCount() || !rowCount()) return;
        const auto Key=keys_[Column];
        const auto* F=Definition(Key);
        const bool Numeric=F && (F->type_==meta::Type::Integer || F->type_==meta::Type::Real);
        struct Cell { int row_; QString name_,text_; double number_; bool missing_; };
        QVector<Cell> Projection;
        Projection.reserve(rows_.size());
        for (int I=0;I<rows_.size();++I) {
            const auto& R=rows_[I];
            const auto V=Key=="name" ? R.name_ : Key=="format" ? R.extension_ : Strings(R.Value(Key)).value(0);
            Projection.append(Cell{I,R.name_,V,V.toDouble(),V.isEmpty()});
        }
        QCollator Sort;
        Sort.setNumericMode(true);
        Sort.setCaseSensitivity(Qt::CaseInsensitive);
        std::stable_sort(Projection.begin(),Projection.end(),[&](const Cell& A,const Cell& B) {
            const auto& Left=rows_[A.row_];
            const auto& Right=rows_[B.row_];
            if (Left.Directory()!=Right.Directory()) return Left.Directory();
            if (Left.Directory() && Left.kind_!=Right.kind_) return Left.kind_==Kind::Parent;
            if (A.missing_!=B.missing_) return B.missing_;
            const int C=Numeric ? (A.number_<B.number_ ? -1 : A.number_>B.number_ ? 1 : 0) : Sort.compare(A.text_,B.text_);
            return C ? (Descending ? C>0 : C<0) : Sort.compare(A.name_,B.name_)<0;
        });
        descending_=Descending;
        orderColumn_=Column;
        ranks_.resize(Projection.size());
        for (int I=0;I<Projection.size();++I)
            ranks_[Projection[I].row_]=Descending ? int(Projection.size())-I : I;
        emit dataChanged(index(0,Column),index(rowCount()-1,Column),{SortRole});
    }

    void TagGridModel::Notify(int Index)
    {
        emit dataChanged(index(Index,0),index(Index,columnCount()-1));
        emit changed();
    }

    bool TagGridModel::Apply(const QList<int>& Rows,const FieldMap& Fields)
    {
        if (Rows.isEmpty()) return false;
        for (const int I : Rows) {
            const auto& R=rows_[I];
            if (!R.Media() || R.missing_ || !R.detailed_ || R.original_.state_!=meta::ReadState::Hit || R.original_.truncated_) return false;
            for (auto It=Fields.cbegin();It!=Fields.cend();++It)
                if (!Supports(R.path_,It.key()) || !ValidValues(It.key(),It.value()) ||
                    (It.key()=="tag.artwork" && !R.artworkLoaded_)) return false;
        }
        for (const int I : Rows) {
            auto& R=rows_[I];
            for (auto It=Fields.cbegin();It!=Fields.cend();++It) {
                if (R.original_.fields_.value(It.key())==It.value()) R.pending_.remove(It.key());
                else R.pending_[It.key()]=It.value();
            }
            emit dataChanged(index(I,0),index(I,columnCount()-1));
        }
        emit changed();
        return true;
    }

    void TagGridModel::Revert()
    {
        for (auto& R : rows_) {
            R.pending_.clear();
            R.pendingLrc_.clear();
        }
        if (!rows_.isEmpty()) emit dataChanged(index(0,0),index(rowCount()-1,columnCount()-1));
        emit changed();
    }

    bool TagGridModel::Dirty() const
    {
        return std::any_of(rows_.cbegin(),rows_.cend(),[](const TagRow& R){return R.Dirty();});
    }

    int TagGridModel::Count(Kind K) const
    {
        return int(std::count_if(rows_.cbegin(),rows_.cend(),[K](const TagRow& R){return !R.missing_ && (K==Kind::All ? !R.Directory() : R.kind_==K);}));
    }

    QString TagGridModel::ChangeSummary() const
    {
        int Files=0,Values=0;
        for (const auto& R : rows_) {
            if (R.Dirty()) ++Files;
            Values+=int(R.pending_.size())+int(!R.pendingLrc_.isEmpty());
        }
        return Files ? tr("저장 안 한 변경 %1개 파일 · %2개 값").arg(Files).arg(Values) : tr("변경 없음");
    }

    QString TagGridModel::Status(int Selected,bool HasCursor,bool CursorSelected,int Targets,const QString& Operation,QStringList* Warnings) const
    {
        int Hits=0;
        for (const auto& R : rows_) Hits+=R.cached_;
        QString Target=Selected ? tr("대상 = 선택 %1개").arg(Selected) :
            HasCursor ? tr("대상 = 커서 행 1개") : tr("대상 없음");
        if (!Operation.isEmpty()) Target=Operation;
        const auto Warn=[&](const QString& Text) {
            Target+="   ·   "+Text;
            if (Warnings) Warnings->append(Text);
        };
        if (Selected && HasCursor && !CursorSelected) Warn(tr("커서 행 제외"));
        if (Selected>Targets) Warn(tr("%1개 제외").arg(Selected-Targets));
        if (Count(Kind::Folder) || Count(Kind::Other) || MissingCount()) {
            QStringList Parts;
            const QStringList Names{tr("오디오"),tr("사진"),tr("동영상"),tr("기타")};
            for (int I=1;I<=4;++I) if (const int N=Count(Kind(I))) Parts.append(Names[I-1]+" "+QString::number(N));
            auto Text=tr("폴더 %1 · 파일 %2").arg(Count(Kind::Folder)).arg(Count(Kind::All));
            if (!Parts.isEmpty()) Text+=" ("+Parts.join(" · ")+")";
            Text+=tr(" · %1개 선택 · %2 · 태그 대상 %3 · ").arg(Selected).arg(Target).arg(Targets)+ChangeSummary();
            if (MissingCount()) Text+=tr(" · 원본 없음 %1").arg(MissingCount());
            return Text;
        }
        return tr("파일 %1 / %2개 선택   ·   ").arg(Selected).arg(Count(Kind::All))+Target+"   ·   "+
            ChangeSummary()+
            tr("   ·   캐시 적중 %1/%2").arg(Hits).arg(Count(Kind::All));
    }
}
