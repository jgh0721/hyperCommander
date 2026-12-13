#include "stdafx.h"
#include "creatorRegistry.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/builtinPluginCatalog.hpp"

#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/builtinIso.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/isoRewrite.hpp"
#include "pluginHost/hostedDataProviders.hpp"
#include "pluginHost/pluginApplicationRule.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "externalLibs/TotalCommander/wcxhead.h"

namespace hc::archive {
using namespace storage;
using namespace plugins;
namespace {
Error Failure(const char* Code) { return {ErrorCategory::Unavailable, Code, {"archive-create"}}; }
std::string IsoHash(const PluginManifest& Manifest)
{
    for (const auto& [Name, Hash] : Manifest.dependencies_) if (QFileInfo(QString::fromStdString(Name)).fileName() == "hc_iso_core.dll") return Hash;
    return {};
}
Result<Unit> CompareFile(const QString& Left, const QString& Right, OperationContext Context)
{
    QFile A(Left), B(Right); if (!A.open(QIODevice::ReadOnly) || !B.open(QIODevice::ReadOnly) || A.size() != B.size()) return Failure("archive-create-verification-size");
    while (!A.atEnd()) {
        if (const auto Stop = Context.Check({"archive-create"})) return *Stop;
        const auto Data = A.read(1024 * 1024), Other = B.read(1024 * 1024);
        if (Data.isEmpty() || Data != Other) return Failure("archive-create-verification-content");
    }
    return Unit{};
}
Result<Unit> VerifyWcx(const std::shared_ptr<IArchiveBackend>& Backend, const QString& Archive, const OutputPlan& Plan,
    const QString& Input, const QString& Temporary, OperationContext Context, bool RequireEncrypted = false)
{
    std::map<QString, const PlannedEntry*> Expected;
    for (const auto& Entry : Plan.entries_) Expected.emplace(Entry.member_, &Entry);
    auto Listed = Backend->Enumerate(Archive.toStdString(), false, Context); if (!Listed.HasValue()) return Listed.Failure();
    std::vector<ArchiveHeader> Headers;
    for (;;) {
        auto Page = Listed.Value()->Next(128, Context); if (!Page.HasValue()) return Page.Failure();
        for (auto& Header : Page.Value().entries_) Headers.push_back(std::move(Header));
        if (Headers.size() > Expected.size()) return Failure("archive-create-verification-extra-entry");
        if (Page.Value().end_) break;
    }
    Listed.Value().reset(); if (Headers.size() != Expected.size()) return Failure("archive-create-verification-entry-count");
    std::vector<uint32_t> Ordinals;
    for (size_t I = 0; I < Headers.size(); ++I) if (!Headers[I].directory_) Ordinals.push_back(uint32_t(I));
    std::unique_ptr<IArchiveReadSession> Session;
    if (!Ordinals.empty()) {
        auto Opened = Backend->OpenReadSession(Archive.toStdString(), std::move(Ordinals), Context);
        if (Opened.HasValue()) Session = std::move(Opened.Value());
        else if (Opened.Failure().category_ != ErrorCategory::Unsupported || Opened.Failure().code_ != "archive-stream-unsupported") return Opened.Failure();
    }
    for (size_t I = 0; I < Headers.size(); ++I) {
        const auto& Header = Headers[I];
        if (RequireEncrypted && !Header.directory_ && Header.size_ && !Header.encrypted_)
            return Failure("archive-create-security-verification");
        auto Name = QString::fromStdString(Header.name_); Name.replace('\\', '/'); if (Name.endsWith('/')) Name.chop(1);
        const auto Found = Expected.find(Name); if (Found == Expected.end() || Found->second->source_.entry_.directory_ != Header.directory_) return Failure("archive-create-verification-path");
        if (!Header.directory_ && Session) {
            QFile Source(QDir(Input).filePath(Name));
            if (!Source.open(QIODevice::ReadOnly) || uint64_t(Source.size()) != Header.size_) return Failure("archive-create-verification-size");
            for (;;) {
                auto Chunk = Session->Read(uint32_t(I), 1024 * 1024, Context); if (!Chunk.HasValue()) return Chunk.Failure();
                const auto& Bytes = Chunk.Value().bytes_;
                const auto Data = Source.read(qint64(Bytes.size()));
                if (Data.size() != qsizetype(Bytes.size()) || !std::equal(Bytes.begin(), Bytes.end(), reinterpret_cast<const std::byte*>(Data.constData())))
                    return Failure("archive-create-verification-content");
                if (Chunk.Value().eof_) { if (!Source.atEnd()) return Failure("archive-create-verification-truncated"); break; }
                if (Bytes.empty()) return Failure("archive-create-verify-no-progress");
            }
        } else if (!Header.directory_) {
            const auto Output = QDir(Temporary).filePath("verify.bin");
            auto Extracted = Backend->Extract(Archive.toStdString(), Header, Output.toStdString(), Context); if (!Extracted.HasValue()) return Extracted.Failure();
            auto Compared = CompareFile(Output, QDir(Input).filePath(Name), Context); if (!Compared.HasValue()) return Compared;
            if (!QFile::remove(Output)) return Failure("archive-create-verification-cleanup");
        }
        Expected.erase(Found);
    }
    return Expected.empty() ? Result<Unit>(Unit{}) : Result<Unit>(Failure("archive-create-verification-missing-entry"));
}
Result<Unit> VerifyDopus(std::shared_ptr<PluginProcess> Process, const QString& Archive, const OutputPlan& Plan,
    const QString& Input, const QString& Temporary, OperationContext Context)
{
    const auto Cache = QDir(Temporary).filePath("dopus-cache"); if (!QDir().mkdir(Cache)) return Failure("archive-create-dopus-cache");
    auto Store = MakeNativeContentStore(Cache.toStdString()); if (!Store.HasValue()) return Store.Failure();
    auto Mounted = MakeHostedDopusVfsProvider(Process, {"archive-create-dopus"}, Store.Value(), false, Archive); if (!Mounted.HasValue()) return Mounted.Failure();
    std::map<QString, const PlannedEntry*> Expected; for (const auto& Entry : Plan.entries_) Expected.emplace(Entry.member_, &Entry);
    std::vector<std::pair<Locator, QString>> Directories{{Mounted.Value().root_, {}}};
    for (size_t I = 0; I < Directories.size(); ++I) {
        auto Cursor = Mounted.Value().reader_->Enumerate(Directories[I].first, Context).get(); if (!Cursor.HasValue()) return Cursor.Failure();
        std::vector<EntrySnapshot> Entries;
        for (;;) {
            auto Page = Cursor.Value()->Next(128, Context).get(); if (!Page.HasValue()) return Page.Failure();
            Entries.insert(Entries.end(), Page.Value().entries_.begin(), Page.Value().entries_.end()); if (Page.Value().end_) break;
            if (Page.Value().entries_.empty()) return Failure("archive-create-dopus-list-no-progress");
        }
        Cursor.Value().reset();
        for (const auto& Entry : Entries) {
            const auto Leaf = QString::fromStdString(Entry.name_); if (!IsSafeArchiveName(Leaf)) return Failure("archive-create-verification-path");
            const auto Name = Directories[I].second.isEmpty() ? Leaf : Directories[I].second + '/' + Leaf;
            const auto Found = Expected.find(Name); if (Found == Expected.end() || Found->second->source_.entry_.directory_ != Entry.directory_) return Failure("archive-create-verification-path");
            if (Entry.directory_) Directories.emplace_back(Entry.locator_, Name);
            else {
                auto Stream = Mounted.Value().reader_->OpenRead(Entry.id_, Context).get(); if (!Stream.HasValue()) return Stream.Failure();
                QFile Source(QDir(Input).filePath(Name)); if (!Source.open(QIODevice::ReadOnly) || uint64_t(Source.size()) != Entry.size_) return Failure("archive-create-verification-size");
                for (;;) {
                    auto Chunk = Stream.Value()->Read(1024 * 1024, Context).get(); if (!Chunk.HasValue()) return Chunk.Failure();
                    const auto Data = Source.read(qint64(Chunk.Value().bytes_.size()));
                    if (Data.size() != qsizetype(Chunk.Value().bytes_.size()) || !std::equal(Chunk.Value().bytes_.begin(), Chunk.Value().bytes_.end(), reinterpret_cast<const std::byte*>(Data.constData()))) return Failure("archive-create-verification-content");
                    if (Chunk.Value().eof_) { if (!Source.atEnd()) return Failure("archive-create-verification-truncated"); break; }
                    if (Chunk.Value().bytes_.empty()) return Failure("archive-create-dopus-read-no-progress");
                }
            }
            Expected.erase(Found);
        }
    }
    return Expected.empty() ? Result<Unit>(Unit{}) : Result<Unit>(Failure("archive-create-verification-missing-entry"));
}
}
bool ValidCreationPassword(QStringView Text, std::string_view Format)
{
    if (Text.isEmpty() || Text.size() > 4096 || Text.contains(QChar::Null) || !Text.isValidUtf16()) return false;
    return Format == "7z" || ((Format == "zip" || Format == "zipx") && Text.size() <= 99
        && std::ranges::all_of(Text, [](QChar C) { return C.unicode() >= 32 && C.unicode() <= 126; }));
}

namespace {
void BindPassword(OperationContext& Context, const QString& Target, const Password& Secret)
{
    // This context is local to a synchronous output call. Session clients
    // prefer interactionStart over passwordPrompt, including on queued jobs.
    Context.interactionStart_ = {};
    Context.interactionPrompt_ = {};
    Context.passwordPrompt_ = [Target, &Secret](const std::string& Subject, unsigned Attempt, const OperationContext& C) -> Result<Password> {
        if (const auto Stop = C.Check({"archive-create"})) return *Stop;
        if (Attempt != 1 || QDir::fromNativeSeparators(QString::fromStdString(Subject)) != QDir::fromNativeSeparators(Target))
            return Error{ErrorCategory::AccessDenied, "archive-create-security-verification"};
        return Password(Secret.Value());
    };
}

Result<Unit> VerifyStandard(const QString& Target, const std::string& Format, const OutputPlan& Plan,
    const QString& Input, const QString& Temporary, OperationContext Context, const Password* Secret = nullptr)
{
    QFile File(Target);
    if (QFileInfo(Target).isSymLink() || !File.open(QIODevice::ReadOnly)
        || (Format == "7z" ? File.read(6) != QByteArray::fromHex("377abcaf271c")
            : Format != "zip" || File.read(4) != QByteArray::fromHex("504b0304")))
        return Failure("archive-create-security-verification");
    Context.interactionStart_ = {};
    Context.interactionPrompt_ = {};
    Context.passwordPrompt_ = {};
    if (Secret) BindPassword(Context, Target, *Secret);
    // Always use a fresh, independent decoder. A successful plugin read alone
    // does not establish that the advertised format or encryption is real.
    return VerifyWcx(MakeApprovedWcxBackend(BuiltinSevenZipOptions()), Target, Plan, Input, Temporary, Context, Secret != nullptr);
}

Result<PreparedArchiveOutput> MakeSfx(const PreparedArchiveOutput& Payload, const QString& Temporary, OperationContext Context)
{
    QFile Module(":/hc/archive/7z.sfx");
    if (!Module.open(QIODevice::ReadOnly)) return Failure("archive-create-sfx-module");
    const auto Prefix = Module.readAll();
    if (hc::crypto::Sha256::Hash(Prefix).toHex() != HC_SFX_SHA256) return Failure("archive-create-sfx-module");
    QFile Source(Payload.path_), Output(QDir(Temporary).filePath("archive.exe"));
    if (!Source.open(QIODevice::ReadOnly) || Source.peek(6) != QByteArray::fromHex("377abcaf271c")
        || !Output.open(QIODevice::ReadWrite | QIODevice::NewOnly) || Output.write(Prefix) != Prefix.size())
        return Failure("archive-create-sfx-write");
    hc::crypto::Sha256 Written, Checked;
    const auto Size = Source.size();
    if (Size < 32 || Size > std::numeric_limits<qint64>::max() - Prefix.size()) return Failure("archive-create-sfx-write");
    while (!Source.atEnd()) {
        if (const auto Stop = Context.Check({"archive-create"})) return *Stop;
        const auto Chunk = Source.read(1024 * 1024);
        if (Chunk.isEmpty() || Output.write(Chunk) != Chunk.size()) return Failure("archive-create-sfx-write");
        Written.AddData(Chunk);
    }
    if (!Output.flush() || Output.size() != Prefix.size() + Size || !Output.seek(0) || Output.read(Prefix.size()) != Prefix)
        return Failure("archive-create-sfx-write");
    while (!Output.atEnd()) {
        if (const auto Stop = Context.Check({"archive-create"})) return *Stop;
        const auto Chunk = Output.read(1024 * 1024);
        if (Chunk.isEmpty()) return Failure("archive-create-sfx-write");
        Checked.AddData(Chunk);
    }
    if (Checked.Result() != Written.Result()) return Failure("archive-create-sfx-write");
    return PreparedArchiveOutput{Output.fileName(), Payload.lifetime_};
}
}
QByteArray CreatorManifestIdentity(const PluginManifest& Manifest)
{ return hc::crypto::Sha256::Hash(EncodeManifest(Manifest)).toHex(); }
CreatorRuntime ExternalCreator(const QJsonObject& Record, PluginFormat Format, const QString& SettingsDirectory)
{
    CreatorRuntime Out; Out.available_ = false;
    const auto Reviewed = ParseManifest(settings::JsonBytes(Record["hostReviewed"])); if (!Reviewed.HasValue() || Reviewed.Value().format_ != Format) { Out.status_ = QObject::tr("실행 승인 필요"); return Out; }
    auto& Options = Out.options_; Options.approval_ = {Reviewed.Value(), true, false, Reviewed.Value().permissions_};
    Options.executable_ = QCoreApplication::applicationDirPath() + "/hc-plugin-host-x64.exe"; Options.manifestPath_ = Record["hostManifest"].toString();
    const auto Root = Reviewed.Value().packageRoot_.empty() ? QFileInfo(Options.manifestPath_).absolutePath() : QString::fromStdString(Reviewed.Value().packageRoot_);
    Options.binaryPath_ = QDir(Root).filePath(QString::fromStdString(Reviewed.Value().binary_));
    const auto Id = (Format == PluginFormat::Wcx ? "wcx." : "dopus.") + Reviewed.Value().id_.substr(0, 96) + '.'
        + hc::crypto::Sha256::Hash(Options.manifestPath_.toUtf8()).toHex().left(12).toStdString();
    Options.defaultIniPath_ = hc::defaults::PluginIniFile(SettingsDirectory, "wcx", QString::fromStdString(Id));
    auto& Descriptor = Out.descriptor_; Descriptor.id_ = Id; Descriptor.displayName_ = QFileInfo(Options.binaryPath_).fileName().toStdString();
    Descriptor.kind_ = Format == PluginFormat::Wcx ? ArchiveCreatorKind::Wcx : ArchiveCreatorKind::DopusVfs;
    Descriptor.identity_ = {Reviewed.Value().sha256_, Reviewed.Value()};
    const auto Evidence = Record["archiveCreation"].toObject();
    if ((Evidence["version"] == 1 || Evidence["version"] == 2) && Evidence["identity"].toString().toLatin1() == CreatorManifestIdentity(Reviewed.Value())) {
        Descriptor.configuration_ = Evidence["configure"].toBool() && Reviewed.Value().permissions_.contains(Permission::UserInterface) ? ArchiveConfigurationKind::PluginDialog : ArchiveConfigurationKind::None;
        for (const auto Value : Evidence["formats"].toArray()) {
            const auto Name = Value.toString().toStdString();
            const bool Standard = Evidence["version"] == 2 && Evidence["repack"].toArray().contains(Value);
            Descriptor.formats_.push_back({Name, Name, ArchiveSettingsKind::External, ArchiveCreationEvidence::VerifiedPackage,
                0, Standard, Standard && Evidence["wcxPassword"].toArray().contains(Value)});
        }
    }
    const auto Rule = PluginApplicationRule::Parse(Record["application"]);
    Out.available_ = Record["hostEnabled"].toBool(hc::defaults::DefaultValue("pluginRecord/hostEnabled").toBool()) && Rule.HasValue() && Rule.Value().Enabled() && ValidateArchiveCreator(Descriptor).HasValue();
    if (!Out.available_) Out.status_ = QObject::tr("설정 또는 실행 승인을 확인하십시오."); return Out;
}
std::vector<CreatorRuntime> CreatorCatalog(settings::Repository& Settings)
{
    std::vector<CreatorRuntime> Out;
    CreatorRuntime Seven; Seven.options_ = BuiltinSevenZipOptions(); Seven.descriptor_ = {"builtin.7zip", "7-Zip", ArchiveCreatorKind::BuiltinSevenZip,
        {Seven.options_.approval_.reviewed_.sha256_, Seven.options_.approval_.reviewed_}, ArchiveConfigurationKind::BuiltinDialog,
        {{"7z", "7z", ArchiveSettingsKind::SevenZip, ArchiveCreationEvidence::BuiltinAdapter, 1}, {"zip", "zip", ArchiveSettingsKind::SevenZip, ArchiveCreationEvidence::BuiltinAdapter, 1},
         {"zipx", "zipx", ArchiveSettingsKind::SevenZip, ArchiveCreationEvidence::BuiltinAdapter, 1}}}; Out.push_back(Seven);
    CreatorRuntime Iso; Iso.options_ = BuiltinIsoOptions(); Iso.descriptor_ = {"builtin.iso", "ISO", ArchiveCreatorKind::BuiltinIso,
        {IsoHash(Iso.options_.approval_.reviewed_), {}}, ArchiveConfigurationKind::BuiltinDialog,
        {{"iso", "iso", ArchiveSettingsKind::Iso, ArchiveCreationEvidence::BuiltinAdapter, 1}}}; Out.push_back(Iso);
    for (auto& Creator : Out) {
        const auto Id = Creator.descriptor_.kind_ == ArchiveCreatorKind::BuiltinSevenZip ? "builtin.sevenzip" : "builtin.iso";
        const auto Rule = PluginApplicationRule::Parse(BuiltinApplication(Settings.Read(settings::Section::Plugins).toObject(), Id));
        auto& Formats = Creator.descriptor_.formats_;
        std::erase_if(Formats, [&](const auto& Format) {
            if (!Rule.HasValue()) return true;
            const auto Allowed = Rule.Value().Matches(QStringLiteral("file.") + QString::fromStdString(Format.extension_));
            return !Allowed.HasValue() || !Allowed.Value();
        });
        if (Formats.empty()) { Creator.available_ = false; Creator.status_ = QObject::tr("플러그인 관리의 적용 조건에서 제외되었습니다."); }
    }
    for (const auto& [Group, Format] : {std::pair{"wcx", PluginFormat::Wcx}, {"dopusVfs", PluginFormat::DopusVfs}})
        for (const auto Value : Settings.Plugins(Group)) { auto Creator = ExternalCreator(Value.toObject(), Format, QFileInfo(Settings.FileName()).absolutePath()); if (!Creator.descriptor_.formats_.empty()) Out.push_back(std::move(Creator)); }
    return Out;
}
Result<Unit> RevalidateCreator(const CreatorRuntime& Creator, OperationContext Context)
{
    if (!Creator.available_) return Failure("archive-create-creator-unavailable");
    auto Inspected = InspectManifestFile(Creator.options_.manifestPath_, Context); if (!Inspected.HasValue()) return Inspected.Failure();
    if (!Creator.options_.approval_.approved_ || Inspected.Value().manifest_ != Creator.options_.approval_.reviewed_) return Error{ErrorCategory::AccessDenied, "plugin-review-required", {"archive-create"}};
    const auto Identity = Creator.descriptor_.kind_ == ArchiveCreatorKind::BuiltinIso
        ? ArchiveCreatorIdentity{IsoHash(Inspected.Value().manifest_), {}} : ArchiveCreatorIdentity{Inspected.Value().manifest_.sha256_, Inspected.Value().manifest_};
    if (Identity != Creator.descriptor_.identity_) return Error{ErrorCategory::StaleRevision, "archive-creator-identity-changed", {"archive-create"}};
    return Unit{};
}
static Result<PreparedArchiveOutput> CreatePayload(const CreatorRuntime& Creator, const ArchiveCreateSettings& Settings,
    std::string Format, const OutputPlan& Plan, const QString& Input, const QString& Temporary, OperationContext Context, std::shared_ptr<IArchiveBackend> Backend, bool TrySettings)
{
    auto SettingsLease = AcquireCreatorSettings(Creator, Context, TrySettings); if (!SettingsLease.HasValue()) return SettingsLease.Failure();
    auto Checked = RevalidateCreator(Creator, Context); if (!Checked.HasValue()) return Checked.Failure();
    if (Creator.descriptor_.kind_ == ArchiveCreatorKind::BuiltinIso) {
        const auto& Value = std::get<IsoCreateSettings>(Settings); iso::RewriteRequest Request;
        Request.profile_ = uint32_t(Value.profile_); Request.volumeLabel_ = Value.volumeLabel_; Request.maxImageBytes_ = Value.maxImageBytes_;
        Request.shareDuplicateContents_ = Value.shareDuplicateContents_; Request.timestampUtc_ = Value.timestampUtc_; Request.explicitTimestamp_ = true; Request.verifyContents_ = Value.verifyContents_;
        Request.temporaryBase_ = Temporary;
        for (size_t Index = 0; Index < Plan.entries_.size(); ++Index) {
            const auto& Entry = Plan.entries_[Index];
            const auto Path = Plan.inputPaths_.empty() ? QDir(Input).filePath(Entry.member_) : Plan.inputPaths_[Index];
            Request.sources_.push_back({Path.toStdString(), Entry.member_.toStdString(), Entry.source_.entry_.directory_,
                {Value.preserveEntryTimes_ ? Entry.source_.entry_.modifiedUtcMs_ : Value.timestampUtc_ * 1000, Entry.source_.entry_.attributes_ & 0x27u, 0x27, 1}});
        }
        auto Prepared = iso::PrepareRewrite(std::move(Request), Context).get(); if (!Prepared.HasValue()) return Prepared.Failure();
        return PreparedArchiveOutput{Prepared.Value()->Path(), Prepared.Value()};
    }
    const auto Target = QDir(Temporary).filePath("archive." + QString::fromStdString(Format));
    if (Creator.descriptor_.kind_ == ArchiveCreatorKind::DopusVfs) {
        auto Started = PluginProcess::Start(Creator.options_.executable_, Creator.options_.manifestPath_, Creator.options_.approval_, Creator.options_.limits_, Context, Creator.options_.defaultIniPath_); if (!Started.HasValue()) return Started.Failure();
        auto Process = std::shared_ptr<PluginProcess>(std::move(Started.Value())); QJsonArray Names;
        const auto SourceDirectory = Plan.inputDirectory_.isEmpty() ? Input : Plan.inputDirectory_;
        std::set<QString> Selected;
        for (const auto& Entry : Plan.entries_) Selected.insert(Entry.member_.section('/', 0, 0));
        for (const auto& Name : Selected) Names.append(Name);
        auto Written = Process->DataCall(WireKind::StorageMutate, {{"action", "create-archive"}, {"archive", Target}, {"input", SourceDirectory}, {"names", Names}}, Context); if (!Written.HasValue()) return Written.Failure();
        auto Verified = VerifyDopus(Process, Target, Plan, SourceDirectory, Temporary, Context); if (!Verified.HasValue()) return Verified.Failure();
    } else {
        ArchiveUpdate Update; Update.archive_ = Target.toStdString(); Update.inputDirectory_ = (Plan.inputDirectory_.isEmpty() ? Input : Plan.inputDirectory_).toStdString();
        for (const auto& Entry : Plan.entries_) Update.add_.push_back(Entry.member_.toStdString() + (Entry.source_.entry_.directory_ ? "/" : ""));
        if (Creator.descriptor_.kind_ == ArchiveCreatorKind::BuiltinSevenZip) {
            for (const auto& Path : Plan.inputPaths_) Update.sourcePaths_.push_back(Path.toStdString());
            const auto& Value = std::get<SevenZipCreateSettings>(Settings); Update.encrypt_ = Value.encrypt_;
            Update.creation_ = ArchiveCreationOptions{Value.level_, Value.solid_ != ArchiveSolidMode::Off, Value};
        } else {
            Update.createNew_ = true;
            Update.encrypt_ = std::get<ExternalArchiveCreateSettings>(Settings).useWcxPassword_;
        }
        if (Creator.descriptor_.kind_ == ArchiveCreatorKind::BuiltinSevenZip && !Update.encrypt_
            && Creator.options_.approval_.granted_.contains(Permission::WriteContent)
            && Creator.options_.manifestPath_ == BuiltinSevenZipOptions().manifestPath_) {
            Update.plannedSources_.reserve(Plan.entries_.size());
            for (size_t Index = 0; Index < Plan.entries_.size(); ++Index) {
                const auto& Entry = Plan.entries_[Index].source_.entry_;
                auto& Metadata = Update.plannedSources_.emplace_back();
                const auto Time = Entry.hints_.find("archiveWriteTicks");
                if (Entry.locator_.kind_ != LocatorKind::Local || !Entry.locator_.nesting_.empty()
                    || !Entry.id_.revision_ || Time == Entry.hints_.end() || Index >= Plan.inputPaths_.size()
                    || QDir::fromNativeSeparators(QString::fromStdString(Entry.locator_.root_)) != Plan.inputPaths_[Index]) continue;
                bool Valid = false;
                const auto Ticks = QString::fromStdString(Time->second).toULongLong(&Valid);
                if (Valid) Metadata.emplace(ArchiveUpdate::NativeSource{*Entry.id_.revision_, Entry.size_, Ticks, Entry.attributes_});
            }
            const auto Written = CreateBuiltinSevenZipArchive(Update, Context);
            Update.plannedSources_.clear();
            if (Written.HasValue()) return PreparedArchiveOutput{Target, {}};
            // A package on a junction or traverse-only install can use its isolated host.
            if (Written.Failure().code_ != "sevenzip-native-package-pin" && Written.Failure().code_ != "sevenzip-native-package-path"
                && Written.Failure().code_ != "sevenzip-native-package-load") return Written.Failure();
        }
        if (!Backend) Backend = MakeApprovedWcxBackend(Creator.options_);
        auto Written = Backend->Update(std::move(Update), Context); if (!Written.HasValue()) return Written.Failure();
        if (Creator.descriptor_.kind_ == ArchiveCreatorKind::Wcx) { auto Verified = VerifyWcx(Backend, Target, Plan, Plan.inputDirectory_.isEmpty() ? Input : Plan.inputDirectory_, Temporary, Context); if (!Verified.HasValue()) return Verified.Failure(); }
    }
    return PreparedArchiveOutput{Target, {}};
}
Result<PreparedArchiveOutput> CreatePreparedArchive(const CreatorRuntime& Creator, const ArchiveCreateSettings& Settings,
    std::string Format, const OutputPlan& Plan, const QString& Input, const QString& Temporary, OperationContext Context,
    std::shared_ptr<IArchiveBackend> Backend, bool TrySettings, bool SelfExtracting, const Password* Secret)
{
    const auto* External = std::get_if<ExternalArchiveCreateSettings>(&Settings);
    const auto* Seven = std::get_if<SevenZipCreateSettings>(&Settings);
    const bool Direct = External && External->useWcxPassword_;
    const bool Encrypt = Seven ? Seven->encrypt_ : External && External->encrypt_;
    if (SelfExtracting && (Format != "7z" || (Seven && !SupportsSfxMethod(*Seven))))
        return Failure("archive-create-sfx-method");
    if (External && (Encrypt || SelfExtracting || Direct || External->encryptHeaders_)) {
        const auto& Formats = Creator.descriptor_.formats_;
        const auto It = std::ranges::find(Formats, Format, &ArchiveCreateCapabilities::format_);
        if (It == Formats.end() || !It->verifiedRepack_ || (Encrypt && !Secret)
            || (External->encryptHeaders_ && (!Encrypt || Format != "7z"))
            || (Direct && (!It->verifiedWcxPassword_ || !Encrypt || External->encryptHeaders_ || SelfExtracting
                || Creator.descriptor_.kind_ != ArchiveCreatorKind::Wcx
                || !Creator.options_.approval_.granted_.contains(Permission::UserInterface))))
            return Failure("archive-create-invalid-protection");
        Context.interactionStart_ = {}; Context.interactionPrompt_ = {}; Context.passwordPrompt_ = {};
    }
    if (Encrypt && (Direct || !(Format == "7z" && (Seven ? Seven->encryptHeaders_ : External->encryptHeaders_)))
        && std::ranges::none_of(Plan.entries_, [](const PlannedEntry& Entry) {
            return !Entry.source_.entry_.directory_ && Entry.source_.entry_.size_ > 0;
        })) return Failure("archive-create-security-verification");
    const auto Target = QDir(Temporary).filePath("archive." + QString::fromStdString(Format));
    if (Secret && Encrypt && (Seven || Direct)) BindPassword(Context, Target, *Secret);
    auto Payload = CreatePayload(Creator, Settings, Format, Plan, Input, Temporary, Context, std::move(Backend), TrySettings);
    if (!Payload.HasValue()) return Payload.Failure();
    if (External && (Encrypt || SelfExtracting)) {
        const auto Root = Plan.inputDirectory_.isEmpty() ? Input : Plan.inputDirectory_;
        auto Verified = VerifyStandard(Target, Format, Plan, Root, Temporary, Context, Direct ? Secret : nullptr);
        if (!Verified.HasValue()) return Verified.Failure();
        if (Direct) return Payload;
        // Encode the exact inputs just compared against the plugin output.
        // This avoids another plaintext extraction tree and never embeds
        // an untrusted plugin's executable prefix or unsupported filters.
        SevenZipCreateSettings Options;
        Options.encrypt_ = Encrypt;
        Options.encryptHeaders_ = External->encryptHeaders_;
        if (Format == "zip") Options.solid_ = ArchiveSolidMode::Off;
        const auto Protected = QDir(Temporary).filePath("final." + QString::fromStdString(Format));
        ArchiveUpdate Update;
        Update.archive_ = Protected.toStdString();
        Update.inputDirectory_ = Root.toStdString();
        Update.creation_ = ArchiveCreationOptions{Options.level_, Format == "7z", Options};
        Update.encrypt_ = Encrypt;
        for (const auto& Entry : Plan.entries_)
            Update.add_.push_back(Entry.member_.toStdString() + (Entry.source_.entry_.directory_ ? "/" : ""));
        if (Encrypt) BindPassword(Context, Protected, *Secret);
        auto Saved = MakeApprovedWcxBackend(BuiltinSevenZipOptions())->Update(std::move(Update), Context);
        if (!Saved.HasValue()) return Saved.Failure();
        Payload.Value().path_ = Protected;
    }
    if (SelfExtracting) return MakeSfx(Payload.Value(), Temporary, Context);
    return Payload;
}
Result<std::shared_ptr<void>> AcquireCreatorSettings(const CreatorRuntime& Creator, OperationContext Context, bool TryOnly)
{
    if (Creator.descriptor_.kind_ != ArchiveCreatorKind::Wcx && Creator.descriptor_.kind_ != ArchiveCreatorKind::DopusVfs) return std::shared_ptr<void>{};
    const auto Key = QString::fromStdString(Creator.options_.approval_.reviewed_.packageRoot_).toCaseFolded() + '\n' + QDir::cleanPath(Creator.options_.defaultIniPath_).toCaseFolded();
    const auto Name = "Local\\HyperCommander.ArchiveSettings." + hc::crypto::Sha256::Hash(Key.toUtf8()).toHex();
    const auto Mutex = CreateMutexW(nullptr, FALSE, reinterpret_cast<LPCWSTR>(QString::fromLatin1(Name).utf16())); if (!Mutex) return Failure("archive-create-settings-lock");
    for (;;) {
        if (const auto Stop = Context.Check({"archive-create"})) { CloseHandle(Mutex); return *Stop; }
        const auto Wait = WaitForSingleObject(Mutex, TryOnly ? 0 : 50);
        if (Wait == WAIT_OBJECT_0 || Wait == WAIT_ABANDONED) return std::shared_ptr<void>(Mutex, [](void* Value) { ReleaseMutex(Value); CloseHandle(Value); });
        if (TryOnly && Wait == WAIT_TIMEOUT) { CloseHandle(Mutex); return Failure("archive-create-settings-busy"); }
        if (Wait != WAIT_TIMEOUT) { CloseHandle(Mutex); return Failure("archive-create-settings-lock-wait"); }
    }
}
Result<QJsonObject> VerifyCreationFormats(CreatorRuntime Creator, const QStringList& Formats, OperationContext Context)
{
    if (!Creator.options_.approval_.approved_ || !Creator.options_.approval_.granted_.contains(Permission::WriteContent)
        || (Creator.descriptor_.kind_ != ArchiveCreatorKind::Wcx && Creator.descriptor_.kind_ != ArchiveCreatorKind::DopusVfs))
        return Error{ErrorCategory::AccessDenied, "archive-create-probe-not-approved"};
    // This explicit probe establishes evidence; the normal catalog requires it already.
    Creator.available_ = true;
    auto SettingsLease = AcquireCreatorSettings(Creator, Context); if (!SettingsLease.HasValue()) return SettingsLease.Failure();
    auto Checked = RevalidateCreator(Creator, Context); if (!Checked.HasValue()) return Checked.Failure();
    auto Started = PluginProcess::Start(Creator.options_.executable_, Creator.options_.manifestPath_, Creator.options_.approval_, Creator.options_.limits_, Context, Creator.options_.defaultIniPath_); if (!Started.HasValue()) return Started.Failure();
    auto Probe = Started.Value()->Probe(Context); if (!Probe.HasValue()) return Probe.Failure(); Started.Value().reset();
    QTemporaryDir Temporary; if (!Temporary.isValid() || !QDir().mkdir(Temporary.filePath("input"))) return Failure("archive-create-probe-directory");
    const QByteArray Bytes("HyperCommander archive creation verification\r\n");
    if (!QDir().mkpath(Temporary.filePath("input/폴더/empty"))) return Failure("archive-create-probe-input");
    for (const auto& Name : {QString("first.txt"), QString("폴더/한글.txt")}) { QFile File(Temporary.filePath("input/" + Name)); if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly) || File.write(Bytes) != Bytes.size()) return Failure("archive-create-probe-input"); }
    OutputPlan Plan;
    for (const auto& Name : {QString("first.txt"), QString("폴더"), QString("폴더/empty"), QString("폴더/한글.txt")}) { EntrySnapshot Entry; Entry.name_ = Name.toStdString(); Entry.directory_ = !Name.endsWith(".txt"); Entry.size_ = Entry.directory_ ? 0 : Bytes.size(); Plan.entries_.push_back({{Entry, {}, {}}, Name}); }
    QJsonArray Verified, Repack, WcxPassword;
    std::optional<Error> FirstFailure;
    for (const auto& Format : Formats) {
        if (!IsSafeArchiveName(Format) || Format.contains('.') || Format != Format.toLower()) return Error{ErrorCategory::InvalidRequest, "archive-create-probe-format"};
        QTemporaryDir Output(Temporary.filePath("format-XXXXXX")); if (!Output.isValid()) return Failure("archive-create-probe-output");
        auto Prepared = CreatePreparedArchive(Creator, ExternalArchiveCreateSettings{}, Format.toStdString(), Plan, Temporary.filePath("input"), Output.path(), Context);
        if (!Prepared.HasValue()) {
            if (Prepared.Failure().category_ == ErrorCategory::Cancelled) return Prepared.Failure();
            if (!FirstFailure) FirstFailure = Prepared.Failure();
            continue;
        }
        Verified.append(Format);
        if (Format != "7z" && Format != "zip") continue;
        const auto Input = Temporary.filePath("input");
        const auto Name = Format.toStdString();
        if (!VerifyStandard(Prepared.Value().path_, Name, Plan, Input, Output.path(), Context).HasValue()) continue;

        // Probe the same verified re-encoding path used at run time, including
        // the embedded module for 7z. Passwords are per-probe and never saved.
        const Password Test(QUuid::createUuid().toString(QUuid::Id128).toStdString());
        auto Candidate = Creator;
        Candidate.descriptor_.formats_ = {{Name, Name, ArchiveSettingsKind::External, ArchiveCreationEvidence::VerifiedPackage, 0, true}};
        QTemporaryDir Wrapped(Temporary.filePath("protected-XXXXXX"));
        if (!Wrapped.isValid()) return Failure("archive-create-probe-output");
        auto Secured = CreatePreparedArchive(Candidate, ExternalArchiveCreateSettings{true, Format == "7z"},
            Name, Plan, Input, Wrapped.path(), Context, {}, false, Format == "7z", &Test);
        if (!Secured.HasValue()) continue;
        Repack.append(Format);
        if (Creator.descriptor_.kind_ != ArchiveCreatorKind::Wcx || !(Probe.Value()["caps"].toInt() & PK_CAPS_ENCRYPT)
            || !Creator.options_.approval_.granted_.contains(Permission::UserInterface)) continue;
        QTemporaryDir Native(Temporary.filePath("wcx-XXXXXX"));
        if (!Native.isValid()) return Failure("archive-create-probe-output");
        Candidate.descriptor_.formats_.front().verifiedWcxPassword_ = true;
        auto Encrypted = CreatePreparedArchive(Candidate, ExternalArchiveCreateSettings{true, false, true},
            Name, Plan, Input, Native.path(), Context, {}, false, false, &Test);
        if (Encrypted.HasValue()) WcxPassword.append(Format);
    }
    if (const auto Stop = Context.Check({"archive-create"})) return *Stop;
    if (Verified.isEmpty()) return FirstFailure ? *FirstFailure : Error{ErrorCategory::Unsupported, "archive-create-no-verified-formats"};
    return QJsonObject{{"version", 2}, {"repack", Repack}, {"wcxPassword", WcxPassword},
        {"identity", QString::fromLatin1(CreatorManifestIdentity(Creator.options_.approval_.reviewed_))},
        {"configure", Probe.Value()["configure"].toBool()}, {"formats", Verified}};
}
}
