#include "stdafx.h"
#include "safeTagWriter.hpp"
#include "compositeMetaStore.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"
#include <QSaveFile>
#include "mediaPayload.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
#include "exifToolBridge.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/tagReader.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include "commonLibs/operations/fileOperation.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <QMutex>
#include <winnetwk.h>

#pragma comment(lib, "mpr")

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcTagWrite, "hc.TagWrite")

namespace hc::meta
{
    using namespace operations;
    using namespace storage;

    WriteMode SafeTagWriter::Policy(const WriteOptions& O, qint64 Size, bool PaddingProven)
    {
        const auto T = O.thresholdGiB_;
        if ((T!=1 && T!=2 && T!=4 && T!=8) || O.video_==VideoPolicy::ReadOnly) return WriteMode::Hold;
        if (Size < (qint64(T)<<30) || O.video_==VideoPolicy::Copy) return WriteMode::Copy;
        if (!PaddingProven) return O.video_==VideoPolicy::PaddingOnly ? WriteMode::Hold : WriteMode::Copy;
        if (O.unattended_ || (O.confirmRange_ && !O.rangeApproved_)) return WriteMode::Hold;
        return WriteMode::Range;
    }

    namespace {
        using plugins::WinHandle;
        std::wstring nativePath(const QString& Path) { return filetools::NativePath(Path).toStdWString(); }

        WinHandle open(const QString& Path, bool Write = false)
        {
            return WinHandle(CreateFileW(nativePath(Path).c_str(), GENERIC_READ | (Write ? GENERIC_WRITE : 0),
                FILE_SHARE_READ | (Write ? 0 : FILE_SHARE_DELETE), nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        }

        bool setAttributes(HANDLE File,DWORD Attributes)
        {
            FILE_BASIC_INFO Set{};
            Set.FileAttributes=Attributes ? Attributes : FILE_ATTRIBUTE_NORMAL;
            return SetFileInformationByHandle(File,FileBasicInfo,&Set,sizeof Set);
        }

        QString resolveShare(const QString& Path)
        {
            const auto Name = QString(Path).replace('\\','/');
            if (Name.mid(1,2)!=":/" || GetDriveTypeW(QDir::toNativeSeparators(Name.left(3)).toStdWString().c_str())!=DRIVE_REMOTE)
                return Name;
            // Persist the UNC name. Drive letters are session-specific and can be reassigned.
            std::wstring Remote(32768,L'\0');
            DWORD Length = DWORD(Remote.size());
            if (WNetGetConnectionW(Name.left(2).toStdWString().c_str(),Remote.data(),&Length)!=NO_ERROR) return {};
            auto Root = QString::fromWCharArray(Remote.data()).replace('\\','/');
            if (Root.endsWith('/')) Root.chop(1);
            const auto Result = Root+Name.mid(2);
            return NetworkShare(Result).isEmpty() ? QString() : Result;
        }

        bool safePath(const QString& Path)
        {
            const auto Name = QString(Path).replace('\\','/');
            const auto Share = NetworkShare(Name);
            if (Share.isEmpty() && (Name.mid(1,2)!=":/" || Name.indexOf(':',2)>=0 ||
                Name!=QDir::cleanPath(Name) || !filetools::LocalFolder(Name))) return false;
            const auto Start = Share.isEmpty() ? 3 : Name.indexOf('/',Name.indexOf('/',2)+1)+1;
            for (auto I=Name.indexOf('/',Start); I>=0; I=Name.indexOf('/',I+1)) {
                const auto Attr = GetFileAttributesW(nativePath(Name.left(I)).c_str());
                if (Attr==INVALID_FILE_ATTRIBUTES || (Attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
            }
            return true;
        }

        struct ProbeId {
            std::optional<FileKey> wide_, index_;
            bool operator==(const ProbeId&) const = default;
        };

        // Exercise both sides of a real rename with unrelated lengths and random
        // payloads. No user file or journal backup participates in this operation.
        std::optional<IdSource> probeShare(const QString& Path, const WriteOptions& Options)
        {
            const auto Token = QUuid::createUuid().toString(QUuid::Id128);
            const auto Stem = QFileInfo(Path).absolutePath()+"/.hc-probe-"+Token;
            const auto Target = Stem+".old", Copy = Stem+".new", Backup = Stem+".bak";
            const auto A = Token.toLatin1()+"-before", B = Token.toLatin1()+"-replacement";
            auto create = [](const QString& Name, const QByteArray& Bytes) {
                WinHandle File(CreateFileW(nativePath(Name).c_str(),GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_HIDDEN,nullptr));
                if (!File.Valid()) return false;
                DWORD Written{};
                if (WriteFile(File.Get(),Bytes.constData(),DWORD(Bytes.size()),&Written,nullptr) &&
                    Written==Bytes.size() && FlushFileBuffers(File.Get())) return true;
                FILE_DISPOSITION_INFO Delete{TRUE};
                SetFileInformationByHandle(File.Get(),FileDispositionInfo,&Delete,sizeof Delete);
                return false;
            };
            auto remove = [&](const QString& Name) {
                WinHandle File(CreateFileW(nativePath(Name).c_str(),GENERIC_READ|DELETE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                if (!File.Valid()) return GetLastError()==ERROR_FILE_NOT_FOUND;
                auto Key = OpenedKey(File.Get(),Name);
                if (!Key || (Key->rev_.size_!=A.size() && Key->rev_.size_!=B.size())) return false;
                const auto Bytes = tag::bytesAt(File.Get(),0,Key->rev_.size_);
                FILE_DISPOSITION_INFO Delete{TRUE};
                return (Bytes==A || Bytes==B) && SetFileInformationByHandle(File.Get(),FileDispositionInfo,&Delete,sizeof Delete);
            };
            bool OwnTarget = false, OwnCopy = false, Tried = false;
            auto cleanup = [&] {
                const bool One = !OwnTarget || remove(Target);
                const bool Two = !OwnCopy || remove(Copy);
                const bool Three = !Tried || remove(Backup);
                return One && Two && Three;
            };
            auto Guard = qScopeGuard([&] { if (!cleanup()) qCWarning(lcTagWrite) << "Share probe cleanup incomplete" << Token; });
            if (!(OwnTarget=create(Target,A)) || !(OwnCopy=create(Copy,B))) return {};
            auto inspect = [&](const QString& Name, const QByteArray& Bytes, ProbeId& Id) {
                auto File = open(Name);
                const auto Key = OpenedKey(File.Get(),Name);
                if (!Key || Key->rev_.size_!=Bytes.size() || tag::bytesAt(File.Get(),0,Bytes.size())!=Bytes) return false;
                Id = {OpenedKey(File.Get(),Name,IdSource::Ntfs128), OpenedKey(File.Get(),Name,IdSource::Index64)};
                // A rename can change the path and change time, never the ID.
                for (auto* Item : {&Id.wide_, &Id.index_})
                    if (*Item) { (*Item)->rev_ = {}; (*Item)->path_.clear(); }
                return true;
            };
            ProbeId First, Second, Other, Again, Saved, Published;
            if (!inspect(Target,A,First) || !inspect(Target,A,Second) || !inspect(Copy,B,Other) || !inspect(Copy,B,Again)) return {};
#ifdef HC_TAG_WRITE_TEST
            if (Options.boundary_) Options.boundary_("Probe");
            if (Options.failProbe_) return {};
#endif
            Tried = true;
            if (!ReplaceFileW(nativePath(Target).c_str(),nativePath(Copy).c_str(),nativePath(Backup).c_str(),0,nullptr,nullptr)
                || !inspect(Target,B,Published) || !inspect(Backup,A,Saved)
                || GetFileAttributesW(nativePath(Copy).c_str())!=INVALID_FILE_ATTRIBUTES || GetLastError()!=ERROR_FILE_NOT_FOUND) return {};
            if (!cleanup()) return {};
            Guard.dismiss();
            if (First!=Second || First!=Saved || Other!=Again || Other!=Published ||
                (First.wide_==Other.wide_ && First.wide_) || (First.index_==Other.index_ && First.index_)) return IdSource::PathOnly;
            if (First.wide_ || Other.wide_) {
                if (!First.wide_ || !Other.wide_ || First.wide_->volumeSerial_!=Other.wide_->volumeSerial_)
                    return IdSource::PathOnly;
                return IdSource::Ntfs128;
            }
            if (First.index_ && Other.index_) return IdSource::Index64;
            return IdSource::PathOnly;
        }

        std::optional<IdSource> shareMode(const QString& Path, const WriteOptions& Options)
        {
            const auto Root = NetworkShare(Path);
            static QMutex Mutex;
            static QHash<QString,std::optional<IdSource>> Modes;
            QMutexLocker Lock(&Mutex);
#ifdef HC_TAG_WRITE_TEST
            if (Options.failProbe_) return probeShare(Path,Options);
#endif
            if (!Modes.contains(Root)) Modes.insert(Root,probeShare(Path,Options));
            auto Result = Modes.value(Root);
#ifdef HC_TAG_WRITE_TEST
            if (Result && Options.forcePath_) return IdSource::PathOnly;
#endif
            return Result;
        }

        std::optional<tag::Values> readPictures(const tag::Options& Package,HANDLE File,const QString& Format,
            QHash<QByteArray,QByteArray>* Images,std::stop_token Stop)
        {
            OperationContext Context;
            Context.stopToken_=Stop;
            auto Host=plugins::PluginProcess::Start(Package.executable_,Package.manifestPath_,Package.approval_,{},Context);
            if (!Host.HasValue()) return {};
            auto Result=Host.Value()->TagBatch({{reinterpret_cast<uintptr_t>(File),Format}},Context,{},true);
            if (!Result.HasValue()) return {};
            const auto Rows=Result.Value()["items"].toArray();
            if (Rows.size()!=1 || Rows[0]["state"]!="ok" || Rows[0]["truncated"].toBool()) return {};
            tag::Values Art;
            for (auto Item : Rows[0]["art"].toArray()) {
                const auto Ref=Item.toObject();
                const auto Hash=QByteArray::fromHex(Ref["sha256"].toString().toLatin1());
                const auto Kind=Ref["pictureType"].toString();
                BinaryRef B{Kind.isEmpty() ? QString("Picture") : Kind,Ref["mime"].toString(),Ref["size"].toString().toLongLong(),Hash};
                if (Images) {
                    auto Data=Host.Value()->TagArt(Ref,Context);
                    if (!Data.HasValue()) return {};
                    Images->insert(Hash,Data.Value());
                }
                Art.append(TagValue{B});
            }
            if (!tag::ValidValues("tag.artwork",Art)) return {};
            return Art;
        }

        class WriteJob final : public IJobTask
        {
        public:
            WriteJob(ChangeSet Set, WriteOptions Options) : options_(std::move(Options))
            {
                entry_.edit_ = std::move(Set);
                entry_.run_ = options_.run_;
                entry_.seq_ = options_.sequence_;
                path_ = entry_.edit_.expected_.path_;
                format_ = QFileInfo(path_).suffix().toLower();
            }

            JobStep Advance(JobStepContext Context) override
            {
                const auto Code = Context.committing_ ? commit() : prepare(Context.operation_);
                if (Code.isEmpty()) return JobStep{Context.committing_ ? JobState::Completed : JobState::Committing};
                JobStep Step{Code==error::Cancelled ? JobState::Cancelled : JobState::Failed};
                Step.error_ = Error{Code==error::Cancelled ? ErrorCategory::Cancelled : ErrorCategory::Unavailable,Code.toStdString()};
                if (Code==error::Nas) Step.error_->userAction_ = QObject::tr("안전한 교체를 지원하지 않는 NAS").toStdString();
                return Step;
            }

            std::vector<Error> Finalize(JobState) override
            {
                if (prepared_ && !publishing_) {
                    original_.Reset();
                    // A filename alone cannot identify our temporary file after a
                    // cancellation. Keep the validated handle open until deletion.
                    if (candidate_.Valid() && entry_.afterHash_.size()==32) {
                        WinHandle Discard(CreateFileW(nativePath(entry_.copy_).c_str(),GENERIC_READ|DELETE,
                            FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                        if (Discard.Valid() && tag::writableCopy(Discard.Get()) &&
                            opened(Discard.Get())==entry_.after_ && FileDigest(Discard.Get())==entry_.afterHash_) {
                            FILE_DISPOSITION_INFO Delete{TRUE};
                            SetFileInformationByHandle(Discard.Get(),FileDispositionInfo,&Delete,sizeof Delete);
                        }
                    }
                    if (history_->Inspect(entry_)==Evidence::Original && !history_->Advance(entry_,Phase::Failed))
                        return {{ErrorCategory::Unavailable,"tag-write-journal"}};
                }
                return {};
            }
        private:
            std::optional<FileKey> opened(HANDLE File) const
            {
                return OpenedKey(File,path_,entry_.edit_.expected_.idSource_);
            }

            bool current(const QString& Name, const FileKey& Expected, const QByteArray& Hash)
            {
                auto File = open(Name);
                if (opened(File.Get())!=Expected) return false;
                if (Expected.idSource_!=IdSource::PathOnly) return true;
                return Hash.size()==32 && FileDigest(File.Get())==Hash && opened(File.Get())==Expected;
            }

            void boundary(const QString& Name)
            {
#ifdef HC_TAG_WRITE_TEST
                if (options_.boundary_) options_.boundary_(Name);
#endif
            }

            std::optional<ReadResult> read(HANDLE File, const FileKey& Key)
            {
                auto Batch = tag::ReadHandles(*package_,{{{reinterpret_cast<uintptr_t>(File),format_},Key}}, {}, {});
                if (Batch.results_.size()!=1 || Batch.results_.first().state_!=ReadState::Hit || Batch.results_.first().truncated_) return {};
                return Batch.results_.first();
            }

            std::optional<tag::Values> pictures(HANDLE File)
            {
                return readPictures(*package_,File,format_,nullptr,options_.stop_);
            }

            bool matches(HANDLE File, const FileKey& Key)
            {
                auto Value = read(File,Key);
                if (!Value || opened(File)!=Key) return false;
                if (checkArt_ && pictures(File)!=std::optional<tag::Values>(images_)) return false;
                for (auto It=updates_.cbegin(); It!=updates_.cend(); ++It) {
                    if (It.key()=="tag.artwork" || Value->fields_.value(It.key())==It.value()) continue;
#ifdef HC_TAG_WRITE_TEST
                    qInfo() << "Canonical mismatch" << It.key() << tag::Strings(Value->fields_.value(It.key())) << tag::Strings(It.value());
#endif
                    return false;
                }
                auto Compared=Value->fields_;
                for (const auto& Id : (QSet<QString>(expected_.keyBegin(),expected_.keyEnd()) |
                                      QSet<QString>(Compared.keyBegin(),Compared.keyEnd()))) {
                    if (Compared.value(Id)==expected_.value(Id)) continue;
                    if (Id==tag::RawId({"hc",{},"TagFormat"}) && format_=="mp3" &&
                        (expected_.value(Id).isEmpty() || (options_.id3_ && options_.id3_->versionApproved_))) {
                        const auto Version=options_.id3_ ? options_.id3_->version_ : 0;
                        const auto Actual=tag::Strings(Compared.value(Id));
                        if (Actual.size()!=1 || (Version ? Actual.first()!=QString("ID3v2.%1").arg(Version) :
                            (Actual.first()!="ID3v2.3" && Actual.first()!="ID3v2.4"))) return false;
                        expected_[Id]=Compared.value(Id);
                        continue;
                    }
                    const auto Raw=tag::ParseRawId(Id);
                    bool ChangedAlias=false;
                    if (!Raw) {
                        for (auto It=updates_.cbegin();It!=updates_.cend();++It) {
                            if (tag::RawAlias(It.key(),Id)) ChangedAlias=true;
                        }
                    }
                    if (Raw) {
                        for (auto It=updates_.cbegin();It!=updates_.cend();++It) {
                            if (!tag::RawAlias(Id,It.key())) continue;
                            // Simple text aliases must agree with both the old and new canonical values.
                            // Compound tags (TRCK, TPOS), encoded numbers and dates are verified by
                            // comparing their parsed components, including the untouched component.
                            const auto* F=tag::Definition(It.key());
                            const auto Old=expected_.value(Id),New=Compared.value(Id);
                            const bool Legacy=Raw->scheme_=="riff" || Raw->scheme_=="aiff";
                            if (F && (F->type_!=Type::Text || It.key()=="tag.date" ||
                                ((Old.isEmpty() || Old==before_.value(It.key()) || (Legacy && Old==before_.value(It.key()).mid(0,1))) &&
                                 (New.isEmpty() || New==It.value() || (Legacy && New==It.value().mid(0,1)))))) ChangedAlias=true;
                        }
                    }
                    // A WAV with only INFO needs a new ID3 tag for the first APIC.
                    // Accept a mirrored legacy value only if its canonical value is unchanged.
                    if (format_=="wav" && Raw && Raw->scheme_=="id3v2" && !expected_.contains(Id)) {
                        for (auto It=before_.cbegin(); It!=before_.cend(); ++It)
                            if (tag::RawAlias(Id,It.key()) && It.value()==Compared.value(Id) &&
                                It.value()==Compared.value(It.key())) ChangedAlias=true;
                    }
                    if (ChangedAlias) {
                        if (Compared.contains(Id)) expected_[Id]=Compared.value(Id);
                        else expected_.remove(Id);
                    } else if (options_.id3_ && Raw && Raw->scheme_=="ape" && options_.id3_->removeApe_ && !Compared.contains(Id)) {
                        expected_.remove(Id);
                    }
                }
#ifdef HC_TAG_WRITE_TEST
                if (Value) {
                    for (auto It = expected_.cbegin(); It!=expected_.cend(); ++It)
                        if (Value->fields_.value(It.key())!=It.value()) qInfo() << "Changed key" << It.key();
                    for (const auto& Id : Value->fields_.keys())
                        if (!expected_.contains(Id)) qInfo() << "New key" << Id;
                } else qInfo() << "Verification read failed";
#endif
                return Value && Value->fields_==expected_ && opened(File)==Key;
            }

            QString prepare(const OperationContext& Context)
            {
                auto& Key = entry_.edit_.expected_;
                cacheKey_ = Key;
                if (Context.stopToken_.stop_requested()) return error::Cancelled;
                const bool Video=tag::Video.Accepts(format_);
                if (format_=="webm" || (Video && (!tag::Audio.Accepts(format_) || options_.video_==VideoPolicy::ReadOnly)))
                    return "tag-write-read-only";
                const bool ExifOnly=tag::Heif.Accepts(format_) || format_=="webp";
                const bool Raw=tag::Raw.Accepts(format_);
                if (!ExifOnly && !Raw && !tag::Audio.Accepts(format_) && !tag::Wic.Accepts(format_)) return "tag-write-unsupported";
                components::Lease Xmp;
                bool PngXmp=false;
                if (format_=="png") {
                    for (const auto& Edit : entry_.edit_.changes_)
                        if ((!Edit.raw_ && !QStringList{"tag.title","tag.comment","tag.copyright","tag.artist"}.contains(Edit.key_)) ||
                            Edit.values_.size()>1 || Edit.before_.size()>1) PngXmp=true;
                }
                if (Raw || PngXmp) {
                    components::ComponentManager Default(components::Id::XmpToolkit,options_.libraries_);
                    const auto* Manager=&Default;
#ifdef HC_COMPONENT_TEST
                    if (options_.xmp_) Manager=options_.xmp_;
#endif
                    Xmp=Manager->Acquire();
                    if (!Xmp) return "tag-xmp-missing";
                    id3_={{"xmp",Xmp.executable_}};
                }
                if (Raw) {
                    rawPath_=resolveShare(path_);
                    if (!safePath(rawPath_)) return error::Nas;
                    raw_=open(rawPath_);
                    rawKey_=Key;
                    rawKey_.path_=rawPath_;
                    rawKey_.sidecarRev_.reset();
                    if (!raw_.Valid() || OpenedKey(raw_.Get(),rawPath_,Key.idSource_)!=rawKey_) return error::Changed;
                    path_=rawPath_.left(rawPath_.lastIndexOf('.'))+".xmp";
                    auto Side=open(path_);
                    if (!Side.Valid() && GetLastError()==ERROR_FILE_NOT_FOUND) {
                        auto Appended=open(rawPath_+".xmp");
                        if (Appended.Valid()) { path_=rawPath_+".xmp"; Side=std::move(Appended); }
                        else if (GetLastError()==ERROR_FILE_NOT_FOUND) creating_=true;
                    }
                    if (creating_) {
                        if (Key.sidecarRev_) return error::Changed;
                        Key=rawKey_;
                        Key.rev_={};
                        Key.path_=path_;
                    } else {
                        const auto Existing=OpenedKey(Side.Get(),path_,Key.idSource_);
                        if (!Existing || Key.sidecarRev_!=Existing->rev_) return error::Changed;
                        Key=*Existing;
                    }
                    format_="xmp";
                }
                if (options_.id3_) {
                    const auto& Id3=*options_.id3_;
                    const auto Review=SafeTagWriter::CompareId3(Key,Id3.version_,Id3.removeApe_);
                    if (!Review || Id3.source_!=Key || Review->details_!=Id3.details_ ||
                        (Id3.version_ && !Id3.versionApproved_) || (Id3.removeApe_ && !Id3.apeApproved_) || options_.unattended_)
                        return "tag-write-consent";
                    id3_={{"version",Id3.version_},{"removeApe",Id3.removeApe_}};
                }
                path_ = resolveShare(path_);
                if (!safePath(path_)) return error::Nas;
                Key.path_ = path_;
                original_ = open(creating_ ? rawPath_ : path_);
                if (!original_.Valid()) return GetLastError()==ERROR_SHARING_VIOLATION ? "tag-write-sharing" : "tag-write-open";
                BY_HANDLE_FILE_INFORMATION Info{};
                if (!GetFileInformationByHandle(original_.Get(),&Info)) return "tag-write-inspect";
                if (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return "tag-write-reparse";
                if (!creating_) entry_.attributes_=Info.dwFileAttributes;
                if (Info.nNumberOfLinks!=1) return error::HardLink;
                if (!creating_ && opened(original_.Get())!=Key) return error::Changed;
                if (!NetworkShare(path_).isEmpty()) {
                    const auto Source = shareMode(path_,options_);
                    if (!Source) return error::Nas;
                    const auto Probed = creating_ ? std::optional<FileKey>(Key) : OpenedKey(original_.Get(),path_,*Source);
                    if (!Probed || Probed->rev_!=Key.rev_ || (Key.idSource_!=IdSource::PathOnly && *Probed!=Key))
                        return error::Changed;
                    Key = *Probed;
                } else if (Key.idSource_==IdSource::PathOnly) return error::Changed;
                const auto& C = entry_.edit_.changes_.first();
                package_ = tag::BuiltinTagOptions(true);
                if (!package_) return "tag-package";
                auto Old = creating_ ? std::optional<ReadResult>(ReadResult{}) : read(original_.Get(),Key);
                if (!Old) return error::Changed;
                before_=expected_=Old->fields_;
                if (expected_.contains(tag::RawId({"hc",{},"Format"}))) return "tag-write-format";
                checkArt_=tag::Audio.Accepts(format_);
                if (checkArt_) {
                    const auto OriginalArt=pictures(original_.Get());
                    if (!OriginalArt) return "tag-write-art-read";
                    images_=*OriginalArt;
                }
                for (const auto& Change : entry_.edit_.changes_) {
                    if (Change.key_=="tag.artwork") {
                        if (!checkArt_ || Change.before_!=images_) return error::Changed;
                        QSet<QString> Sides;
                        QJsonArray Insertions;
                        for (const auto& Item : Change.values_) {
                            const auto& Ref=std::get<BinaryRef>(Item.value_);
                            if ((format_=="ape" || format_=="wv") &&
                                ((Ref.id_!="Front Cover" && Ref.id_!="Back Cover") || Sides.contains(Ref.id_))) return "tag-write-cover-side";
                            Sides.insert(Ref.id_);
                            if (images_.contains(Item)) continue;
                            const auto Data=options_.artwork_.value(Ref.sha256_);
                            if (Data.size()!=Ref.size_ || QCryptographicHash::hash(Data,QCryptographicHash::Sha256)!=Ref.sha256_ ||
                                !((Ref.mime_=="image/jpeg" && Data.startsWith("\xff\xd8\xff")) ||
                                (Ref.mime_=="image/png" && Data.startsWith("\x89PNG\r\n\x1a\n")))) return "tag-write-picture";
                            if (imageData_.size()+Data.size()>limits::IndexReadBytes) return "tag-write-picture";
                            Insertions.append(QJsonObject{{"offset",int(imageData_.size())},{"digest",QString::fromLatin1(Ref.sha256_.toHex())}});
                            imageData_+=Data;
                        }
                        id3_["pictures"]=Insertions;
                        images_=Change.values_;
                        updates_.insert(Change.key_,Change.values_);
                        continue;
                    }
                    if (before_.value(Change.key_)!=Change.before_) return error::Changed;
                    updates_.insert(Change.key_,Change.values_);
                }
                // A partial edit of a shared on-disk field must preserve the other component.
                for (const auto& Id : {QString("tag.track"),QString("tag.disc")}) {
                    const auto Total=Id+"Total";
                    if (updates_.contains(Id) || updates_.contains(Total)) {
                        if (!updates_.contains(Id)) updates_[Id]=before_.value(Id);
                        if (!updates_.contains(Total)) updates_[Total]=before_.value(Total);
                    }
                }
                if (updates_.contains("tag.year") || updates_.contains("tag.date")) {
                    auto Date=tag::Strings(updates_.value("tag.date",before_.value("tag.date"))).value(0);
                    const auto Year=tag::Strings(updates_.value("tag.year")).value(0);
                    if (updates_.contains("tag.year") && !updates_.contains("tag.date"))
                        Date=Year.isEmpty() ? QString() : Year.rightJustified(4,'0')+Date.mid(4);
                    bool Ok=false;
                    const auto N=Date.left(4).toLongLong(&Ok);
                    if ((!Date.isEmpty() && (!Ok || Date.size()<4)) ||
                        (updates_.contains("tag.year") && (Year.isEmpty()!=Date.isEmpty() || Year.toLongLong()!=N)))
                        return "tag-write-date-conflict";
                    updates_["tag.date"]=Date.isEmpty() ? tag::Values{} : tag::Values{{Date}};
                    updates_["tag.year"]=Date.isEmpty() ? tag::Values{} : tag::Values{{N}};
                }
                for (auto It=updates_.cbegin();It!=updates_.cend();++It) {
                    if (It.key()=="tag.artwork") continue;
                    if (It.value().isEmpty()) expected_.remove(It.key());
                    else expected_[It.key()]=It.value();
                }
                const auto Before=tag::Strings(C.before_).value(0), After=tag::Strings(C.values_).value(0);
                auto Patch = C.raw_ || options_.id3_ || updates_.size()!=1 ? std::nullopt :
                    tag::tagPatch(original_.Get(),format_,C.key_,Before.toUtf8(),After.toUtf8());
                if (!Patch) {
                    id3_["fields"]=tag::EncodeFields(updates_);
                    id3_["keepV1"]=options_.keepId3v1_;
                    id3_["oldTitle"]=tag::Strings(before_.value("tag.title")).value(0);
                }
                auto Mode = Video ? SafeTagWriter::Policy(options_,Key.rev_.size_,Patch && Patch->padding_) : WriteMode::Copy;
                if (Mode==WriteMode::Hold) return "tag-write-policy";
                range_ = Mode==WriteMode::Range;
                if (range_) {
                    original_.Reset();
                    original_ = open(path_,true);
                    if (!original_.Valid()) return "tag-write-sharing";
                    if (opened(original_.Get())!=Key || tag::bytesAt(original_.Get(),Patch->offset_,Patch->before_.size())!=Patch->before_) return error::Changed;
                }
                const auto Root = QDir(options_.config_).filePath("meta/");
                history_ = std::make_unique<JournalStore>(Root+"journal.db");
                if (!history_->Ready()) return "tag-write-journal";
                entry_.beforeHash_ = creating_ ? QCryptographicHash::hash(QByteArray("new-xmp"),QCryptographicHash::Sha256) : FileDigest(original_.Get(),{},Context.stopToken_);
                if (Context.stopToken_.stop_requested()) return error::Cancelled;
                if (entry_.beforeHash_.size()!=32) return "tag-write-hash";
                // One is the immediate expiry marker. Range journals have their own lifetime.
                const int Days=range_ || creating_ ? 7 : options_.recoveryDays_;
                entry_.expires_ = Days ? QDateTime::currentSecsSinceEpoch()+qint64(Days)*86400 : 1;
                if (Patch) patch_ = {Patch->offset_,Patch->before_,Patch->after_};
                if (range_) {
                    entry_.ranges_ = {patch_};
                    entry_.after_ = Key;
                    entry_.afterHash_ = FileDigest(original_.Get(),{{patch_.offset_,patch_.replacement_,{}}},Context.stopToken_);
                } else {
                    ULARGE_INTEGER Available{};
                    if (!GetDiskFreeSpaceExW(nativePath(QFileInfo(path_).absolutePath()).c_str(),&Available,nullptr,nullptr)) return "tag-write-space";
#ifdef HC_TAG_WRITE_TEST
                    if (options_.available_) Available.QuadPart = std::min<quint64>(Available.QuadPart,*options_.available_);
#endif
                    if (Available.QuadPart < quint64(Key.rev_.size_)) return "tag-write-space";
                    const auto Stem = path_+".hc-"+QUuid::createUuid().toString(QUuid::Id128);
                    entry_.copy_ = Stem+".tmp";
                    entry_.recovery_ = creating_ ? QString(":new-xmp:") : Stem+".bak";
                }
                if (!creating_ && opened(original_.Get())!=Key) return error::Changed;
                // The optional user backup has a separate lifetime from the
                // recovery record. Read the already pinned original (or sidecar).
                if (options_.backupOriginal_ && !creating_) {
                    const auto Trash=Root+"trash/";
                    if (!QDir().mkpath(Trash) || !SetFilePointerEx(original_.Get(),{},nullptr,FILE_BEGIN))
                        return "tag-write-backup";
                    const auto FileName=QUuid::createUuid().toString(QUuid::Id128)+"-"+QFileInfo(path_).fileName();
                    QSaveFile Saved(Trash+FileName);
                    if (!Saved.open(QIODevice::WriteOnly)) return "tag-write-backup";
                    QCryptographicHash Sum(QCryptographicHash::Sha256);
                    QByteArray Block(1<<20,Qt::Uninitialized);
                    for (qint64 Remaining=Key.rev_.size_;Remaining>0;) {
                        if (Context.stopToken_.stop_requested()) return error::Cancelled;
                        DWORD Read=0;
                        if (!ReadFile(original_.Get(),Block.data(),DWORD(std::min<qint64>(Block.size(),Remaining)),&Read,nullptr) ||
                            !Read || Saved.write(Block.constData(),Read)!=Read) return "tag-write-backup";
                        Sum.addData(QByteArrayView(Block.constData(),Read));
                        Remaining-=Read;
                    }
                    if (Sum.result()!=entry_.beforeHash_ || !Saved.commit()) return "tag-write-backup";
                }
                if (!history_->Prepare(entry_,options_.rule_ ? "rule" : "user")) return "tag-write-journal";
                prepared_ = true;
                boundary("Prepared");
                if (Context.stopToken_.stop_requested()) return error::Cancelled;
                if (range_) return {};
                WinHandle Copy(CreateFileW(nativePath(entry_.copy_).c_str(),GENERIC_READ|GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,
                    FILE_ATTRIBUTE_HIDDEN,nullptr));
                if (!Copy.Valid()) return "tag-write-create";
                const auto Failure = qScopeGuard([&] {
                    if (Copy.Valid()) {
                        FILE_DISPOSITION_INFO Delete{TRUE};
                        SetFileInformationByHandle(Copy.Get(),FileDispositionInfo,&Delete,sizeof Delete);
                    }
                });
                if (!SetFilePointerEx(original_.Get(),{},nullptr,FILE_BEGIN)) return "tag-write-copy";
                QByteArray Block(1<<20,Qt::Uninitialized);
                for (qint64 Remaining=Key.rev_.size_; Remaining>0;) {
                    if (Context.stopToken_.stop_requested()) return error::Cancelled;
                    DWORD Read=0, Written=0;
                    if (!ReadFile(original_.Get(),Block.data(),DWORD(std::min<qint64>(Block.size(),Remaining)),&Read,nullptr) || !Read ||
                        !WriteFile(Copy.Get(),Block.constData(),Read,&Written,nullptr) || Written!=Read) return "tag-write-copy";
                    Remaining -= Read;
#ifdef HC_TAG_WRITE_TEST
                    if (Remaining && Remaining==Key.rev_.size_-Read) boundary("Copying");
#endif
                }
                bool Written=false;
                if (!ExifOnly) {
                    auto Host = plugins::PluginProcess::Start(package_->executable_,package_->manifestPath_,package_->approval_,{},Context);
                    if (!Host.HasValue()) return "tag-write-host";
                    auto Result = Host.Value()->TagWriteCopy(reinterpret_cast<uintptr_t>(Copy.Get()),format_,C.key_,Before,After,Context,id3_,imageData_);
                    Host.Value()->Close();
                    Written=Result.HasValue();
#ifdef HC_TAG_WRITE_TEST
                    if (!Written) qInfo() << "Encoder" << QString::fromStdString(Result.Failure().code_);
#endif
                }
                if (!Written) {
                    if (!ExifOnly && (!tag::Wic.Accepts(format_) || format_=="png")) return "tag-write-unsupported";
                    if (!ExifOnly && FileDigest(Copy.Get())!=entry_.beforeHash_) return "tag-write-partial-encoder";
                    components::ComponentManager Default(components::Id::ExifTool,options_.libraries_);
                    const auto* Manager=&Default;
#ifdef HC_COMPONENT_TEST
                    if (options_.exif_) Manager=options_.exif_;
#endif
                    ExifToolBridge Tool(*Manager);
                    auto Code=Tool.WriteCopy(Copy.Get(),format_,updates_,Context.stopToken_);
                    if (!Code.isEmpty()) return !ExifOnly && Code==error::Missing ? "tag-write-padding-or-tool-required" : Code;
                }
                if (!FlushFileBuffers(Copy.Get())) return "tag-write-flush";
                // Remove the temporary hidden bit before certifying the candidate.
                // Read-only is applied after ReplaceFile has acquired write access.
                if (!setAttributes(Copy.Get(),creating_ ? FILE_ATTRIBUTE_ARCHIVE : entry_.attributes_ & ~FILE_ATTRIBUTE_READONLY))
                    return "tag-write-attributes";
                auto Id = opened(Copy.Get());
                Copy.Reset();
                candidate_ = open(entry_.copy_);
                const auto New = opened(candidate_.Get());
                if (!Id || !New || Id->fileId_!=New->fileId_ || New->volumeSerial_!=Key.volumeSerial_) return error::Verify;
                entry_.after_ = *New;
                entry_.afterHash_ = FileDigest(candidate_.Get(),{},Context.stopToken_);
                if (Context.stopToken_.stop_requested()) return error::Cancelled;
                if (entry_.afterHash_.size()!=32) return error::Verify;
                if (Patch) {
                    if (New->rev_.size_!=Key.rev_.size_ ||
                        tag::bytesAt(candidate_.Get(),patch_.offset_,patch_.replacement_.size())!=patch_.replacement_ ||
                        FileDigest(candidate_.Get(),{patch_},Context.stopToken_)!=entry_.beforeHash_) return error::Verify;
                } else if (!Raw) {
                    const auto Body=MediaPayload(original_.Get(),Key.rev_.size_,Context.stopToken_).Digest(format_,id3_["removeApe"].toBool(),updates_.contains("tag.artwork"));
                    if (Body.isEmpty() || MediaPayload(candidate_.Get(),New->rev_.size_,Context.stopToken_).Digest(format_,false,updates_.contains("tag.artwork"))!=Body)
                        return "tag-write-payload";
                }
                if (!matches(candidate_.Get(),*New)) return error::Verify;
                if (Context.stopToken_.stop_requested()) return error::Cancelled;
                if (!history_->Candidate(entry_)) return "tag-write-journal";
                boundary("Candidate");
                return {};
            }

            QString commit()
            {
                const auto& Key = entry_.edit_.expected_;
                boundary("BeforeReplace");
                if (options_.stop_.stop_requested()) return error::Cancelled;
                if ((!creating_ && opened(original_.Get())!=Key) || !safePath(path_)) return error::Changed;
                if (raw_.Valid()) {
                    if (resolveShare(cacheKey_.path_)!=rawPath_ || OpenedKey(raw_.Get(),rawPath_,rawKey_.idSource_)!=rawKey_ ||
                        OpenedKey(open(rawPath_).Get(),rawPath_,rawKey_.idSource_)!=rawKey_) return error::Changed;
                } else if (resolveShare(cacheKey_.path_)!=path_) return error::Changed;
                if (range_) {
                    if (tag::bytesAt(original_.Get(),patch_.offset_,patch_.original_.size())!=patch_.original_ ||
                        (Key.idSource_==IdSource::PathOnly && FileDigest(original_.Get())!=entry_.beforeHash_)) return error::Changed;
                    LARGE_INTEGER At{};
                    At.QuadPart = patch_.offset_;
                    DWORD Written = 0;
                    publishing_ = true;
#ifdef HC_TAG_WRITE_TEST
                    if (options_.tearRange_) {
                        if (SetFilePointerEx(original_.Get(),At,nullptr,FILE_BEGIN) &&
                            WriteFile(original_.Get(),patch_.replacement_.constData(),4,&Written,nullptr) && FlushFileBuffers(original_.Get()))
                            boundary("Torn");
                        return "tag-write-range";
                    }
#endif
                    if (!SetFilePointerEx(original_.Get(),At,nullptr,FILE_BEGIN) ||
                        !WriteFile(original_.Get(),patch_.replacement_.constData(),DWORD(patch_.replacement_.size()),&Written,nullptr)
                        || Written!=patch_.replacement_.size() || !FlushFileBuffers(original_.Get())) return "tag-write-range";
                } else {
                    // ReplaceFile opens the replacement for writing. Release our deny-write
                    // guard only after rechecking both aliases and the validated copy.
                    if (opened(candidate_.Get())!=entry_.after_ ||
                        !current(entry_.copy_,entry_.after_,entry_.afterHash_) ||
                        (!creating_ && !current(path_,Key,entry_.beforeHash_))) return error::Changed;
                    WinHandle Attributes;
                    if (!creating_) {
                        Attributes=WinHandle(CreateFileW(nativePath(path_).c_str(),FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                        if (Attributes.Valid() && opened(Attributes.Get())!=Key) return error::Changed;
                        if ((entry_.attributes_ & FILE_ATTRIBUTE_READONLY) &&
                            (!Attributes.Valid() || !setAttributes(Attributes.Get(),entry_.attributes_ & ~FILE_ATTRIBUTE_READONLY)))
                            return "tag-write-read-only";
                    }
                    candidate_.Reset();
                    publishing_ = true;
                    if (creating_) {
                        if (!MoveFileExW(nativePath(entry_.copy_).c_str(),nativePath(path_).c_str(),MOVEFILE_WRITE_THROUGH))
                            return "tag-write-create-conflict";
                    } else if (!ReplaceFileW(nativePath(path_).c_str(),nativePath(entry_.copy_).c_str(),nativePath(entry_.recovery_).c_str(),
                        0,nullptr,nullptr)) {
                        if (entry_.attributes_ & FILE_ATTRIBUTE_READONLY) setAttributes(Attributes.Get(),entry_.attributes_);
                        publishing_=false;
                        candidate_=open(entry_.copy_);
                        return "tag-write-replace";
                    } else {
                        if (!Attributes.Valid() || !setAttributes(Attributes.Get(),
                            (entry_.attributes_ & ~(FILE_ATTRIBUTE_NORMAL|FILE_ATTRIBUTE_READONLY)) | FILE_ATTRIBUTE_HIDDEN))
                            qCWarning(lcTagWrite) << "Cannot hide recovery file" << GetLastError();
                        WinHandle Target(CreateFileW(nativePath(path_).c_str(),FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                        const auto Published=opened(Target.Get());
                        if (!Published || Published->fileId_!=entry_.after_.fileId_ || Published->volumeSerial_!=Key.volumeSerial_ ||
                            !setAttributes(Target.Get(),entry_.attributes_)) return "tag-write-attributes";
                    }
                }
                boundary("Published");
                original_.Reset();
                auto File = open(path_);
                auto New = opened(File.Get());
                if (!New || New->fileId_!=entry_.after_.fileId_ || New->volumeSerial_!=Key.volumeSerial_) return error::Verify;
                entry_.after_ = *New;
                if (!history_->Advance(entry_,Phase::Replaced)) return "tag-write-journal";
                boundary("Replaced");
                if (!range_ && !creating_) {
                    auto Backup = open(entry_.recovery_);
                    auto Id = opened(Backup.Get());
                    if (!Id || Id->fileId_!=Key.fileId_ || Id->volumeSerial_!=Key.volumeSerial_ ||
                        FileDigest(Backup.Get())!=entry_.beforeHash_) return "tag-write-backup";
                }
                if (FileDigest(File.Get())!=entry_.afterHash_ || !matches(File.Get(),*New)) return error::Verify;
                if (!creating_ && options_.preserveTime_) {
                    WinHandle Times(CreateFileW(nativePath(path_).c_str(),FILE_WRITE_ATTRIBUTES|FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                    const auto Ticks = quint64(Key.rev_.mtime_);
                    FILETIME Time{DWORD(Ticks),DWORD(Ticks>>32)};
                    if (!Times.Valid() || opened(Times.Get())!=New || !SetFileTime(Times.Get(),nullptr,nullptr,&Time)) return "tag-write-time";
                }
                New = opened(File.Get());
                if (!New || opened(open(path_).Get())!=New ||
                    (!creating_ && options_.preserveTime_ && New->rev_.mtime_!=Key.rev_.mtime_)) return error::Verify;
                entry_.after_ = *New;
                if (!history_->Advance(entry_,Phase::Verified)) return "tag-write-journal";
                boundary("Verified");
                const auto Database = QDir(options_.config_).filePath("meta/meta.db");
                SqliteMetaStore Store(Database,QString::fromStdString(package_->approval_.reviewed_.sha256_));
                // Never move the stale field set to a new identity.
                // Metadata reads intentionally use a path key on network shares.
                auto CacheAfter = cacheKey_;
                CacheAfter.rev_ = New->rev_;
                if (cacheKey_.idSource_!=IdSource::PathOnly) CacheAfter = *New;
                if (!Store.Invalidate(cacheKey_).HasValue() || (!raw_.Valid() && !Store.Put({ReadState::Hit,CacheAfter,0,expected_}).HasValue()))
                    qCWarning(lcTagWrite) << "Verified write, metadata cache refresh deferred";
                if (!history_->Advance(entry_,Phase::Done)) return "tag-write-journal";
                if (!raw_.Valid()) CompositeMetaStore::Written(Database, {ReadState::Hit, CacheAfter, 0, expected_});
                boundary("Done");
                if (entry_.expires_==1 && !history_->DiscardVerified(entry_))
                    qCWarning(lcTagWrite) << "Deferred recovery cleanup";
                return {};
            }

            WriteOptions options_;
            JournalEntry entry_;
            FileKey cacheKey_;
            QString path_, format_;
            std::optional<tag::Options> package_;
            tag::FieldMap before_,expected_,updates_;
            tag::Values images_;
            bool checkArt_=false;
            QByteArray imageData_;
            RangeBackup patch_;
            QJsonObject id3_;
            std::unique_ptr<JournalStore> history_;
            WinHandle original_, candidate_, raw_;
            FileKey rawKey_;
            QString rawPath_;
            bool creating_=false;
            bool range_ = false, prepared_ = false, publishing_ = false;
        };
    }

    std::optional<QList<TagValue>> SafeTagWriter::Artwork(const FileKey& Key,
        QHash<QByteArray,QByteArray>* Images,std::stop_token Stop)
    {
        const auto Format=QFileInfo(Key.path_).suffix().toLower();
        const auto Package=tag::BuiltinTagOptions();
        if (!Package || !tag::Audio.Accepts(Format)) return {};
        auto File=open(Key.path_);
        if (!File.Valid() || OpenedKey(File.Get(),Key.path_,Key.idSource_)!=Key) return {};
        auto Art=readPictures(*Package,File.Get(),Format,Images,Stop);
        if (OpenedKey(File.Get(),Key.path_,Key.idSource_)!=Key) return {};
        return Art;
    }

    std::optional<Id3Comparison> SafeTagWriter::CompareId3(const FileKey& Key, int Version, bool RemoveApe)
    {
        if (!Key.path_.endsWith(".mp3",Qt::CaseInsensitive) || (Version!=0 && Version!=3 && Version!=4) ||
            (!Version && !RemoveApe)) return {};
        auto File=open(Key.path_);
        const auto Package=tag::BuiltinTagOptions(true);
        if (!Package || !File.Valid() || OpenedKey(File.Get(),Key.path_)!=Key) return {};
        const auto Header=tag::bytesAt(File.Get(),0,10);
        if (!Header.startsWith("ID3") || (Header[3]!=3 && Header[3]!=4)) return {};
        auto Batch=tag::ReadHandles(*Package,{{{reinterpret_cast<uintptr_t>(File.Get()),"mp3"},Key}},{},{});
        if (Batch.results_.size()!=1 || Batch.results_.first().state_!=ReadState::Hit || Batch.results_.first().truncated_ ||
            OpenedKey(File.Get(),Key.path_)!=Key) return {};
        Id3Comparison Result{Key,Version,RemoveApe};
        if (Version) Result.details_ << QObject::tr("ID3v2.%1 → ID3v2.%2").arg(int(Header[3])).arg(Version);
        const auto& Fields=Batch.results_.first().fields_;
        for (auto It=Fields.cbegin(); It!=Fields.cend(); ++It) {
            const auto Raw=tag::ParseRawId(It.key());
            if (!Raw) continue;
            if (RemoveApe && Raw->scheme_=="ape")
                Result.details_ << QObject::tr("APE %1 삭제 · ID3 값이 있으면 유지").arg(Raw->name_);
            if (Version==3 && Raw->scheme_=="id3v2" && (It->size()>1 || Raw->name_.startsWith("TD")))
                Result.details_ << QObject::tr("%1 · 다중 값 또는 날짜 표현 손실 가능").arg(Raw->name_);
        }
        Result.details_.sort();
        return Result;
    }

    storage::Result<JobHandle> SafeTagWriter::Submit(FileJobService& Jobs, ChangeSet Edit, WriteOptions Options)
    {
        if (!Edit.expected_.IsValid() || (Edit.changes_.isEmpty() || Edit.changes_.size()>64) || !QDir::isAbsolutePath(Options.config_)
            || (Options.recoveryDays_!=0 && Options.recoveryDays_!=1 && Options.recoveryDays_!=7 && Options.recoveryDays_!=30) || Options.sequence_<0) return Error{ErrorCategory::InvalidRequest,"tag-write-request"};
        QSet<QString> Seen;
        const auto Format=QFileInfo(Edit.expected_.path_).suffix().toLower();
        for (const auto& Field : Edit.changes_) {
            const auto* Spec=tag::Definition(Field.key_);
            if (!Spec || Field.raw_!=tag::ParseRawId(Field.key_) || Field.type_!=Spec->type_ || Seen.contains(Field.key_) ||
                !tag::ValidValues(Field.key_,Field.before_) || !tag::ValidValues(Field.key_,Field.values_) ||
                (Field.before_==Field.values_ && !Options.id3_))
                return Error{ErrorCategory::Unsupported,"tag-write-field"};
            if (Format=="wma" && Field.key_=="tag.artist" && Field.values_.size()>1)
                return Error{ErrorCategory::Unsupported,"tag-write-wma-artist"};
            if (Field.raw_) {
                if (!tag::RawIssue(Format,*Field.raw_).isEmpty()) return Error{ErrorCategory::Unsupported,"tag-write-raw"};
                for (const auto& Other : Edit.changes_)
                    if (tag::RawAlias(Field.key_,Other.key_)) return Error{ErrorCategory::InvalidRequest,"tag-write-conflict"};
            }
            Seen.insert(Field.key_);
        }
        if (Options.run_.isEmpty()) Options.run_ = QUuid::createUuid().toString(QUuid::Id128);
        JobRequest Request;
        Request.correlationId_ = (Options.rule_ ? "hc.rule." : "") + Options.run_.toStdString();
        Request.metadata_.source_ = Edit.expected_.path_.toStdString();
        Request.metadata_.label_ = QObject::tr("태그 쓰기").toStdString();
        Request.resourceLanes_ = {"path:" + Request.metadata_.source_,"metadata-journal"};
        if (tag::Raw.Accepts(QFileInfo(Edit.expected_.path_).suffix())) {
            const auto Name=Edit.expected_.path_;
            Request.resourceLanes_.push_back("path:"+(Name.left(Name.lastIndexOf('.'))+".xmp").toStdString());
            Request.resourceLanes_.push_back("path:"+(Name+".xmp").toStdString());
        }
        Request.operation_.stopToken_ = Options.stop_;
        Request.maxRetries_ = 0;
        return Jobs.Submit({std::move(Request),std::make_unique<WriteJob>(std::move(Edit),std::move(Options))});
    }
}
