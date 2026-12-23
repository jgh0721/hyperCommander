#include "stdafx.h"
#include "UniqueLibs/archive/creationJob.hpp"

#include "UniqueLibs/archive/creatorRegistry.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/builtinIso.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "UniqueLibs/archive/creationDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/zipxVolumes.hpp"
#include "commonLibs/system/protectedData.hpp"
#include "commonLibs/storage/nativeTemporaryDirectory.hpp"
#include <QtTest>
#include <QKeyEvent>
#include <io.h>
#include <QtWidgets>
#include <QtWidgets>
#include <atomic>
#include <thread>
#include <QDirIterator>

using namespace hc::storage;
using namespace hc::operations;
using namespace hc::plugins;
using namespace hc::archive;
namespace {
bool Put(const QString& Path, const QByteArray& Data) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size(); }
class ProbeProvider final : public IStorageProvider {
public:
    std::shared_ptr<IStorageProvider> inner_ = MakeNativeReadProvider(LocatorKind::Local);
    std::atomic<unsigned> opens_{0};
    std::atomic<unsigned> calls_{0}; bool failOnce_ = false; QString marker_, failKey_;
    std::function<void(const Locator&)> onEnumerate_;
    ProviderId Id() const override { return inner_->Id(); }
    ProviderCapabilities Capabilities() const override { return inner_->Capabilities(); }
    Task<SupportDecision> Supports(Operation Op, OperationContext C) override { ++calls_; return inner_->Supports(Op, C); }
    Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext C) override { ++calls_; if (onEnumerate_) onEnumerate_(At); return inner_->Enumerate(At, C); }
    Task<EntrySnapshot> Stat(ResourceId Id, OperationContext C) override {
        ++calls_;
        if (failOnce_ && QString::fromStdString(Id.key_) == failKey_ && QFileInfo::exists(marker_)) { failOnce_ = false; return Ready<EntrySnapshot>(Error{ErrorCategory::Unavailable, "injected-second-output-failure"}); }
        return inner_->Stat(Id, C);
    }
    Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext C) override { ++opens_; ++calls_; return inner_->OpenRead(Id, C); }
    Task<EntrySnapshot> Resolve(Locator At, OperationContext C) override { ++calls_; return inner_->Resolve(At, C); }
};
OperationSource Source(const std::shared_ptr<IStorageProvider>& Reader, const QString& Path)
{
    auto Entry = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get();
    return Entry.HasValue() ? OperationSource{Entry.Value(), Reader, {}} : OperationSource{};
}
std::vector<OutputPlan> Plan(PlanRequest Request, JobStep& Last, bool Rename = false)
{
    CreationPlanner Builder(std::move(Request)); JobStepContext C;
    for (unsigned Count = 0; Count < 10000; ++Count) {
        Last = Builder.Advance(C); C.answer_.reset();
        if (Last.next_ == JobState::Completed) return Builder.Take();
        if (Last.next_ == JobState::Failed) return {};
        if (Last.next_ == JobState::WaitingForUser) { if (!Rename) return {}; C.answer_ = InteractionAnswer{"", InteractionChoice::Rename, "renamed.txt"}; }
    }
    return {};
}
JobResult Run(PreparedJob Prepared, std::string Rename = {})
{
    JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); auto Handle = Scheduler.Submit(std::move(Prepared.request_), std::move(Prepared.task_));
    if (!Handle.HasValue()) return {};
    for (unsigned I = 0; I < 3000 && Handle.Value().completion_.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready; ++I) {
        auto Snapshot = Scheduler.Snapshot(Handle.Value().id_);
        if (Snapshot.HasValue() && Snapshot.Value().interaction_) {
            const auto& Query = *Snapshot.Value().interaction_;
            if (!Rename.empty() && Query.kind_ == InteractionKind::Rename) {
                Scheduler.Reply(Handle.Value().id_, {Query.id_, InteractionChoice::Rename, Rename});
                continue;
            }
            Scheduler.Reply(Handle.Value().id_, {Query.id_, Query.kind_ == InteractionKind::Password ? InteractionChoice::Confirm : InteractionChoice::Replace,
                Query.kind_ == InteractionKind::Password ? "archive-test-password" : ""});
        }
    }
    return Handle.Value().completion_.get();
}
CreateJobRequest Request(hc::settings::Repository& Settings, const std::vector<OperationSource>& Sources, const QString& Output, const std::string& Format)
{
    CreateJobRequest R; R.sources_ = Sources;
    for (const auto& Creator : CreatorCatalog(Settings)) for (const auto& Capability : Creator.descriptor_.formats_) if (Capability.format_ == Format) R.creator_ = Creator;
    R.value_.creator_ = R.creator_.descriptor_; R.value_.format_ = Format; R.value_.output_ = {LocatorKind::Local, Output.toStdString()};
    if (Format == "iso") R.value_.settings_ = IsoCreateSettings{};
    else { SevenZipCreateSettings Value; if (Format != "7z") Value.solid_ = ArchiveSolidMode::Off; R.value_.settings_ = Value; }
    return R;
}
}
class ArchiveCreationTests final : public QObject {
    Q_OBJECT
private slots:
    void pagedPlanningReusesVerifiedChildren()
    {
        QTemporaryDir Dir;
        const auto Input = Dir.filePath("src");
        QVERIFY(QDir().mkdir(Input));
        for (int Index = 0; Index < 300; ++Index)
            QVERIFY(Put(QDir(Input).filePath(QString::number(Index)), QByteArray()));
        auto Reader = std::make_shared<ProbeProvider>();
        PlanRequest Request;
        Request.sources_ = {Source(Reader, Input)};
        Request.destination_ = {LocatorKind::Local, Dir.filePath("out.zip").toStdString()};
        Request.format_ = "zip";
        Reader->calls_ = 0;
        JobStep Last;
        const auto Outputs = Plan(std::move(Request), Last);
        QCOMPARE(Last.next_, JobState::Completed);
        QCOMPARE(Outputs.size(), size_t(1));
        QCOMPARE(Outputs.front().entries_.size(), size_t(301));
        // Only the selected root needs Stat and Enumerate across all three pages.
        QCOMPARE(Reader->calls_.load(), 2u);
    }
    void unifiedDialogAndSettings()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        CreationDialog Dialog(Settings, {LocatorKind::Local, Dir.path().toStdString()}, Dir.path(), 3);
        Dialog.show(); auto* Create = Dialog.findChild<QPushButton*>("hc.archive.create.submit");
        auto* Queue = Dialog.findChild<QPushButton*>("hc.archive.create.queue");
        QTRY_VERIFY_WITH_TIMEOUT(Create->isEnabled(), 15000); QVERIFY(Queue->isEnabled());
        QVERIFY(Dialog.findChild<QWidget*>("hc.archive.create.preview")); QVERIFY(!Dialog.findChild<QWidget*>("hc.archive.create.level"));
        QVERIFY(!Dialog.findChild<QCheckBox*>("hc.archive.create.queued"));
        auto* DeleteSources = Dialog.findChild<QCheckBox*>("hc.archive.create.deleteSources");
        QVERIFY(DeleteSources && DeleteSources->isEnabled());
        QVERIFY(!Dialog.Request().deleteSources_);
        DeleteSources->setChecked(true);
        QVERIFY(Dialog.Request().deleteSources_);
        const auto* Format = Dialog.findChild<QComboBox*>("hc.archive.create.format");
        const auto* Creator = Dialog.findChild<QComboBox*>("hc.archive.create.creator");
        QVERIFY(Format->mapTo(&Dialog, QPoint{}).y() < Creator->mapTo(&Dialog, QPoint{}).y());
        QVERIFY(Queue->x() < Create->mapTo(&Dialog, QPoint{}).x());
        const auto StableSize = Dialog.size(); const auto ButtonPosition = Create->mapTo(&Dialog, QPoint());
        auto* Path = Dialog.findChild<QLineEdit*>("hc.archive.create.path"); Path->setText(" "); QVERIFY(!Create->isEnabled()); QVERIFY(!Queue->isEnabled());
        QCoreApplication::processEvents(); QCOMPARE(Dialog.size(), StableSize); QCOMPARE(Create->mapTo(&Dialog, QPoint()), ButtonPosition);
        auto* Error = Dialog.findChild<QLabel*>("hc.archive.create.error"); QVERIFY(Error);
        QVERIFY(!Error->text().isEmpty()); QCOMPARE(Error->toolTip(), Error->text());
        QVERIFY(qAbs(Error->mapTo(&Dialog, Error->rect().center()).y() - Create->mapTo(&Dialog, Create->rect().center()).y()) <= 1);
        QVERIFY(Error->mapTo(&Dialog, Error->rect().topRight()).x() < ButtonPosition.x());
        Path->setText("result.7z"); QVERIFY(Create->isEnabled()); QCoreApplication::processEvents();
        QCOMPARE(Dialog.size(), StableSize); QCOMPARE(Create->mapTo(&Dialog, QPoint()), ButtonPosition);
        auto* Omit = Dialog.findChild<QCheckBox*>("hc.archive.create.omitRoot"); QVERIFY(!Omit->isEnabled());
        Dialog.findChild<QCheckBox*>("hc.archive.create.individual")->setChecked(true); QVERIFY(Omit->isEnabled());
        Dialog.findChild<QCheckBox*>("hc.archive.create.paths")->setChecked(false); QVERIFY(!Omit->isEnabled());
        Dialog.findChild<QCheckBox*>("hc.archive.create.individual")->setChecked(false);
        const auto Before = Dialog.Request().settings_;
        QTimer::singleShot(0, &Dialog, [&] { auto* S = Dialog.findChild<QDialog*>("hc.archive.settings.7z"); QVERIFY(S); S->findChild<QComboBox*>("hc.archive.settings.level")->setCurrentIndex(0); S->reject(); });
        Dialog.findChild<QPushButton*>("hc.archive.create.settings")->click(); QCOMPARE(Dialog.Request().settings_, Before);
        const auto Capture = qEnvironmentVariable("HC_ARCHIVE_CAPTURE_ROOT");
        for (int Width : {720, 390}) { Dialog.resize(Width, 540); QTest::qWait(50); QVERIFY(Dialog.width() <= Width); QVERIFY(Dialog.rect().contains(Queue->geometry())); if (!Capture.isEmpty()) QVERIFY(Dialog.grab().save(Capture + QString("/create-%1.png").arg(Width))); }
        Queue->click(); QCOMPARE(Dialog.result(), int(QDialog::Accepted)); QCOMPARE(Dialog.Request().schedule_, ArchiveCreateSchedule::Immediate); QVERIFY(Dialog.Background());
    }
    void nativeSettingsCapabilities()
    {
        for (const auto Format : {"7z", "zip", "zipx", "iso"}) {
            ArchiveCreateSettings Settings; if (Format == std::string("iso")) Settings = IsoCreateSettings{};
            else { SevenZipCreateSettings S; if (Format != std::string("7z")) S.solid_ = ArchiveSolidMode::Off; Settings = S; }
            QTimer::singleShot(0, [&] {
                auto* D = qobject_cast<QDialog*>(QApplication::activeModalWidget()); QVERIFY(D);
                if (Format == std::string("iso")) {
                    auto* Share = D->findChild<QCheckBox*>("hc.archive.settings.share"); QVERIFY(Share); Share->setChecked(true); QVERIFY(D->findChild<QDateTimeEdit*>("hc.archive.settings.timestamp"));
                    const auto Size = D->size(); auto* Ok = D->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok); const auto Position = Ok->mapTo(D, QPoint());
                    auto* Label = D->findChild<QLineEdit*>("hc.archive.settings.label"); QVERIFY(Label); Label->setText("invalid 한글");
                    QCoreApplication::processEvents(); QVERIFY(!Ok->isEnabled()); QCOMPARE(D->size(), Size); QCOMPARE(Ok->mapTo(D, QPoint()), Position);
                    auto* Error = D->findChild<QLabel*>("hc.archive.settings.error"); QVERIFY(Error); QCOMPARE(Error->toolTip(), Error->text()); QVERIFY(!Error->text().isEmpty());
                    QVERIFY(qAbs(Error->mapTo(D, Error->rect().center()).y() - Ok->mapTo(D, Ok->rect().center()).y()) <= 1);
                    Label->setText("VALID"); QCoreApplication::processEvents(); QVERIFY(Ok->isEnabled()); QCOMPARE(D->size(), Size); QCOMPARE(Ok->mapTo(D, QPoint()), Position);
                }
                else { auto* Method = D->findChild<QComboBox*>("hc.archive.settings.method"); Method->setCurrentIndex(Method->findData(int(SevenZipMethod::Lzma))); QCOMPARE(D->findChild<QSpinBox*>("hc.archive.settings.threads")->maximum(), Format == std::string("7z") ? 2 : Format == std::string("zipx") ? 16 : 128); QVERIFY(D->findChild<QComboBox*>("hc.archive.settings.dictionary")->count() > 10); }
                const auto Capture = qEnvironmentVariable("HC_ARCHIVE_CAPTURE_ROOT"); if (!Capture.isEmpty()) QVERIFY(D->grab().save(Capture + "/settings-" + Format + ".png"));
                D->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            });
            QVERIFY(EditBuiltinCreationSettings(nullptr, Format, Settings));
            if (Format == std::string("iso")) QVERIFY(std::get<IsoCreateSettings>(Settings).shareDuplicateContents_);
            else QCOMPARE(std::get<SevenZipCreateSettings>(Settings).method_, SevenZipMethod::Lzma);
        }
    }
    void settingsPersistenceAndValidation()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        auto C = CreatorCatalog(Settings).front(); QJsonObject P{{"schemaVersion", 1}, {"unknownRoot", "preserved"}};
        const auto Key = QString::fromStdString(C.descriptor_.id_ + "/7z");
        P["creators"] = QJsonObject{{Key, QJsonObject{{"unknownRecord", 17}, {"value", QJsonObject{{"unknownOption", "preserved"}}}}}};
        SevenZipCreateSettings Value; Value.dictionaryBytes_ = 1ull << 30; Value.threads_ = 32;
        WriteCreatorSettings(P, C, "7z", Value); QVERIFY(SaveCreationPreferences(Settings, P).HasValue());
        auto Restored = CreationPreferences(Settings); QCOMPARE(Restored["unknownRoot"].toString(), QString("preserved"));
        const auto Record = Restored["creators"].toObject()[Key].toObject(); QCOMPARE(Record["unknownRecord"].toInt(), 17); QCOMPARE(Record["value"].toObject()["unknownOption"].toString(), QString("preserved"));
        auto Read = ReadCreatorSettings(Restored, C, "7z"); QVERIFY(Read.HasValue()); QCOMPARE(std::get<SevenZipCreateSettings>(Read.Value()), Value);
        P["schemaVersion"] = 2; QVERIFY(!SaveCreationPreferences(Settings, P).HasValue()); QCOMPARE(CreationPreferences(Settings)["schemaVersion"].toInt(), 1);
        auto R = Request(Settings, {}, Dir.filePath("out.iso"), "iso"); R.sources_.push_back({}); std::get<IsoCreateSettings>(R.value_.settings_).volumeLabel_ = "invalid 한글";
        auto Prepared = PrepareCreation(R); QVERIFY(!Prepared.HasValue()); QCOMPARE(Prepared.Failure().code_, std::string("iso-invalid-settings"));
    }
    void dopusCreationAndMultipleFormats()
    {
        QTemporaryDir Dir; const auto Binary = Dir.filePath("archive-multi.dll");
        QVERIFY(QFile::copy(QCoreApplication::applicationDirPath() + "/hc_dopus_fixture.dll", Binary));
        auto Inspected = InspectPluginBinary(Binary, PluginFormat::DopusVfs); QVERIFY(Inspected.HasValue());
        auto Saved = SavePluginManifest(Inspected.Value(), Dir.path()); QVERIFY(Saved.HasValue());
        QJsonObject Record{{"path", Binary}, {"hostManifest", Saved.Value()}, {"hostReviewed", hc::settings::JsonObject(EncodeManifest(Inspected.Value().manifest_))}, {"hostEnabled", true}};
        auto Creator = ExternalCreator(Record, PluginFormat::DopusVfs, Dir.path());
        auto Verified = VerifyCreationFormats(Creator, {"hcvfs", "unsupported"}, {}); QVERIFY2(Verified.HasValue(), Verified.HasValue() ? "" : Verified.Failure().code_.c_str());
        QCOMPARE(Verified.Value()["formats"].toArray(), QJsonArray({"hcvfs"})); QVERIFY(Verified.Value()["configure"].toBool());
        Record["archiveCreation"] = Verified.Value(); Creator = ExternalCreator(Record, PluginFormat::DopusVfs, Dir.path());
        auto Lease = AcquireCreatorSettings(Creator, {}); QVERIFY(Lease.HasValue() && Lease.Value());
        const auto Text = Dir.filePath("source.txt");
        QVERIFY(Put(Text, "input"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        CreateJobRequest R; R.sources_ = {Source(Reader, Text)}; R.creator_ = Creator;
        R.value_.creator_ = Creator.descriptor_; R.value_.format_ = "hcvfs"; R.value_.settings_ = ExternalArchiveCreateSettings{};
        R.value_.output_ = {LocatorKind::Local, Dir.filePath("output.hcvfs").toStdString()};
        auto Prepared = PrepareCreation(std::move(R)); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2); QVERIFY(Scheduler.SetConcurrencyLimit(1).HasValue());
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QTRY_VERIFY(Scheduler.Snapshot(Job.Value().id_).Value().progress_.phase_ == JobPhase::BuildingArchive && Scheduler.BackgroundJobsInUse() == 0);
        FileOperationRequest Make; Make.operation_ = hc::operations::FileOperation::MakeDirectory;
        Make.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        Make.destination_ = {LocatorKind::Local, Dir.filePath("unrelated").toStdString()};
        auto Other = SubmitFileOperation(Scheduler, Make); QVERIFY(Other.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Other.Value().id_).Value().state_, JobState::Completed);
        Lease.Value().reset();
        QTRY_COMPARE_WITH_TIMEOUT(Scheduler.Snapshot(Job.Value().id_).Value().state_, JobState::Completed, 15000);
    }
    void dopusVerifiedSfx()
    {
        QTemporaryDir Dir;
        const auto Binary = Dir.filePath("archive-standard.dll");
        QVERIFY(QFile::copy(QCoreApplication::applicationDirPath() + "/hc_dopus_fixture.dll", Binary));
        const auto Input = Dir.filePath("input");
        QVERIFY(QDir().mkpath(Input + "/폴더/empty"));
        const QByteArray Bytes("HyperCommander archive creation verification\r\n");
        QVERIFY(Put(Input + "/first.txt", Bytes));
        QVERIFY(Put(Input + "/폴더/한글.txt", Bytes));
        QProcess Tool;
        Tool.setWorkingDirectory(Input);
        const auto Cli = QDir(QCoreApplication::applicationDirPath()).filePath("../sevenzip-tools/official/7z.exe");
        Tool.start(Cli, {"a", Binary + ".7z", "first.txt", "폴더"});
        QVERIFY(Tool.waitForFinished()); QCOMPARE(Tool.exitCode(), 0);
        auto Inspected = InspectPluginBinary(Binary, PluginFormat::DopusVfs); QVERIFY(Inspected.HasValue());
        auto Saved = SavePluginManifest(Inspected.Value(), Dir.path()); QVERIFY(Saved.HasValue());
        QJsonObject Record{{"path", Binary}, {"hostManifest", Saved.Value()}, {"hostReviewed", hc::settings::JsonObject(EncodeManifest(Inspected.Value().manifest_))}, {"hostEnabled", true}};
        auto Creator = ExternalCreator(Record, PluginFormat::DopusVfs, Dir.path());
        auto Verified = VerifyCreationFormats(Creator, {"7z"}, {});
        QVERIFY2(Verified.HasValue(), Verified.HasValue() ? "" : Verified.Failure().code_.c_str());
        QCOMPARE(Verified.Value()["repack"].toArray(), QJsonArray({"7z"}));
        QVERIFY(Verified.Value()["wcxPassword"].toArray().isEmpty());
        Record["archiveCreation"] = Verified.Value();
        Creator = ExternalCreator(Record, PluginFormat::DopusVfs, Dir.path());
        const auto Target = Dir.filePath("dopus.exe");
        const auto Make = [&] {
            auto Reader = MakeNativeReadProvider(LocatorKind::Local);
            CreateJobRequest R;
            R.sources_ = {Source(Reader, Input + "/first.txt"), Source(Reader, Input + "/폴더")};
            R.creator_ = Creator; R.value_.creator_ = Creator.descriptor_;
            R.value_.format_ = "7z"; R.value_.selfExtracting_ = true;
            R.value_.settings_ = ExternalArchiveCreateSettings{true, true};
            R.value_.output_ = {LocatorKind::Local, Target.toStdString()};
            return R;
        };
        auto Prepared = PrepareCreation(Make(), {}, Password("fixture-only"));
        QVERIFY(Prepared.HasValue());
        const auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "dopus");
        Tool.start(Cli, {"t", "-pfixture-only", Target});
        QVERIFY(Tool.waitForFinished()); QCOMPARE(Tool.exitCode(), 0);
        Tool.start(Cli, {"l", "-pwrong", Target});
        QVERIFY(Tool.waitForFinished()); QVERIFY(Tool.exitCode() != 0);
        QVERIFY(QFile::remove(Target));
        QVERIFY(Put(Input + "/first.txt", QByteArray(Bytes.size(), 'x')));
        auto Stale = PrepareCreation(Make(), {}, Password("fixture-only"));
        QVERIFY(Stale.HasValue());
        QCOMPARE(Run(std::move(Stale.Value())).snapshot_.state_, JobState::Failed);
        QVERIFY(!QFileInfo::exists(Target));
        auto Legacy = Verified.Value(); Legacy["version"] = 1;
        Record["archiveCreation"] = Legacy;
        Creator = ExternalCreator(Record, PluginFormat::DopusVfs, Dir.path());
        QVERIFY(!PrepareCreation(Make(), {}, Password("fixture-only")).HasValue());
    }
    void actualTotal7zip()
    {
        const auto Binary = qEnvironmentVariable("HC_ARCHIVE_CREATOR_WCX"); if (Binary.isEmpty()) QSKIP("Set HC_ARCHIVE_CREATOR_WCX for the original Total7zip package");
        QTemporaryDir Dir; auto Inspected = InspectPluginBinary(Binary, PluginFormat::Wcx); QVERIFY2(Inspected.HasValue(), Inspected.HasValue() ? "" : Inspected.Failure().code_.c_str());
        auto Saved = SavePluginManifest(Inspected.Value(), Dir.path()); QVERIFY(Saved.HasValue());
        QJsonObject Record{{"path", Binary}, {"hostManifest", Saved.Value()}, {"hostReviewed", hc::settings::JsonObject(EncodeManifest(Inspected.Value().manifest_))}, {"hostEnabled", true}};
        auto Creator = ExternalCreator(Record, PluginFormat::Wcx, Dir.path()); Creator.options_.defaultIniPath_.clear();
        auto Verified = VerifyCreationFormats(Creator, {"7z", "zip"}, {}); QVERIFY2(Verified.HasValue(), Verified.HasValue() ? "" : Verified.Failure().code_.c_str());
        QCOMPARE(Verified.Value()["formats"].toArray(), QJsonArray({"7z", "zip"})); QVERIFY(Verified.Value()["configure"].toBool());
        Record["archiveCreation"] = Verified.Value(); Creator = ExternalCreator(Record, PluginFormat::Wcx, Dir.path()); QVERIFY(Creator.available_); QCOMPARE(Creator.descriptor_.formats_.size(), 2u);
        QVERIFY(Verified.Value()["repack"].toArray().contains("7z"));
        QVERIFY(Verified.Value()["repack"].toArray().contains("zip"));
        const auto File = Dir.filePath("payload.txt");
        QVERIFY(Put(File, "verified total7zip payload"));
        for (const auto& Format : {QString("7z"), QString("zip")}) {
            const auto Target = Dir.filePath(Format == "7z" ? "verified.exe" : "verified.zip");
            CreateJobRequest R;
            R.sources_ = {Source(MakeNativeReadProvider(LocatorKind::Local), File)};
            R.creator_ = Creator; R.value_.creator_ = Creator.descriptor_;
            R.value_.format_ = Format.toStdString(); R.value_.selfExtracting_ = Format == "7z";
            R.value_.settings_ = ExternalArchiveCreateSettings{true, Format == "7z"};
            R.value_.output_ = {LocatorKind::Local, Target.toStdString()};
            auto Prepared = PrepareCreation(R, {}, Password("fixture-only"));
            QVERIFY(Prepared.HasValue());
            auto Result = Run(std::move(Prepared.Value()));
            QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "wcx");
            QProcess Test;
            auto Cli = QDir(QCoreApplication::applicationDirPath()).filePath("../sevenzip-tools/official/7z.exe");
            Test.start(Cli, {"t", "-pfixture-only", Target}); QVERIFY(Test.waitForFinished()); QCOMPARE(Test.exitCode(), 0);
            Test.start(Cli, {"t", "-pwrong", Target}); QVERIFY(Test.waitForFinished()); QVERIFY(Test.exitCode() != 0);
        }
        auto Altered = Verified.Value(); Altered["identity"] = "wrong"; Record["archiveCreation"] = Altered; QVERIFY(ExternalCreator(Record, PluginFormat::Wcx, Dir.path()).descriptor_.formats_.empty());
    }
    void composition_data()
    {
        QTest::addColumn<bool>("Paths"); QTest::addColumn<bool>("Recursive"); QTest::addColumn<bool>("Separate"); QTest::addColumn<bool>("Omit");
        for (int I = 0; I < 16; ++I) QTest::newRow(qPrintable(QString::number(I))) << bool(I & 1) << bool(I & 2) << bool(I & 4) << bool(I & 8);
    }
    void composition()
    {
        QFETCH(bool, Paths); QFETCH(bool, Recursive); QFETCH(bool, Separate); QFETCH(bool, Omit);
        QTemporaryDir Dir; QVERIFY(QDir().mkpath(Dir.filePath("report/sub"))); QVERIFY(QDir().mkdir(Dir.filePath("report/empty")));
        QVERIFY(Put(Dir.filePath("report/summary.txt"), "summary")); QVERIFY(Put(Dir.filePath("report/sub/reference.txt"), "reference")); QVERIFY(Put(Dir.filePath("memo.txt"), "memo"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        PlanRequest R; R.sources_ = {Source(Reader, Dir.filePath("report")), Source(Reader, Dir.filePath("memo.txt"))};
        R.destination_ = {LocatorKind::Local, Dir.filePath(Separate ? "out" : "result.7z").toStdString()}; R.format_ = "7z"; R.composition_ = {Paths, Recursive, Separate, Omit};
        JobStep Last; const auto Outputs = Plan(R, Last); QCOMPARE(Last.next_, JobState::Completed); QCOMPARE(Outputs.size(), Separate ? 2u : 1u);
        QStringList Members; for (const auto& Output : Outputs) for (const auto& Entry : Output.entries_) Members << Entry.member_;
        const QString Prefix = Paths && !(Separate && Omit) ? "report/" : "";
        QVERIFY(Members.contains(Prefix + "summary.txt")); QVERIFY(Members.contains("memo.txt"));
        QCOMPARE(Members.contains(Prefix + (Paths ? "sub/" : "") + "reference.txt"), Recursive);
        QCOMPARE(Members.contains(Prefix + "empty"), Paths && Recursive);
        if (Separate) { QCOMPARE(QFileInfo(QString::fromStdString(Outputs[0].destination_.root_)).fileName(), "report.7z"); QCOMPARE(QFileInfo(QString::fromStdString(Outputs[1].destination_.root_)).fileName(), "memo.7z"); }
    }
    void collisionsAndOutputGuards()
    {
        QTemporaryDir Dir; QVERIFY(QDir().mkpath(Dir.filePath("a/sub"))); QVERIFY(Put(Dir.filePath("a/one.txt"), "one")); QVERIFY(Put(Dir.filePath("a/sub/one.txt"), "two"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); PlanRequest R; R.sources_ = {Source(Reader, Dir.filePath("a"))}; R.destination_ = {LocatorKind::Local, Dir.filePath("out.7z").toStdString()}; R.format_ = "7z"; R.composition_.preservePaths_ = false;
        JobStep Last; QVERIFY(Plan(R, Last).empty()); QCOMPARE(Last.next_, JobState::WaitingForUser);
        const auto Renamed = Plan(R, Last, true); QCOMPARE(Last.next_, JobState::Completed); QCOMPARE(Renamed.front().entries_.size(), 2u);
        QVERIFY(!ValidateOutputLocation({LocatorKind::Local, Dir.filePath("a/out.7z").toStdString()}, R.sources_).HasValue());
        auto At = R.sources_[0]; At.entry_.locator_.root_ = "\\\\?\\UNC\\server\\share\\input"; At.entry_.locator_.kind_ = LocatorKind::Smb;
        QVERIFY(!ValidateOutputLocation({LocatorKind::Smb, "//server/share/input/out.7z"}, {At}).HasValue());
        QVERIFY(ValidateOutputLocation({LocatorKind::Smb, "//server/share/input-other/out.7z"}, {At}).HasValue());
        QVERIFY(!IsSafeArchiveName("CON.txt")); QVERIFY(!IsSafeArchiveName("../bad"));
        QCOMPARE(ArchivePathKey(QString::fromUtf8("가")), ArchivePathKey(QString::fromUtf8("가")));
    }
    void recommendedNamesAndImmediateBackground()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        QVERIFY(Put(Dir.filePath("report.pdf"),"pdf"));QVERIFY(Put(Dir.filePath("report.docx"),"docx"));
        auto Reader=MakeNativeReadProvider(LocatorKind::Local);
        std::vector<EntrySnapshot> Entries{Source(Reader,Dir.filePath("report.pdf")).entry_,Source(Reader,Dir.filePath("report.docx")).entry_};
        CreationDialog Dialog(Settings,{LocatorKind::Local,Dir.path().toStdString()},Dir.path(),2,nullptr,{},Entries);
        Dialog.show();auto* Create=Dialog.findChild<QPushButton*>("hc.archive.create.submit");QTRY_VERIFY_WITH_TIMEOUT(Create->isEnabled(),15000);
        auto* Name=Dialog.findChild<QLineEdit*>("hc.archive.create.filename");QCOMPARE(Name->text(),QString("report.7z"));
        auto* Individual=Dialog.findChild<QCheckBox*>("hc.archive.create.individual");Individual->setChecked(true);
        auto* Files=Dialog.findChild<QTableWidget*>("hc.archive.create.files");QCOMPARE(Files->rowCount(),2);
        QCOMPARE(Files->item(0,1)->text(),QString("report.7z"));QCOMPARE(Files->item(1,1)->text(),QString("report (2).7z"));
        Files->item(1,1)->setText("custom.7z");QCOMPARE(Dialog.Request().outputNames_.at(Serialize(Entries[1].id_)),std::string("custom.7z"));
        Individual->setChecked(false);Name->setText("backup.7z");auto* Format=Dialog.findChild<QComboBox*>("hc.archive.create.format");Format->setCurrentIndex(Format->findData("zip"));
        QCOMPARE(Name->text(),QString("backup.zip"));QTRY_VERIFY(Create->isEnabled());
        Dialog.activateWindow();Name->setFocus();QCoreApplication::processEvents();QTest::keyClick(Name,Qt::Key_F2);QCOMPARE(Dialog.result(),int(QDialog::Accepted));QVERIFY(Dialog.Background());QCOMPARE(Dialog.Request().schedule_,ArchiveCreateSchedule::Immediate);
    }
    void backgroundFromOutputList()
    {
        QTemporaryDir Dir;hc::settings::Repository Settings(Dir.filePath("settings"));QVERIFY(Put(Dir.filePath("one.txt"),"one"));QVERIFY(Put(Dir.filePath("two.txt"),"two"));
        auto Reader=MakeNativeReadProvider(LocatorKind::Local);std::vector<EntrySnapshot> Entries{Source(Reader,Dir.filePath("one.txt")).entry_,Source(Reader,Dir.filePath("two.txt")).entry_};
        CreationDialog Dialog(Settings,{LocatorKind::Local,Dir.path().toStdString()},Dir.path(),2,nullptr,{},Entries);Dialog.show();
        auto* Create=Dialog.findChild<QPushButton*>("hc.archive.create.submit");QTRY_VERIFY_WITH_TIMEOUT(Create->isEnabled(),15000);
        Dialog.findChild<QCheckBox*>("hc.archive.create.individual")->setChecked(true);auto* Files=Dialog.findChild<QTableWidget*>("hc.archive.create.files");Dialog.findChild<QPushButton*>("hc.archive.create.filesToggle")->click();Files->setCurrentCell(0,1);Files->setFocus();Dialog.activateWindow();QCoreApplication::processEvents();
        Files->editItem(Files->item(0,1));auto* Editor=Files->findChild<QLineEdit*>();QVERIFY(Editor);Editor->setText("edited.7z");
        QKeyEvent Press(QEvent::KeyPress,Qt::Key_F2,Qt::NoModifier);QApplication::sendEvent(Editor,&Press);
        QCOMPARE(Dialog.result(),int(QDialog::Accepted));QVERIFY(Dialog.Background());QCOMPARE(Dialog.Request().schedule_,ArchiveCreateSchedule::Immediate);
        QCOMPARE(Dialog.Request().outputNames_.at(Serialize(Entries[0].id_)),std::string("edited.7z"));
    }
    void directInputsAndOutputAdoption_data(){nativeCreation_data();}
    void directInputsAndOutputAdoption()
    {
        QFETCH(QString,Format);QTemporaryDir Dir;hc::settings::Repository Settings(Dir.filePath("settings"));
        QVERIFY(QDir().mkdir(Dir.filePath("one")));QVERIFY(QDir().mkdir(Dir.filePath("two")));
        QVERIFY(Put(Dir.filePath("one/a.txt"),QByteArray(8192,'a')));QVERIFY(Put(Dir.filePath("two/b.txt"),QByteArray(8192,'b')));
        auto Reader=std::make_shared<ProbeProvider>();const auto Target=Dir.filePath("result."+Format);
        auto R=Request(Settings,{Source(Reader,Dir.filePath("one/a.txt")),Source(Reader,Dir.filePath("two/b.txt"))},Target,Format.toStdString());
        R.value_.composition_.preservePaths_=false;Reader->opens_=0;bool Staged=false;
        OperationContext C;C.reportProgress_=[&](const auto&){
            for(const auto& Folder:QDir(Dir.path()).entryList({".hc-archive-*"},QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot))
                Staged|=!QDir(Dir.filePath(Folder+"/input")).entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty();
        };
        auto Prepared=PrepareCreation(R,C);QVERIFY(Prepared.HasValue());const auto Result=Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"direct creation failed");
        QCOMPARE(Reader->opens_.load(),0u);QVERIFY(!Staged);QVERIFY(QFileInfo(Target).size()>0);
        QVERIFY(QDir(Dir.path()).entryList({".hc-archive-*"},QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty());
    }
    void adoptionRejectsOutsideAndChangedPayload()
    {
        QTemporaryDir Dir,Other;const auto Target=Dir.filePath("existing.7z");
        QVERIFY(Put(Target,"old"));QVERIFY(Put(Other.filePath("outside"),"new"));QVERIFY(Put(Dir.filePath("changed"),"longer"));
        auto Writer=MakeNativeWritableStorage(LocatorKind::Local,MakeNativeReadProvider(LocatorKind::Local));
        const Locator At{LocatorKind::Local,Target.toStdString()};auto Existing=Writer->Inspect(At,{});QVERIFY(Existing.HasValue()&&Existing.Value());
        OperationContext C;C.expectedWriteBytes_=3;C.producingContent_=true;auto Session=Writer->BeginWrite(At,{true,Existing.Value()->id_.revision_},C);QVERIFY(Session.HasValue());
        const auto Lease=std::make_shared<int>(1);
        QVERIFY(!Session.Value()->AdoptContent({Other.filePath("outside").toStdString(),Lease},C).HasValue());
        QVERIFY(!Session.Value()->AdoptContent({Dir.filePath("changed").toStdString(),Lease},C).HasValue());
        QVERIFY(Session.Value()->Abort().HasValue());QFile File(Target);QVERIFY(File.open(QIODevice::ReadOnly));QCOMPARE(File.readAll(),QByteArray("old"));
        QVERIFY(QFileInfo::exists(Other.filePath("outside")));QVERIFY(QFileInfo::exists(Dir.filePath("changed")));
    }
    void nativeCreationLiveProgress()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        QVERIFY(QDir().mkpath(Dir.filePath("Qt/selected-kit"))); QVERIFY(QDir().mkdir(Dir.filePath("out")));
        QByteArray Data(16 * 1024 * 1024, Qt::Uninitialized); uint32_t Random = 123456789;
        for (auto& Byte : Data) { Random ^= Random << 13; Random ^= Random >> 17; Random ^= Random << 5; Byte = char(Random); }
        QVERIFY(Put(Dir.filePath("Qt/selected-kit/large.bin"), Data));
        QVERIFY(Put(Dir.filePath("Qt/selected-kit/empty.txt"), {}));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        const auto Selected = Source(Reader, Dir.filePath("Qt/selected-kit"));
        auto R = Request(Settings, {Selected}, Dir.filePath("out"), "7z");
        R.value_.sourceRoot_ = {LocatorKind::Local, Dir.filePath("Qt").toStdString()};
        R.value_.composition_.separateArchives_ = true;
        OperationContext C; C.providerInteractions_ = true;
        auto Prepared = PrepareCreation(R, C); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        bool Partial = false, CorrectSource = false, InputCounts = false;
        const auto Until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready && std::chrono::steady_clock::now() < Until) {
            const auto S = Scheduler.Snapshot(Job.Value().id_).Value(); const auto& P = S.progress_;
            if (P.phase_ != JobPhase::BuildingArchive) continue;
            if (P.bytesTotal_ && P.bytesDone_ > 0 && P.bytesDone_ < *P.bytesTotal_) Partial = true;
            CorrectSource |= P.source_ == Serialize(Selected.entry_.locator_);
            InputCounts |= P.phaseItemsTotal_.value_or(0) >= 2 && P.outputCount_ == std::optional<uint64_t>(1);
        }
        if (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) Scheduler.Cancel(Job.Value().id_);
        const auto Result = Job.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "creation did not finish");
        QVERIFY2(Partial, "No partial SDK byte progress reached the scheduler while compression was running");
        QVERIFY(CorrectSource); QVERIFY(InputCounts);
        QVERIFY(QFileInfo::exists(Dir.filePath("out/selected-kit.7z")));
    }
    void redirectedCreationAndOverwrite()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE to opt in to owned RDP archive creation.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-create-XXXXXX").arg(Share)), Local;
        QVERIFY(Remote.isValid() && Local.isValid());
        hc::settings::Repository Settings(Local.filePath("settings"));
        const auto Input = QDir::toNativeSeparators(Remote.filePath("input.txt")); QVERIFY(Put(Input, "RDP archive input"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        auto Entry = Reader->Resolve({LocatorKind::Smb, Input.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        for (const auto Format : {"7z", "zip", "iso"}) for (int Attempt = 0; Attempt < 2; ++Attempt) {
            const auto Target = QDir::toNativeSeparators(Remote.filePath(QString("result.") + Format));
            auto R = Request(Settings, {{Entry.Value(), Reader, {}}}, Target, Format);
            R.value_.output_.kind_ = LocatorKind::Smb;
            auto Prepared = PrepareCreation(std::move(R)); QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str());
            const auto Result = Run(std::move(Prepared.Value()));
            const auto Diagnostic=QString("format=%1 attempt=%2 error=%3 path=%4 action=%5").arg(Format).arg(Attempt)
                .arg(Result.snapshot_.error_?QString::fromStdString(Result.snapshot_.error_->code_):QString{},
                    Result.snapshot_.error_?QString::fromStdString(Result.snapshot_.error_->nativePath_):QString{},
                    Result.snapshot_.error_?QString::fromStdString(Result.snapshot_.error_->userAction_):QString{}).toUtf8();
            QVERIFY2(Result.snapshot_.state_ == JobState::Completed,Diagnostic.constData());
            QVERIFY(Result.cleanupErrors_.empty()); QVERIFY(QFileInfo(Target).size() > 0);
        }
        Reader.reset(); QVERIFY(Remote.remove());
    }
    void nativeSeparateDiscoveryOverlapsBuild_data() { nativeCreation_data(); }
    void nativeSeparateDiscoveryOverlapsBuild()
    {
        QFETCH(QString, Format);
        QTemporaryDir Dir;
        const auto First = Dir.filePath("first"), Next = Dir.filePath("next"), Out = Dir.filePath("out");
        QVERIFY(QDir().mkdir(First) && QDir().mkdir(Next) && QDir().mkdir(Out));
        QVERIFY(Put(First + "/payload", QByteArray(1024 * 1024, 'a')));
        QVERIFY(Put(Next + "/payload", "second"));
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = std::make_shared<ProbeProvider>();
        const auto Driver = std::this_thread::get_id();
        std::atomic<bool> Ahead{false};
        Reader->onEnumerate_ = [&](const Locator& At) {
            if (QDir::fromNativeSeparators(QString::fromStdString(At.root_)) == Next)
                Ahead = std::this_thread::get_id() != Driver;
        };
        auto R = Request(Settings, {Source(Reader, First), Source(Reader, Next)}, Out, Format.toStdString());
        R.value_.composition_.separateArchives_ = true;
        auto Prepared = PrepareCreation(std::move(R));
        QVERIFY(Prepared.HasValue());
        JobStepContext Context;
        auto& Task = Prepared.Value().task_;
        for (;;) {
            auto Step = Task->Advance(Context);
            QVERIFY2(!Step.error_, Step.error_ ? Step.error_->code_.c_str() : "");
            QVERIFY(Step.next_ != JobState::WaitingForUser);
            if (Step.next_ == JobState::Completed) break;
            Context.committing_ = Step.next_ == JobState::Committing;
        }
        QVERIFY(Task->Finalize(JobState::Completed).empty());
        QVERIFY(Ahead);
        QVERIFY(QFileInfo::exists(Out + "/first." + Format));
        QVERIFY(QFileInfo::exists(Out + "/next." + Format));
    }
    void deferredInputRejectsReplacement()
    {
        QTemporaryDir Dir;
        const auto Root = Dir.filePath("input");
        const auto Leaf = Dir.filePath("input/file.bin");
        QVERIFY(QDir().mkdir(Root));
        QVERIFY(Put(Leaf, "first"));
        wchar_t FileSystem[32]{};
        const auto Volume = QDir::toNativeSeparators(QFileInfo(Root).absolutePath().left(3)).toStdWString();
        if (!GetVolumeInformationW(Volume.c_str(), nullptr, 0, nullptr, nullptr, nullptr, FileSystem, DWORD(std::size(FileSystem)))
            || (_wcsicmp(FileSystem, L"NTFS") && _wcsicmp(FileSystem, L"ReFS"))) QSKIP("Requires native directory file identities");
        const auto Modified = QDateTime::currentDateTimeUtc().addSecs(-60);
        QFile Original(Leaf);
        QVERIFY(Original.open(QIODevice::ReadWrite));
        QVERIFY(Original.setFileTime(Modified, QFileDevice::FileModificationTime));
        Original.close();
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, Root)}, Dir.filePath("output.zip"), "zip");
        auto Prepared = PrepareCreation(std::move(R));
        QVERIFY(Prepared.HasValue());
        JobStepContext Context;
        auto& Task = Prepared.Value().task_;
        JobStep Step;
        do {
            Step = Task->Advance(Context);
            QVERIFY(!Step.error_);
        } while (!Step.progress_ || Step.progress_->phase_ != JobPhase::BuildingArchive);
        QVERIFY(QFile::rename(Leaf, Dir.filePath("original.bin")));
        QVERIFY(Put(Leaf, "other"));
        QFile Replacement(Leaf);
        QVERIFY(Replacement.open(QIODevice::ReadWrite));
        QVERIFY(Replacement.setFileTime(Modified, QFileDevice::FileModificationTime));
        Replacement.close();
        Step = Task->Advance(Context);
        QVERIFY(Step.error_);
        QCOMPARE(Step.error_->code_, std::string("7zip-planned-input-changed"));
        QVERIFY(Task->Finalize(JobState::Failed).empty());
        QVERIFY(!QFileInfo::exists(Dir.filePath("output.zip")));
    }
    void nativeTreeStartupBenchmark()
    {
        const auto Input = qEnvironmentVariable("HC_ARCHIVE_STARTUP_TREE");
        if (Input.isEmpty()) QSKIP("Set HC_ARCHIVE_STARTUP_TREE to benchmark a read-only source tree");
        const auto Format = qEnvironmentVariable("HC_ARCHIVE_STARTUP_FORMAT", "zip").toStdString();
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, Input)}, Dir.path(), Format);
        R.value_.composition_.separateArchives_ = true;
        R.value_.sourceRoot_ = {LocatorKind::Local, QFileInfo(Input).absolutePath().toStdString()};
        JobStepContext Context;
        std::stop_source Stop;
        Context.operation_.stopToken_ = Stop.get_token();
        Context.operation_.deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(10);
        QElapsedTimer Timer;
        Timer.start();
        std::atomic<qint64> FirstBytes{-1}, Output64KiB{-1};
        std::jthread Watch([&](std::stop_token Finish) {
            while (!Finish.stop_requested()) {
                QDirIterator Files(Dir.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
                while (Files.hasNext()) {
                    Files.next();
                    if (!Files.filePath().contains("/.hc-archive-")) continue;
                    // Windows may leave directory-entry size unchanged until the
                    // writer closes. Query the live file just as the CLI probe does.
                    const auto Path = QDir::toNativeSeparators(Files.filePath()).toStdWString();
                    const auto Handle = CreateFileW(Path.c_str(), FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                    if (Handle == INVALID_HANDLE_VALUE) continue;
                    LARGE_INTEGER Size{};
                    const bool Written = GetFileSizeEx(Handle, &Size) && Size.QuadPart >= 65536;
                    CloseHandle(Handle);
                    if (Written) {
                        Output64KiB = Timer.elapsed();
                        Stop.request_stop();
                        return;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        Context.operation_.reportProgress_ = [&](const OperationContext::Progress& Info) {
            if (Info.bytesDone_ && !Info.verifying_) {
                qint64 Missing = -1;
                FirstBytes.compare_exchange_strong(Missing, Timer.elapsed());
            }
        };
        auto Prepared = PrepareCreation(std::move(R), Context.operation_);
        QVERIFY(Prepared.HasValue());
        auto& Task = Prepared.Value().task_;
        qint64 PlanMs = -1;
        uint64_t Discovered = 0;
        for (;;) {
            auto Step = Task->Advance(Context);
            if (Step.progress_) {
                Discovered = (std::max)(Discovered, Step.progress_->discoveredItems_.value_or(0));
                if (PlanMs < 0 && Step.progress_->phase_ == JobPhase::BuildingArchive) PlanMs = Timer.elapsed();
            }
            if (Step.error_ || Step.next_ == JobState::Completed) {
                if (Step.error_) qInfo() << "terminal" << Step.error_->code_;
                break;
            }
            QVERIFY(Step.next_ != JobState::WaitingForUser);
            Context.committing_ = Step.next_ == JobState::Committing;
        }
        Watch.request_stop(); Watch.join();
        QVERIFY(Task->Finalize(JobState::Cancelled).empty());
        qInfo() << "native tree" << Input << QString::fromStdString(Format) << "discovered" << Discovered
            << "build entry ms" << PlanMs << "first encoder progress with bytes ms" << FirstBytes.load() << "64KiB visible output ms" << Output64KiB.load();
        QVERIFY(Output64KiB >= 0);
    }
    void smallFileZipBenchmark()
    {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_BENCH")) QSKIP("Opt-in small-file comparison");
        const auto Tool = qEnvironmentVariable("HC_BENCH_7Z");
        QVERIFY(QFileInfo(Tool).isFile());
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Input = Dir.filePath("input");
        QVERIFY(QDir().mkdir(Input));
        constexpr int FileCount = 2000;
        for (int Index = 0; Index < FileCount; ++Index)
            QVERIFY(Put(QDir(Input).filePath(QString::number(Index)), QByteArray::number(Index)));
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        const auto HcPath = Dir.filePath("hc.zip");
        const auto RefPath = Dir.filePath("reference.zip");
        auto R = Request(Settings, {Source(Reader, Input)}, HcPath, "zip");
        auto& Seven = std::get<SevenZipCreateSettings>(R.value_.settings_);
        Seven.level_ = 0;
        Seven.verifyContents_ = false;
        QProcess Cli;
        Cli.setWorkingDirectory(Dir.path());
        for (int Round = 0; Round < 3; ++Round) {
            for (const bool External : {bool(Round % 2), !bool(Round % 2)}) {
                const auto Output = External ? RefPath : HcPath;
                QElapsedTimer Clock;
                Clock.start();
                if (External) {
                    Cli.start(Tool, {"a", "-tzip", "-mx=0", RefPath, "input"});
                    QVERIFY(Cli.waitForFinished(120000));
                    QCOMPARE(Cli.exitCode(), 0);
                } else {
                    OperationContext Context;
                    Context.flushFileContents_ = false;
                    auto Job = PrepareCreation(R, Context);
                    QVERIFY(Job.HasValue());
                    QCOMPARE(Run(std::move(Job.Value())).snapshot_.state_, JobState::Completed);
                }
                qInfo() << "ZIP store" << FileCount << (External ? "7zip" : "HC") << Clock.elapsed() << "ms";
                const auto Extracted = Dir.filePath("restored");
                Cli.start(Tool, {"x", "-y", "-o" + Extracted, Output});
                QVERIFY(Cli.waitForFinished(120000));
                QCOMPARE(Cli.exitCode(), 0);
                const QDir Files(QDir(Extracted).filePath("input"));
                QCOMPARE(Files.entryList(QDir::Files).size(), FileCount);
                for (int Index = 0; Index < FileCount; ++Index) {
                    QFile File(Files.filePath(QString::number(Index)));
                    QVERIFY(File.open(QIODevice::ReadOnly));
                    QCOMPARE(File.readAll(), QByteArray::number(Index));
                }
                QVERIFY(QDir(Extracted).removeRecursively());
                QVERIFY(QFile::remove(Output));
            }
        }
    }
    void publicationBenchmark_data() { nativeCreation_data(); }
    void publicationBenchmark()
    {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_BENCH")) QSKIP("Opt-in archive publication benchmark");
        QFETCH(QString, Format);
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto InputRoot = qEnvironmentVariable("HC_BENCH_SOURCE_ROOT", Dir.path());
        const auto OutputRoot = qEnvironmentVariable("HC_BENCH_DESTINATION_ROOT", Dir.path());
        native::TemporaryDirectory Inputs(InputRoot, "hc-input-");
        native::TemporaryDirectory Outputs(OutputRoot, "hc-output-");
        QVERIFY(Inputs.IsValid() && Outputs.IsValid());
        const auto Kind = [](QString Path) { return QDir::fromNativeSeparators(Path).startsWith("//") ? LocatorKind::Smb : LocatorKind::Local; };
        const auto Input = Inputs.FilePath("src");
        QVERIFY(QDir().mkdir(Input));
        const auto SourcePath = QDir(Input).filePath("INPUT.BIN");
        const auto MiB = qEnvironmentVariableIntValue("HC_BENCH_MIB");
        QVERIFY(MiB >= 0 && MiB <= 128);
        qsizetype PayloadSize = (MiB ? MiB : 8) * 1024 * 1024;
        if (qEnvironmentVariableIsSet("HC_BENCH_BYTES")) {
            bool Valid = false;
            PayloadSize = qEnvironmentVariable("HC_BENCH_BYTES").toLongLong(&Valid);
            QVERIFY(Valid && PayloadSize >= 0 && PayloadSize <= 128 * 1024 * 1024);
        }
        const QByteArray Data(PayloadSize, 'z');
        QVERIFY(Put(SourcePath, Data));
        auto CliInput = Input;
        if (qEnvironmentVariableIsSet("HC_BENCH_SEPARATE_INPUTS")) {
            // Independent, freshly written files prevent either tool from warming the other's input.
            CliInput = Inputs.FilePath("cli-src");
            QVERIFY(QDir().mkdir(CliInput));
            QVERIFY(Put(QDir(CliInput).filePath("INPUT.BIN"), Data));
        }
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(Kind(SourcePath));
        auto Entry = Reader->Resolve({Kind(SourcePath), SourcePath.toStdString()}, {}).get();
        QVERIFY(Entry.HasValue());
        const auto HcPath = Outputs.FilePath("hc." + Format);
        auto R = Request(Settings, {{Entry.Value(), Reader, {}}}, HcPath, Format.toStdString());
        R.value_.output_.kind_ = Kind(HcPath);
        if (Format == "iso") {
            auto& Iso = std::get<IsoCreateSettings>(R.value_.settings_);
            Iso.profile_ = IsoCreateProfile::Iso9660;
            Iso.volumeLabel_ = "HC_ISO";
            Iso.verifyContents_ = !qEnvironmentVariableIsSet("HC_BENCH_QUICK");
        } else {
            auto& Seven = std::get<SevenZipCreateSettings>(R.value_.settings_);
            Seven.verifyContents_ = !qEnvironmentVariableIsSet("HC_BENCH_QUICK");
            Seven.level_ = 1;
            Seven.solid_ = ArchiveSolidMode::Off;
        }
        const auto Tool = qEnvironmentVariable("HC_BENCH_7Z");
        QVERIFY(QFileInfo(Tool).isFile());
        const auto Ref = Outputs.FilePath("ref." + Format);
        QProcess Cli;
        Cli.setWorkingDirectory(CliInput);
        QElapsedTimer Clock;
        const bool CliFirst = qEnvironmentVariableIsSet("HC_BENCH_CLI_FIRST");
        qint64 CliMs = 0;
        qint64 HcMs = 0;
        for (const bool External : {CliFirst, !CliFirst}) {
            Clock.start();
            if (External) {
                if (Format == "iso") {
                    Cli.start(qEnvironmentVariable("HC_OSCDIMG"), {"-lHC_ISO", "-g", "-t01/01/2000,00:00:00", QDir::toNativeSeparators(CliInput), QDir::toNativeSeparators(Ref)});
                } else {
                    QStringList Args{"a", "-mx=1"};
                    if (Format == "7z") Args << "-ms=off" << "-mf=off" << "-m0=LZMA2";
                    Cli.start(Tool, Args << Ref << "INPUT.BIN");
                }
                QVERIFY(Cli.waitForFinished(60000));
                QCOMPARE(Cli.exitCode(), 0);
                CliMs = Clock.elapsed();
            } else {
                OperationContext Context;
                // FileJobUi::Submit defaults to delayed writes. Measure durable flush separately on request.
                Context.flushFileContents_ = qEnvironmentVariableIsSet("HC_BENCH_FLUSH");
                auto Prepared = PrepareCreation(R, Context);
                QVERIFY(Prepared.HasValue());
                const auto Job = Run(std::move(Prepared.Value()));
                QCOMPARE(Job.snapshot_.state_, JobState::Completed);
                HcMs = Clock.elapsed();
            }
        }
        for (const auto& Path : {HcPath, Ref}) {
            Cli.start(Tool, {"x", "-so", Path, "INPUT.BIN"});
            QVERIFY(Cli.waitForFinished(60000));
            QCOMPARE(Cli.exitCode(), 0);
            QCOMPARE(Cli.readAllStandardOutput(), Data);
        }
        qInfo() << Format << "publication-ms" << HcMs << "external-ms" << CliMs;
        if (qEnvironmentVariableIsSet("HC_BENCH_EXTRACT")) {
            auto ExtractPath = HcPath;
            const auto Reference = qEnvironmentVariable("HC_BENCH_EXTRACT_REF_DIR");
            if (!Reference.isEmpty()) {
                ExtractPath = Outputs.FilePath("shared-ref." + Format);
                QVERIFY(QFile::copy(QDir(Reference).filePath("ref." + Format), ExtractPath));
            }
            for (const bool External : {false, true}) {
                const auto Folder = Inputs.FilePath(External ? "external" : "host");
                QVERIFY(QDir().mkdir(Folder));
                const auto Target = QDir(Folder).filePath("INPUT.BIN");
                Clock.restart();
                if (External) {
                    Cli.start(Tool, {"x", "-y", "-o" + Folder, ExtractPath, "INPUT.BIN"});
                    QVERIFY(Cli.waitForFinished(60000));
                    QCOMPARE(Cli.exitCode(), 0);
                } else {
                    const auto Backend = MakeApprovedWcxBackend(Format == "iso" ? BuiltinIsoOptions() : BuiltinSevenZipOptions());
                    auto Listing = Backend->Enumerate(ExtractPath.toStdString(), false, {});
                    QVERIFY(Listing.HasValue());
                    auto Page = Listing.Value()->Next(2, {});
                    QVERIFY(Page.HasValue());
                    QCOMPARE(Page.Value().entries_.size(), size_t(1));
                    Listing.Value().reset();
                    auto Done = Backend->Extract(ExtractPath.toStdString(), Page.Value().entries_.front(), Target.toStdString(), {});
                    QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
                }
                const auto Ms = Clock.elapsed();
                QFile Restored(Target);
                QVERIFY(Restored.open(QIODevice::ReadOnly));
                QCOMPARE(Restored.readAll(), Data);
                qInfo() << Format << (External ? "external" : "host") << "restore-ms" << Ms;
            }
        }
    }
    void zipxDialogOptions()
    {
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        CreationDialog Dialog(Settings, {LocatorKind::Local, Dir.path().toStdString()}, Dir.path(), 1);
        Dialog.show();
        auto* Create = Dialog.findChild<QPushButton*>("hc.archive.create.submit");
        auto* Format = Dialog.findChild<QComboBox*>("hc.archive.create.format");
        auto* Split = Dialog.findChild<QSpinBox*>("hc.archive.create.volumeMiB");
        auto* Encrypt = Dialog.findChild<QCheckBox*>("hc.archive.create.encrypt");
        auto* Panel = Dialog.findChild<QWidget*>("hc.archive.create.passwordPanel");
        auto* Secret = Dialog.findChild<QLineEdit*>("hc.archive.create.password");
        auto* Names = Dialog.findChild<QCheckBox*>("hc.archive.create.encryptHeaders");
        auto* Switch = Dialog.findChild<QPushButton*>("hc.archive.create.protectNames");
        QVERIFY(Format && Split && Encrypt && Panel && Secret && Names && Switch);
        QTRY_VERIFY_WITH_TIMEOUT(Create->isEnabled(), 15000);
        Format->setCurrentIndex(Format->findData("zipx"));
        QTRY_VERIFY(Split->isVisible());
        Split->setValue(100);
        QCOMPARE(Dialog.Request().volumeBytes_, uint64_t(100) << 20);
        QCOMPARE(std::get<SevenZipCreateSettings>(Dialog.Request().settings_).method_, SevenZipMethod::PerFile);
        QVERIFY(!Panel->isVisible());
        Encrypt->setChecked(true);
        QVERIFY(Switch->isVisible() && !Names->isVisible());
        Secret->setText("discard");
        Encrypt->setChecked(false);
        QVERIFY(!Panel->isVisible() && Secret->text().isEmpty());
        Encrypt->setChecked(true);
        Switch->click();
        QCOMPARE(Format->currentData().toString(), QString("7z"));
        QVERIFY(Names->isVisible() && Names->isChecked() && Secret->text().isEmpty());
        QVERIFY(!Create->isEnabled());
        Split->setValue(0);
        QVERIFY(!Split->isVisible());
    }
private:
    static void addLocations()
    {
        QTest::addColumn<QString>("Parent"); QTest::newRow("local") << QDir::tempPath();
        if (const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT"); !Share.isEmpty()) QTest::newRow("share") << Share;
    }
private slots:
    void zipxInterruptedPublication_data() { addLocations(); }
    void zipxInterruptedPublication()
    {
        QFETCH(QString, Parent);
        QTemporaryDir Folder(QDir(Parent).filePath("hc-zipx-XXXXXX")); QVERIFY(Folder.isValid());
        const auto Final = Folder.filePath("result.zipx");
        const auto Key = Folder.filePath(".hc-zipx-" + QString::fromLatin1(QCryptographicHash::hash("result.zipx", QCryptographicHash::Sha256).toHex().left(24)));
        const auto Saved = Key + ".old0", Journal = Key + ".journal";
        const auto Id = [](const QString& Name) {
            QFile Input(Name);
            if (!Input.open(QIODevice::ReadOnly)) return QString{};
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!GetFileInformationByHandle(reinterpret_cast<HANDLE>(_get_osfhandle(Input.handle())), &Info)) return QString{};
            return QString::fromStdString(native::HandleRevision(Info).token_) + "/" +
                QString::fromLatin1(QCryptographicHash::hash(Input.readAll(), QCryptographicHash::Sha256).toHex());
        };
        QVERIFY(Put(Final, QByteArray("PK\x05\x06", 4) + QByteArray(18, 0)));
        const auto Previous = Id(Final);
        QVERIFY(!Previous.isEmpty() && QFile::rename(Final, Saved));
        QVERIFY(Put(Final, "partial"));
        const auto Current = Id(Final);
        QVERIFY(!Current.isEmpty());
        const QJsonObject Record{{"target", "result.zipx"}, {"new", QJsonArray{Current}}, {"old", QJsonArray{Previous}}, {"committed", false}};
        QVERIFY(Put(Journal, hc::system::ProtectUserData(QJsonDocument(Record).toJson())));
        auto Snapshot = StageZipxSet(Final, Folder.filePath("candidate"), 1024, {});
        QVERIFY2(Snapshot.HasValue(), Snapshot.HasValue() ? "" : Snapshot.Failure().code_.c_str());
        QCOMPARE(Id(Final), Previous);
        QVERIFY(!QFileInfo::exists(Journal) && !QFileInfo::exists(Saved));
        QVERIFY(Put(Journal, QJsonDocument(Record).toJson()));
        QVERIFY(!StageZipxSet(Final, Folder.filePath("candidate"), 1024, {}).HasValue());
        QCOMPARE(Id(Final), Previous);
    }
    void zipxSingleProviderAndSplitJob_data() { addLocations(); }
    void zipxSingleProviderAndSplitJob()
    {
        QFETCH(QString, Parent);
        QTemporaryDir Dir(QDir(Parent).filePath("hc-zipx-XXXXXX")), Local; QVERIFY(Dir.isValid() && Local.isValid());
        const auto Target = [&](const char* Name) { return QDir::toNativeSeparators(Dir.filePath(Name)); };
        hc::settings::Repository Settings(Local.filePath("settings"));
        const auto Catalog = CreatorCatalog(Settings);
        QCOMPARE(std::ranges::count_if(Catalog, [](const auto& Item) { return Item.descriptor_.id_ == "builtin.7zip"; }), 1);
        const auto Path = Local.filePath("report.bin");
        QVERIFY(Put(Path, QByteArray(262144, 'q')));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, Path)}, Target("sample.zipx"), "zipx");
        if (Target("").startsWith("\\\\")) R.value_.output_.kind_ = LocatorKind::Smb;
        QCOMPARE(R.creator_.descriptor_.id_, std::string("builtin.7zip"));
        auto& Options = std::get<SevenZipCreateSettings>(R.value_.settings_);
        Options.method_ = SevenZipMethod::Copy;
        R.value_.volumeBytes_ = 65536;
        auto Prepared = PrepareCreation(R);
        QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str());
        auto Finished = Run(std::move(Prepared.Value()));
        QVERIFY2(Finished.snapshot_.state_ == JobState::Completed, Finished.snapshot_.error_ ? Finished.snapshot_.error_->code_.c_str() : "failed");
        QVERIFY(QFileInfo::exists(Dir.filePath("sample.zipx")));
        QCOMPARE(QFileInfo(Dir.filePath("sample.zx01")).size(), 65536);
        QVERIFY(QFileInfo::exists(Path));
        QVERIFY(Put(Dir.filePath("collision.zx01"), "unrelated"));
        R.value_.output_.root_ = Target("collision.zipx").toStdString();
        auto Retry = PrepareCreation(R);
        QVERIFY(Retry.HasValue());
        auto Renamed = Run(std::move(Retry.Value()), "another.zipx");
        QVERIFY2(Renamed.snapshot_.state_ == JobState::Completed, Renamed.snapshot_.error_ ? Renamed.snapshot_.error_->code_.c_str() : "failed");
        QVERIFY(QFileInfo::exists(Dir.filePath("another.zipx")));
        QVERIFY(!QFileInfo::exists(Dir.filePath("collision.zipx")));
        QCOMPARE(QFileInfo(Dir.filePath("collision.zx01")).size(), 9);
        Options.encrypt_ = Options.encryptHeaders_ = true;
        QVERIFY(!ValidateSevenZipSettings("zipx", Options).HasValue());
        Options.method_ = SevenZipMethod::Zstandard;
        Options.encryptHeaders_ = false;
        QVERIFY(!ValidateSevenZipSettings("zip", Options).HasValue());
        QVERIFY(ValidateSevenZipSettings("zipx", Options).HasValue());
    }
    void separateEmptyFolder_data()
    {
        QTest::addColumn<bool>("Paths");
        QTest::addColumn<bool>("Omit");
        QTest::newRow("keep-root") << true << false;
        QTest::newRow("omit-root") << true << true;
        QTest::newRow("files-only") << false << false;
    }
    void separateEmptyFolder()
    {
        QFETCH(bool, Paths);
        QFETCH(bool, Omit);
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        QVERIFY(QDir().mkdir(Dir.filePath("out")));
        std::vector<OperationSource> Sources;
        for (int I = 0; I < 5; ++I) {
            const auto Path = Dir.filePath(QString::number(I));
            QVERIFY(QDir().mkdir(Path));
            if (I != 2) QVERIFY(Put(Path + "/file.txt", "data"));
            Sources.push_back(Source(Reader, Path));
        }
        auto R = Request(Settings, Sources, Dir.filePath("out"), "zip");
        R.value_.composition_ = {Paths, true, true, Omit};
        auto Prepared = PrepareCreation(R);
        QVERIFY(Prepared.HasValue());
        const auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "failed");
        QCOMPARE(Result.items_.size(), 5u);
        for (int I = 0; I < 5; ++I) {
            const QFileInfo Archive(Dir.filePath(QString("out/%1.zip").arg(I)));
            if (I == 2 && !Paths) QVERIFY(!Archive.exists());
            else QVERIFY(Archive.size() > 0);
        }
        QVERIFY(QFileInfo(Dir.filePath("2")).isDir());
    }
    void nativeCreation_data() { QTest::addColumn<QString>("Format"); for (const auto F : {"7z", "zip", "zipx", "iso"}) QTest::newRow(F) << QString(F); }
    void nativeCreation()
    {
        QFETCH(QString, Format); QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        QVERIFY(QDir().mkpath(Dir.filePath("report/sub"))); QVERIFY(QDir().mkdir(Dir.filePath("report/empty")));
        QVERIFY(Put(Dir.filePath("report/sub/one.txt"), "archive job bytes")); QVERIFY(Put(Dir.filePath("memo.txt"), "memo"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); const auto Target = Dir.filePath("result." + Format);
        auto R = Request(Settings, {Source(Reader, Dir.filePath("report")), Source(Reader, Dir.filePath("memo.txt"))}, Target, Format.toStdString());
        if (Format == "iso") std::get<IsoCreateSettings>(R.value_.settings_).shareDuplicateContents_ = true;
        auto Prepared = PrepareCreation(R); QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str());
        const auto Result = Run(std::move(Prepared.Value())); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "failed");
        QVERIFY(QFileInfo::exists(Target)); QCOMPARE(Result.items_.size(), 1u); QVERIFY(Result.items_[0].destinationCommitted_);
        QVERIFY(QFileInfo::exists(Dir.filePath("report/sub/one.txt")));
        QVERIFY(QFileInfo::exists(Dir.filePath("memo.txt")));
    }
    void deleteSourcesAfterPublication_data() { nativeCreation_data(); }
    void deleteSourcesAfterPublication()
    {
        QFETCH(QString, Format);
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        const auto Root = Dir.filePath("original");
        QVERIFY(QDir().mkpath(Root + "/sub"));
        QVERIFY(Put(Root + "/sub/data", "verified archive bytes"));
        QVERIFY(QDir().mkdir(Root + "/empty"));
        const auto Target = Dir.filePath("result." + Format);
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, Root)}, Target, Format.toStdString());
        R.value_.deleteSources_ = true;

        bool PublishedBeforeRemoval = false;
        OperationContext Context;
        Context.writeCheckpoint_ = [&](const auto& Record, const auto&) -> Result<uint64_t> {
            if (Record.phase_ == WritePhase::Finished)
                PublishedBeforeRemoval = QFileInfo(Target).size() > 0 && QFileInfo::exists(Root + "/sub/data");
            return 0;
        };
        auto Prepared = PrepareCreation(std::move(R), Context);
        QVERIFY(Prepared.HasValue());
        const auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "");
        QVERIFY(PublishedBeforeRemoval);
        QVERIFY(QFileInfo::exists(Target));
        QVERIFY(!QFileInfo::exists(Root));
        QVERIFY(Result.items_.front().destinationCommitted_);
        QCOMPARE(std::ranges::count(Result.items_, true, &ItemOutcome::sourceRemoved_), 4);
    }
    void sourceChangedAfterPublication()
    {
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        const auto File = Dir.filePath("original.txt"), Target = Dir.filePath("result.7z");
        QVERIFY(Put(File, "archived contents"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, File)}, Target, "7z");
        R.value_.deleteSources_ = true;
        OperationContext Context;
        Context.writeCheckpoint_ = [&](const auto& Record, const auto&) -> Result<uint64_t> {
            if (Record.phase_ == WritePhase::Finished && !Put(File, "changed contents after publication"))
                return Error{ErrorCategory::Internal, "test-source-replace-failed"};
            return 0;
        };
        auto Prepared = PrepareCreation(std::move(R), Context);
        QVERIFY(Prepared.HasValue());
        const auto Result = Run(std::move(Prepared.Value()));
        QCOMPARE(Result.snapshot_.state_, JobState::Failed);
        QVERIFY(Result.snapshot_.error_);
        QCOMPARE(Result.snapshot_.error_->code_, std::string("revision-changed"));
        QVERIFY(QFileInfo::exists(Target));
        QFile Original(File);
        QVERIFY(Original.open(QIODevice::ReadOnly));
        QCOMPARE(Original.readAll(), QByteArray("changed contents after publication"));
    }
    void mappedOrUncDestination_data() { nativeCreation_data(); }
    void mappedOrUncDestination()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_ARCHIVE_OUTPUT_ROOT");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_ARCHIVE_OUTPUT_ROOT to test on a writable SMB destination.");
        QFETCH(QString, Format);
        const auto Kind = QDir::fromNativeSeparators(Share).startsWith("//") ? LocatorKind::Smb : LocatorKind::Local;
        native::TemporaryDirectory Remote(Share, "hc-archive-validation-");
        QVERIFY(Remote.IsValid());
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        const auto Original = Dir.filePath("file.txt");
        QVERIFY(Put(Original, Format == "zipx" ? QByteArray(131072, 'x') : QByteArray("local payload for SMB archive")));
        const auto Target = Remote.FilePath("output." + Format);
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto R = Request(Settings, {Source(Reader, Original)}, Target, Format.toStdString());
        R.value_.output_.kind_ = Kind;
        if (Format == "zipx") {
            R.value_.volumeBytes_ = 65536;
            std::get<SevenZipCreateSettings>(R.value_.settings_).method_ = SevenZipMethod::Copy;
        }
        R.value_.deleteSources_ = true;
        auto Prepared = PrepareCreation(std::move(R));
        QVERIFY(Prepared.HasValue());
        const auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "");
        QVERIFY(Result.cleanupErrors_.empty());
        QVERIFY(QFileInfo(Target).size() > 0);
        QVERIFY(!QFileInfo::exists(Original));
        QVERIFY(Remote.Remove());
    }
    void separateOutputsReleasePublishedFiles_data()
    {
        QTest::addColumn<QString>("Format");
        QTest::newRow("zip") << QString("zip");
        QTest::newRow("iso") << QString("iso");
    }
    void separateOutputsReleasePublishedFiles()
    {
        QFETCH(QString, Format);
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        QVERIFY(QDir().mkdir(Dir.filePath("out")));
        QVERIFY(Put(Dir.filePath("first"), "one") && Put(Dir.filePath("second"), "two"));
        const auto First = Dir.filePath("out/first." + Format), Second = Dir.filePath("out/second." + Format);
        QVERIFY(Put(Second, "existing"));
        auto R = Request(Settings, {Source(Reader, Dir.filePath("first")), Source(Reader, Dir.filePath("second"))},
            Dir.filePath("out"), Format.toStdString());
        R.value_.composition_.separateArchives_ = true;
        auto Prepared = PrepareCreation(std::move(R)); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        const auto Snapshot = [&] { return Scheduler.Snapshot(Job.Value().id_).Value(); };
        QTRY_COMPARE_WITH_TIMEOUT(Snapshot().state_, JobState::WaitingForUser, 15000);
        FileOperationRequest Rename; Rename.operation_ = hc::operations::FileOperation::Rename;
        Rename.sources_ = {Source(Reader, First)}; Rename.sources_[0].writer_ = Writer;
        Rename.destinationWriter_ = Writer; Rename.destination_ = {LocatorKind::Local, Dir.filePath("published").toStdString()};
        auto Independent = SubmitFileOperation(Scheduler, Rename); QVERIFY(Independent.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Independent.Value().id_).Value().state_, JobState::Completed);
        Rename.sources_ = {Source(Reader, Second)}; Rename.sources_[0].writer_ = Writer;
        auto Blocked = SubmitFileOperation(Scheduler, Rename); QVERIFY(Blocked.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Blocked.Value().id_).Value().wait_.jobId_, Job.Value().id_);
        QVERIFY(Scheduler.Cancel(Blocked.Value().id_).HasValue());
        QVERIFY(Scheduler.Reply(Job.Value().id_, {Snapshot().interaction_->id_, InteractionChoice::Skip}).HasValue());
        QTRY_COMPARE(Snapshot().state_, JobState::Completed);
        QVERIFY(QFileInfo(Dir.filePath("published")).size() > 0);
    }
    void queueAndPartialRetry()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings")); QVERIFY(QDir().mkdir(Dir.filePath("out")));
        QVERIFY(Put(Dir.filePath("first"), "first bytes")); QVERIFY(Put(Dir.filePath("second"), "second bytes"));
        auto Reader = std::make_shared<ProbeProvider>(); auto R = Request(Settings, {Source(Reader, Dir.filePath("first")), Source(Reader, Dir.filePath("second"))}, Dir.filePath("out"), "7z");
        R.value_.composition_.separateArchives_ = true; R.value_.schedule_ = ArchiveCreateSchedule::Queued;
        Reader->calls_ = 0; auto Prepared = PrepareCreation(R); QVERIFY(Prepared.HasValue()); QCOMPARE(Reader->calls_.load(), 0u);
        {
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
            QTest::qWait(50); QCOMPARE(Reader->calls_.load(), 0u); QVERIFY(!QFileInfo::exists(Dir.filePath("out/first.7z")));
            QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue()); Job.Value().completion_.wait();
        }
        R.value_.deleteSources_ = true;
        R.value_.schedule_ = ArchiveCreateSchedule::Immediate; Reader->marker_ = Dir.filePath("out/first.7z"); Reader->failKey_ = QString::fromStdString(R.sources_[1].entry_.id_.key_); Reader->failOnce_ = true;
        Prepared = PrepareCreation(R); QVERIFY(Prepared.HasValue()); auto Failed = Run(std::move(Prepared.Value()));
        QCOMPARE(Failed.snapshot_.state_, JobState::Failed); QVERIFY(QFileInfo::exists(Reader->marker_)); QVERIFY(!QFileInfo::exists(Dir.filePath("out/second.7z")));
        auto Retry = RetryCreation(R, Failed); QCOMPARE(Retry.completedOutputs_.size(), 1u);
        QVERIFY(QFileInfo::exists(Dir.filePath("second")));
        QVERIFY(QFile::remove(Dir.filePath("first")));
        Prepared = PrepareCreation(Retry); QVERIFY(Prepared.HasValue()); auto Done = Run(std::move(Prepared.Value()));
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "failed"); QVERIFY(QFileInfo::exists(Dir.filePath("out/second.7z")));
        QVERIFY(QFileInfo::exists(Dir.filePath("second")));
    }
    void readonlyStagingCleanup()
    {
        QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings")); const auto File = Dir.filePath("readonly.txt"); QVERIFY(Put(File, "readonly archive input"));
        const auto Native = QDir::toNativeSeparators(File).toStdWString(); QVERIFY(SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN));
        const auto Reset = qScopeGuard([&] { SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_NORMAL); });
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto R = Request(Settings, {Source(Reader, File)}, Dir.filePath("result.7z"), "7z");
        auto Prepared = PrepareCreation(R); QVERIFY(Prepared.HasValue()); auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "failed"); QVERIFY(Result.cleanupErrors_.empty());
        QCOMPARE(GetFileAttributesW(Native.c_str()) & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN), DWORD(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN));
    }
    void passwordPanelAndFinalNames()
    {
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        std::vector<EntrySnapshot> Entries;
        for (const auto* Name : {"one.txt", "two.txt"}) {
            QVERIFY(Put(Dir.filePath(Name), "bytes"));
            Entries.push_back(Source(Reader, Dir.filePath(Name)).entry_);
        }
        CreationDialog Dialog(Settings, {LocatorKind::Local, Dir.path().toStdString()}, Dir.path(), 2, nullptr, "7z", Entries);
        Dialog.show();
        auto* Create = Dialog.findChild<QPushButton*>("hc.archive.create.submit");
        auto* Queue = Dialog.findChild<QPushButton*>("hc.archive.create.queue");
        auto* Encrypt = Dialog.findChild<QCheckBox*>("hc.archive.create.encrypt");
        auto* Names = Dialog.findChild<QCheckBox*>("hc.archive.create.encryptHeaders");
        auto* Show = Dialog.findChild<QCheckBox*>("hc.archive.create.showPassword");
        auto* Sfx = Dialog.findChild<QCheckBox*>("hc.archive.create.sfx");
        auto* Pass = Dialog.findChild<QLineEdit*>("hc.archive.create.password");
        auto* Confirm = Dialog.findChild<QLineEdit*>("hc.archive.create.confirm");
        auto* File = Dialog.findChild<QLineEdit*>("hc.archive.create.filename");
        auto* Format = Dialog.findChild<QComboBox*>("hc.archive.create.format");
        auto* Separate = Dialog.findChild<QCheckBox*>("hc.archive.create.individual");
        QVERIFY(Create && Queue && Encrypt && Names && Show && Sfx && Pass && Confirm && File && Format && Separate);
        QTRY_VERIFY_WITH_TIMEOUT(Create->isEnabled(), 15000);
        QVERIFY(!Pass->isVisible() && !Names->isVisible());
        Encrypt->click();
        QVERIFY(Pass->isVisible() && Confirm->isVisible() && Names->isVisible() && Names->isChecked());
        QVERIFY(!Create->isEnabled() && !Queue->isEnabled());
        Pass->setText("한글-Test-2412"); Confirm->setText("other");
        QVERIFY(!Create->isEnabled());
        Confirm->setText(Pass->text());
        QVERIFY(Create->isEnabled() && Queue->isEnabled());
        Show->click(); QCOMPARE(Pass->echoMode(), QLineEdit::Normal);
        File->setText("custom.name.7z"); Sfx->click();
        QCOMPARE(File->text(), QString("custom.name.exe"));
        QVERIFY(Dialog.Request().selfExtracting_); QCOMPARE(Dialog.Request().format_, std::string("7z"));
        Separate->setChecked(true);
        const auto Individual = Dialog.Request();
        QCOMPARE(Individual.outputNames_.size(), size_t(2));
        for (const auto& [Key, Name] : Individual.outputNames_) QVERIFY(Name.ends_with(".exe"));
        Separate->setChecked(false);
        QVERIFY(Dialog.SavePreferences().HasValue());
        QVERIFY(!QJsonDocument(CreationPreferences(Settings)).toJson().contains(QString("한글-Test-2412").toUtf8()));
        Encrypt->click();
        QVERIFY(Pass->text().isEmpty() && Confirm->text().isEmpty() && !Names->isVisible() && !Pass->isVisible());
        QVERIFY(Sfx->isChecked() && Create->isEnabled());
        Encrypt->click(); QCOMPARE(Pass->echoMode(), QLineEdit::Password);
        Format->setCurrentIndex(Format->findData("zip"));
        QVERIFY(!Names->isVisible() && !Create->isEnabled() && Sfx->isChecked());
        Sfx->click(); QCOMPARE(File->text(), QString("custom.name.zip"));
        Dialog.findChild<QCheckBox*>("hc.archive.create.confirmPublic")->setChecked(true);
        for (const auto& Bad : {QString(100, 'x'), QString("한글"), QString("line\nbreak")}) {
            Pass->setText(Bad); Confirm->setText(Bad); QVERIFY(!Create->isEnabled());
        }
        Pass->setText(QString(99, ' ')); Confirm->setText(Pass->text());
        QVERIFY(Create->isEnabled());
        auto Secret = Dialog.TakePassword();
        QVERIFY(Secret && Secret->Value().size() == 99 && Pass->text().isEmpty() && Confirm->text().isEmpty());
        Encrypt->click();
        Format->setCurrentIndex(Format->findData("iso"));
        QVERIFY(!Encrypt->isEnabled() && !Sfx->isEnabled());
    }

    void protectedOutput_data()
    {
        QTest::addColumn<QString>("Format");
        QTest::addColumn<bool>("Sfx");
        QTest::addColumn<bool>("Protect");
        QTest::addColumn<bool>("Headers");
        QTest::newRow("zip") << "zip" << false << true << false;
        QTest::newRow("visible") << "7z" << false << true << false;
        QTest::newRow("hidden") << "7z" << false << true << true;
        QTest::newRow("sfx") << "7z" << true << false << false;
        QTest::newRow("sfx-body") << "7z" << true << true << false;
        QTest::newRow("sfx-hidden") << "7z" << true << true << true;
    }
    void protectedOutput()
    {
        QFETCH(QString, Format); QFETCH(bool, Sfx); QFETCH(bool, Protect); QFETCH(bool, Headers);
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        const auto File = Dir.filePath("문서.txt"), Target = Dir.filePath("output." + (Sfx ? QString("exe") : Format));
        const QByteArray Original(8192, 'z');
        QVERIFY(Put(File, Original));
        const auto Key = Format == "zip" ? QString("test-only-writer") : QString("한글-test-only-writer");
        auto R = Request(Settings, {Source(MakeNativeReadProvider(LocatorKind::Local), File)}, Target, Format.toStdString());
        R.value_.selfExtracting_ = Sfx;
        auto& Options = std::get<SevenZipCreateSettings>(R.value_.settings_);
        Options.encrypt_ = Protect; Options.encryptHeaders_ = Headers;
        std::optional<Password> Secret;
        if (Protect) Secret.emplace(Key.toStdString());
        auto Prepared = PrepareCreation(R, {}, std::move(Secret));
        QVERIFY(Prepared.HasValue());
        Prepared.Value().request_.operation_.providerInteractions_ = true;
        const auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "unexpected state");
        const auto Tool = QDir(QCoreApplication::applicationDirPath()).filePath("../sevenzip-tools/official/7z.exe");
        auto Check = [&](const QString& Action, const QString& Password) {
            QProcess Process;
            Process.start(Tool, {Action, "-p" + Password, Target});
            return Process.waitForFinished(15000) && Process.exitCode() == 0;
        };
        QVERIFY(Check("t", Key));
        QCOMPARE(Check("t", "wrong"), !Protect);
        QCOMPARE(Check("l", "wrong"), !Headers);
        if (Sfx) {
            const auto Extract = Dir.filePath("extract");
            QProcess Process;
            Process.start(Target, {"-y", "-p" + Key, "-o" + Extract});
            QVERIFY(Process.waitForFinished(20000)); QCOMPARE(Process.exitCode(), 0);
            QFile Output(QDir(Extract).filePath("문서.txt"));
            QVERIFY(Output.open(QIODevice::ReadOnly)); QCOMPARE(Output.readAll(), Original);
        }
    }
    void separateProtectedSfx()
    {
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        const auto Output = Dir.filePath("out");
        QVERIFY(QDir().mkpath(Output));
        QVERIFY(Put(Dir.filePath("one.txt"), "one"));
        QVERIFY(Put(Dir.filePath("two.txt"), "two"));
        auto R = Request(Settings, {Source(Reader, Dir.filePath("one.txt")), Source(Reader, Dir.filePath("two.txt"))}, Output, "7z");
        R.value_.composition_.separateArchives_ = true;
        R.value_.selfExtracting_ = true;
        auto& Options = std::get<SevenZipCreateSettings>(R.value_.settings_);
        Options.encrypt_ = Options.encryptHeaders_ = true;
        auto Prepared = PrepareCreation(R, {}, Password("fixture-only"));
        QVERIFY(Prepared.HasValue());
        auto Result = Run(std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "separate");
        const auto Tool = QDir(QCoreApplication::applicationDirPath()).filePath("../sevenzip-tools/official/7z.exe");
        for (const auto& Name : {"one", "two"}) {
            const auto Target = QDir(Output).filePath(QString(Name) + ".exe");
            QProcess Test;
            Test.start(Tool, {"x", "-so", "-pfixture-only", Target});
            QVERIFY(Test.waitForFinished()); QCOMPARE(Test.exitCode(), 0);
            QCOMPARE(Test.readAllStandardOutput(), QByteArray(Name));
            Test.start(Tool, {"l", "-pwrong", Target});
            QVERIFY(Test.waitForFinished()); QVERIFY(Test.exitCode() != 0);
        }
    }
    void rejectUnsupportedProtection()
    {
        QTemporaryDir Dir;
        hc::settings::Repository Settings(Dir.filePath("settings"));
        const auto File = Dir.filePath("plain.txt");
        QVERIFY(Put(File, "data"));
        const auto Item = Source(MakeNativeReadProvider(LocatorKind::Local), File);
        auto R = Request(Settings, {Item}, Dir.filePath("wrong.exe"), "zip");
        R.value_.selfExtracting_ = true;
        QVERIFY(!PrepareCreation(R).HasValue());
        R = Request(Settings, {Item}, Dir.filePath("wrong.exe"), "7z");
        QVERIFY(!PrepareCreation(R).HasValue());
        R.value_.selfExtracting_ = true;
        for (auto Method : {SevenZipMethod::Bzip2, SevenZipMethod::Deflate, SevenZipMethod::Deflate64}) {
            std::get<SevenZipCreateSettings>(R.value_.settings_).method_ = Method;
            QVERIFY(!PrepareCreation(R).HasValue());
        }
        R = Request(Settings, {Item}, Dir.filePath("wrong.zip"), "zip");
        std::get<SevenZipCreateSettings>(R.value_.settings_).encrypt_ = true;
        QVERIFY(!PrepareCreation(R, {}, Password("한글")).HasValue());
        QVERIFY(!PrepareCreation(R, {}, Password(std::string(100, 'x'))).HasValue());
        QVERIFY(!PrepareCreation(R, {}, Password("")).HasValue());
    }
    void encryptedCreation()
    {
        const auto Tool = qEnvironmentVariable("HC_BENCH_7Z", QDir(QCoreApplication::applicationDirPath()).filePath("../sevenzip-tools/official/7z.exe")); QVERIFY(QFileInfo::exists(Tool));
        for (const auto Format : {"7z", "zip"}) {
            QTemporaryDir Dir; hc::settings::Repository Settings(Dir.filePath("settings")); const auto File = Dir.filePath("secret.txt"); QVERIFY(Put(File, "encrypted job bytes"));
            const auto Target = Dir.filePath(QString("encrypted.") + Format); auto Reader = MakeNativeReadProvider(LocatorKind::Local);
            auto R = Request(Settings, {Source(Reader, File)}, Target, Format); auto& Value = std::get<SevenZipCreateSettings>(R.value_.settings_); Value.encrypt_ = true;
            auto Prepared = PrepareCreation(R); QVERIFY(Prepared.HasValue()); Prepared.Value().request_.operation_.providerInteractions_ = true;
            auto Result = Run(std::move(Prepared.Value())); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "failed");
            QProcess Verify; Verify.start(Tool, {"t", "-parchive-test-password", Target}); QVERIFY(Verify.waitForFinished(15000)); QCOMPARE(Verify.exitCode(), 0);
        }
    }
};
QTEST_MAIN(ArchiveCreationTests)
#include "tstArchiveCreation.moc"
