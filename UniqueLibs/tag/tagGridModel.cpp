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

    void TagGridModel::Load(const QStringList& Paths,std::shared_ptr<meta::Service> Service)
    {
        stop_.request_stop();
        stop_=std::stop_source{};
        ++generation_;
        requests_.clear();
        service_=std::move(Service);
        next_=0;
        beginResetModel();
        rows_.clear();
        ranks_.clear();
        orderColumn_=-1;
        QSet<QString> Seen;
        for (const auto& Raw : Paths) {
            const auto Path=QDir::cleanPath(QDir::fromNativeSeparators(Raw));
            const auto K=MediaKind(Path);
            if (K==Kind::Other || Seen.contains(Path)) continue;
            Seen.insert(Path);
            const QFileInfo Info(Path);
            rows_.append(TagRow{Path,Info.fileName(),Info.suffix().toLower(),K});
        }
        const auto KindOfList=rows_.isEmpty() ? Kind::Audio : rows_.first().kind_;
        keys_={"name"};
        if (KindOfList==Kind::Video) keys_+=QStringList{"tag.video.duration","work"};
        keys_+=FormKeys(KindOfList,false);
        if (KindOfList==Kind::Audio) { keys_.removeAll("tag.albumArtist"); keys_.append("tag.rating"); }
        keys_.append("format");
        if (KindOfList==Kind::Audio) keys_.append("tag.duration");
        endResetModel();
        if (service_) { poll_.start(); collect(); }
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
        for (int I : Rows) if (!rows_[I].detailed_ && !Loading.contains(I)) Missing.append(I);
        request(Missing,true);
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
                if (!rows_[next_].detailed_) Batch.append(next_);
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
            R.original_=Reply.result_;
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
        return Key=="tag.track" ? QString("#") : Caption(Key);
    }
    QVariant TagGridModel::data(const QModelIndex& Index,int Role) const
    {
        if (!Index.isValid() || Index.row()>=rows_.size() || Index.column()>=keys_.size()) return {};
        const auto& R=rows_[Index.row()];
        const auto& Key=keys_[Index.column()];
        if (Role==Qt::UserRole) return Index.row();
        if ((Role==Qt::BackgroundRole || Role==Qt::ForegroundRole) && R.pending_.contains(Key)) {
            const auto& Colors=fm::style::themeColorsFor(qobject_cast<QWidget*>(QObject::parent()));
            return Colors[Role==Qt::BackgroundRole ? fm::style::Token::WarnBg : fm::style::Token::Warn];
        }
        if (Role==Qt::FontRole) return Index.column() ? valueFont_ : nameFont_;
        if (Role==SortRole) return Index.column()==orderColumn_ ? ranks_.value(Index.row()) : Index.row();
        if (Role!=Qt::DisplayRole && Role!=Qt::EditRole && Role!=Qt::ToolTipRole) return {};
        if (Key=="name") return Role==Qt::ToolTipRole ? R.path_ : R.name_;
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
        return Strings(Values).join("; ");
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
        if (Column<0 || Column>=columnCount() || !rowCount()) return;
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
            if (!R.detailed_ || R.original_.state_!=meta::ReadState::Hit || R.original_.truncated_) return false;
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
        for (auto& R : rows_) R.pending_.clear();
        if (!rows_.isEmpty()) emit dataChanged(index(0,0),index(rowCount()-1,columnCount()-1));
        emit changed();
    }

    bool TagGridModel::Dirty() const
    {
        return std::any_of(rows_.cbegin(),rows_.cend(),[](const TagRow& R){return !R.pending_.isEmpty();});
    }

    int TagGridModel::Count(Kind K) const
    {
        return int(std::count_if(rows_.cbegin(),rows_.cend(),[K](const TagRow& R){return K==Kind::All || R.kind_==K;}));
    }

    QString TagGridModel::Status(int Selected) const
    {
        int Files=0,Values=0,Hits=0;
        for (const auto& R : rows_) {
            if (!R.pending_.isEmpty()) ++Files;
            Values+=int(R.pending_.size());
            Hits+=R.cached_;
        }
        return tr("파일 %1 / %2개 선택   ·   ").arg(Selected).arg(rows_.size())+
            (Files ? tr("저장 안 한 변경 %1개 파일 · %2개 값").arg(Files).arg(Values) : tr("변경 없음"))+
            tr("   ·   캐시 적중 %1/%2").arg(Hits).arg(rows_.size());
    }
}
