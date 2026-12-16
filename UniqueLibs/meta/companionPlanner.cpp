#include "stdafx.h"
#include "companionPlanner.hpp"
#include "commonLibs/operations/fileOperationPattern.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/fileBatchOperations.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScopeGuard>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcCompanions,"hc.file.companions")

namespace hc::meta
{
    using namespace operations;
    using operations::FileOperation;
    using namespace storage;
    namespace
    {
        QString key(QString Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded(); }
        QString leaf(const QString& Path) { return Path.mid(Path.lastIndexOf('/')+1); }
        QString stem(const QString& Name) { return Name.left(Name.lastIndexOf('.')); }
        QString extension(const QString& Name) { return Name.mid(Name.lastIndexOf('.')+1).toLower(); }
        const QSet<QString> Raw{"cr3","arw","nef","dng","cr2","raf","rw2","orf","pef","srw","nrw","raw"};
        const QSet<QString> Jpeg{"jpg","jpeg"};
        bool primary(const QString& Ext)
        {
            static const QSet<QString> Media{"png","webp","heic","heif","avif","tiff","tif","gif","bmp","jxl","psd",
                "mp4","m4v","mov","mkv","avi","webm","wmv","mpg","mpeg","ts","m2ts","mts","flv","vob",
                "mp3","m4a","flac","wav","aif","aiff","ape","ogg","opus","aac","wma","wv","dsf","dff","mpc"};
            return Media.contains(Ext) || Raw.contains(Ext) || Jpeg.contains(Ext);
        }
        // A failed Next must not turn a partial enumeration into proof of exclusive ownership.
        bool enumerate(const QString& Folder, QStringList& Names)
        {
            WIN32_FIND_DATAW Data{};
            const auto Glob=filetools::NativePath(QDir(Folder).filePath("*"));
            HANDLE Search=FindFirstFileExW(reinterpret_cast<LPCWSTR>(Glob.utf16()),FindExInfoBasic,&Data,FindExSearchNameMatch,nullptr,0);
            if (Search==INVALID_HANDLE_VALUE) return false;
            const auto Close=qScopeGuard([&] { FindClose(Search); });
            do {
                if (!(Data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))
                    Names.append(QString::fromWCharArray(Data.cFileName));
            } while (FindNextFileW(Search,&Data));
            return GetLastError()==ERROR_NO_MORE_FILES;
        }
        QString companionTarget(const QString& Target,const CompanionMember& Item)
        {
            if (Target.isEmpty()) return {};
            return (Item.appended_ ? Target : Target.left(Target.size()-leaf(Target).size())+stem(leaf(Target)))+Item.suffix_;
        }
        QStringList targets(const CompanionGroup& Group)
        {
            QStringList Out{Group.primary_.target_};
            for (const auto& Item:Group.members_) Out.append(Item.target_);
            return Out;
        }
        bool conflict(const CompanionGroup& Group,const QSet<QString>& Moving,const QSet<QString>& Reserved)
        {
            for (const auto& Path:targets(Group))
                if (!Path.isEmpty() && (Reserved.contains(key(Path)) || (!Moving.contains(key(Path)) && QFileInfo::exists(Path)))) return true;
            return false;
        }
    }

    bool CompanionPlanner::NeedsScan(const FileOperationRequest& Request)
    {
        if (Request.selection_) return Request.selectionRoot_.kind_==LocatorKind::Local || Request.selectionRoot_.kind_==LocatorKind::Smb;
        return std::ranges::any_of(Request.sources_,[](const auto& Source) {
            return !Source.entry_.directory_ && primary(extension(QString::fromStdString(Source.entry_.name_)));
        });
    }

    bool CompanionPlanner::Enabled(const QJsonObject& Options,FileOperation Op)
    {
        if (Op==FileOperation::MakeDirectory) return false;
        return Options[Op==FileOperation::Copy ? "copy" : Op==FileOperation::Move ? "move" :
            Op==FileOperation::Rename ? "rename" : "delete"].toBool(true);
    }

    CompanionPlan CompanionPlanner::Plan(const QList<CompanionInput>& Selection,FileOperation Op,const QJsonObject& Options)
    {
        CompanionPlan Out;
        if (!Enabled(Options,Op)) return Out;
        const auto Groups=Options["groups"].toArray({"photoEdit","subtitle","lyrics"});
        const bool Pair=Groups.contains("rawJpeg");
        QSet<QString> Extensions;
        if (Groups.contains("photoEdit")) Extensions.unite({"xmp","aae","dop","pp3","thm"});
        if (Groups.contains("subtitle")) Extensions.unite({"srt","ass","smi","vtt","sub","idx","nfo"});
        if (Groups.contains("lyrics")) Extensions.insert("lrc");
        if (Groups.contains("cue")) Extensions.insert("cue");
        for (auto Value:Options["custom"].toArray()) {
            auto Ext=Value.toString().toLower();
            if (!primary(Ext) && QRegularExpression("^[a-z0-9]{1,16}$").match(Ext).hasMatch()) Extensions.insert(Ext);
        }
        const auto Match=Options["match"].toString("all");
        QSet<QString> Parents;
        for (const auto& Input:Selection) if (Input.directory_) Parents.insert(key(Input.path_));
        QHash<QString,int> Chosen;
        QMap<QString,QString> Folders;
        for (auto Input:Selection) {
            Input.path_=QDir::fromNativeSeparators(Input.path_);
            Input.target_=QDir::fromNativeSeparators(Input.target_);
            const auto Path=key(Input.path_);
            if (Chosen.contains(Path)) continue;
            bool Covered=false;
            if (!Parents.isEmpty()) for (int I=Path.lastIndexOf('/');I>0;I=Path.lastIndexOf('/',I-1))
                if (Parents.contains(Path.left(I))) { Covered=true; break; }
            if (Covered) continue;
            Chosen.insert(Path,Out.groups_.size());
            Out.groups_.append(CompanionGroup{Input});
            if (!Input.directory_ && primary(extension(leaf(Input.path_)))) {
                const auto Folder=QFileInfo(Input.path_).absolutePath();
                Folders.insert(key(Folder),Folder);
            }
        }
        QSet<int> Folded;
        for (const auto& Folder:Folders) {
            ++Out.folders_;
            QStringList Names;
            if (!enumerate(Folder,Names)) {
                Out.warnings_.append(QObject::tr("공유 여부를 확인할 수 없어 딸린 파일을 남깁니다 · %1").arg(Folder));
                continue;
            }
            QHash<QString,QStringList> Owners;
            QSet<QString> Seen,Ambiguous;
            for (const auto& Name:Names) {
                const auto Base=Name.toCaseFolded();
                if (Seen.contains(Base)) Ambiguous.insert(Base);
                Seen.insert(Base);
                if (!primary(extension(Name))) continue;
                if (Match!="appended") Owners[stem(Base)].append(Name);
                if (Match!="stem") Owners[Base].append(Name);
            }
            const QDir Dir(Folder);
            for (const auto& Name:Names) {
                const auto Ext=extension(Name);
                const bool Paired=Pair && (Raw.contains(Ext) || Jpeg.contains(Ext));
                if (!Paired && !Extensions.contains(Ext)) continue;
                const auto Path=Dir.filePath(Name);
                const int Direct=Chosen.value(key(Path),-1);
                if (Paired && Direct>=0) continue;
                const auto Base=stem(Name).toCaseFolded();
                auto Matches=Owners.value(Base);
                if (Paired) {
                    Matches.removeIf([&](const QString& Owner) { return Raw.contains(Ext) ?
                        !Jpeg.contains(extension(Owner)) : !Raw.contains(extension(Owner)); });
                } else if (Match=="all" && Groups.contains("subtitle") && QStringList{"srt","ass","smi","vtt","sub","idx"}.contains(Ext)) {
                    static const QRegularExpression Language(R"(\.(?:[a-z]{2,3}(?:-[a-z]{2,4})?|forced|sdh|cc)(?:\.(?:forced|sdh|cc))*$)");
                    const auto Suffix=Language.match(Base);
                    if (Suffix.hasMatch()) Matches.append(Owners.value(Base.left(Suffix.capturedStart())));
                }
                QList<int> Selected;
                for (const auto& Owner:Matches) {
                    const int Index=Chosen.value(key(Dir.filePath(Owner)),-1);
                    if (Index>=0 && !Selected.contains(Index)) Selected.append(Index);
                }
                if (Selected.isEmpty()) continue;
                std::sort(Selected.begin(),Selected.end());
                auto& Group=Out.groups_[Selected.last()];
                const auto& Main=Group.primary_;
                const auto PrimaryName=leaf(Main.path_);
                const bool Shared=Selected.size()!=Matches.size();
                bool Split=false;
                for (int I:Selected) if (Op==FileOperation::Rename && key(stem(Out.groups_[I].primary_.target_))!=key(stem(Main.target_))) Split=true;
                if (Direct<0 && (Ambiguous.contains(Name.toCaseFolded()) || Split ||
                    (Shared && (Op!=FileOperation::Copy || Options["shared"].toString()=="leave")))) {
                    Out.warnings_.append(QObject::tr("공유하는 딸린 파일을 남깁니다 · %1").arg(Path));
                    continue;
                }
                const bool Appended=Name.startsWith(PrimaryName+".",Qt::CaseInsensitive);
                CompanionMember Item{Path,{},Name.mid(Appended ? PrimaryName.size() : stem(PrimaryName).size()),Appended};
                const auto Snapshot=filetools::Inspect(Path);
                if (Snapshot.directory_ || Snapshot.identity_.isEmpty() || Snapshot.attributes_&FILE_ATTRIBUTE_REPARSE_POINT) {
                    Out.warnings_.append(QObject::tr("딸린 파일을 확인할 수 없어 남깁니다 · %1").arg(Path));
                    continue;
                }
                Item.identity_=Snapshot.identity_;
                Item.target_=companionTarget(Main.target_,Item);
                for (int I:Selected) if (I!=Selected.last()) Item.prerequisites_.append(Out.groups_[I].primary_.index_);
                if (Direct>=0) {
                    if (Op==FileOperation::Rename && Out.groups_[Direct].primary_.target_!=Item.target_) continue;
                    Item.selected_=Out.groups_[Direct].primary_.index_;
                    Folded.insert(Direct);
                }
                Group.members_.append(Item);
                ++Out.count_;
            }
        }
        for (int I=Out.groups_.size()-1;I>=0;--I) if (Folded.contains(I)) Out.groups_.removeAt(I);
        if (!Out.count_ || Op==FileOperation::Delete) return Out;
        QSet<QString> Moving,Reserved;
        if (Op==FileOperation::Rename) for (const auto& Group:Out.groups_) {
            Moving.insert(key(Group.primary_.path_));
            for (const auto& M:Group.members_) Moving.insert(key(M.path_));
        }
        for (auto& Group:Out.groups_) {
            if ((Group.conflict_=conflict(Group,Moving,Reserved))) ++Out.conflicts_;
            for (const auto& Target:targets(Group)) Reserved.insert(key(Target));
        }
        return Out;
    }

    bool CompanionPlanner::Reserve(CompanionPlan& Plan,CompanionConflict Policy,bool Rename)
    {
        QSet<QString> Moving,Reserved;
        if (Rename) for (const auto& Group:Plan.groups_) {
            Moving.insert(key(Group.primary_.path_));
            for (const auto& Item:Group.members_) Moving.insert(key(Item.path_));
        }
        for (auto& Group:Plan.groups_) {
            if (Group.primary_.target_.isEmpty()) continue;
            const auto Original=Group.primary_.target_;
            int Number=1;
            while (conflict(Group,Moving,Reserved)) {
                if (Policy==CompanionConflict::Skip) { Group.skip_=true; break; }
                if (Policy==CompanionConflict::Replace) {
                    if (Rename) return false;
                    break;
                }
                if (++Number>10000) return false;
                const auto Name=leaf(Original);
                const auto Split=Original.size()-Name.size()+(Group.primary_.directory_ ? Name.size() : stem(Name).size());
                Group.primary_.target_=Original.left(Split)+QString(" (%1)").arg(Number)+Original.mid(Split);
                for (auto& Item:Group.members_) Item.target_=companionTarget(Group.primary_.target_,Item);
            }
            if (Group.skip_) continue;
            for (const auto& Path:targets(Group)) {
                if (Reserved.contains(key(Path)) || !filetools::NameError(leaf(Path)).isEmpty()) return false;
                Reserved.insert(key(Path));
            }
        }
        return true;
    }

    Result<std::vector<OperationSource>> CompanionPlanner::Sources(const FileOperationRequest& Request,const OperationContext& Context)
    {
        if (!Request.selection_) return Request.sources_;
        if (!Request.sources_.empty() || !Request.selection_->Provider())
            return Error{ErrorCategory::InvalidRequest,"invalid-selection-batch"};
        std::vector<OperationSource> Out;
        const auto Total=Request.selection_->Count();
        while (Out.size()<Total) {
            auto Page=Request.selection_->Read(Out.size(),64,Context);
            if (!Page.HasValue()) return Page.Failure();
            if (Page.Value().entries_.empty() || Page.Value().entries_.size()>std::min<std::uint64_t>(64,Total-Out.size()))
                return Error{ErrorCategory::StaleRevision,"companion-selection"};
            for (auto& Entry:Page.Value().entries_) Out.push_back({std::move(Entry),Request.selection_->Provider(),Request.selectionWriter_});
        }
        return Out;
    }

    QList<CompanionInput> CompanionPlanner::Inputs(const FileOperationRequest& Request,const std::vector<OperationSource>& Sources)
    {
        QList<CompanionInput> Out;
        int Index=-1;
        for (const auto& Source:Sources) {
            ++Index;
            const auto& Entry=Source.entry_;
            if (!Entry.directory_ && (Request.operation_==FileOperation::Copy || Request.operation_==FileOperation::Move) &&
                !pattern::Matches(Entry.name_,Request.includePattern_)) continue;
            if (Entry.locator_.kind_!=LocatorKind::Local && Entry.locator_.kind_!=LocatorKind::Smb) return {};
            const auto Path=QDir::fromNativeSeparators(QString::fromStdString(Entry.locator_.root_));
            QString Target;
            if (Request.operation_!=FileOperation::Delete) {
                Target=QDir::fromNativeSeparators(QString::fromStdString(Request.destination_.root_));
                if (Request.operation_!=FileOperation::Rename) {
                    if (!Source.relativeParent_.empty()) Target=QDir(Target).filePath(QDir::fromNativeSeparators(QString::fromStdString(Source.relativeParent_)));
                    Target=QDir(Target).filePath(QString::fromStdString(Request.destinationName_.empty() ? Entry.name_ : Request.destinationName_));
                }
            }
            Out.append({Path,Target,Entry.directory_,Index});
        }
        return Out;
    }
}
