#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/operationMetrics.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include "memoryArchive.hpp"
#include "memoryShare.hpp"
#include <QtTest>
#include <QTemporaryDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QUuid>
#include <Windows.h>
#include <Aclapi.h>
#include <winnetwk.h>
#include <atomic>
#include <thread>

using namespace hc::storage;
using namespace hc::operations;

// Folder copy/move engine (ITreeTransfer) and the coordinator around it.
namespace
{
    constexpr qint64 MiB = 1024 * 1024;
    QByteArray Payload(qint64 Size, int Seed)
    {
        QByteArray Bytes(Size, Qt::Uninitialized);
        quint32 State = 2166136261u ^ quint32(Seed);
        for (qint64 Index = 0; Index < Size; ++Index) { State = State * 16777619u + 13u; Bytes[Index] = char(State >> 24); }
        return Bytes;
    }
    std::wstring Wide(const QString& Path) { return QDir::toNativeSeparators(Path).toStdWString(); }
    FILETIME Time(qint64 UtcMs)
    {
        const auto Ticks = std::uint64_t(UtcMs + 11644473600000LL) * 10000;
        return FILETIME{DWORD(Ticks), DWORD(Ticks >> 32)};
    }
    qint64 ModifiedMs(const QString& Path)
    {
        WIN32_FILE_ATTRIBUTE_DATA Data{};
        if (!GetFileAttributesExW(Wide(Path).c_str(), GetFileExInfoStandard, &Data)) return -1;
        return qint64(((std::uint64_t(Data.ftLastWriteTime.dwHighDateTime) << 32) | Data.ftLastWriteTime.dwLowDateTime) / 10000) - 11644473600000LL;
    }
    DWORD Attributes(const QString& Path) { return GetFileAttributesW(Wide(Path).c_str()); }
    std::uint64_t FileIndex(const QString& Path)
    {
        const auto File = CreateFileW(Wide(Path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, 0, nullptr);
        if (File == INVALID_HANDLE_VALUE) return 0;
        const auto Close = qScopeGuard([&] { CloseHandle(File); });
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(File, &Info)) return 0;
        return (std::uint64_t(Info.nFileIndexHigh) << 32) | Info.nFileIndexLow;
    }
    // Relative path -> content, for every file below Root.
    std::map<QString, QByteArray> Snapshot(const QString& Root)
    {
        std::map<QString, QByteArray> Files;
        QDirIterator It(Root, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (It.hasNext()) {
            const auto Path = It.next(); QFile File(Path);
            Files[QDir(Root).relativeFilePath(Path)] = File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("<unreadable>");
        }
        return Files;
    }
    QStringList Folders(const QString& Root)
    {
        QStringList Paths;
        QDirIterator It(Root, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (It.hasNext()) Paths << QDir(Root).relativeFilePath(It.next());
        Paths.sort(); return Paths;
    }
    bool StageArtifacts(const QString& Root)
    {
        QDirIterator It(Root, {".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        return It.hasNext();
    }
    void ClearReadOnly(const QString& Root)
    {
        QDirIterator It(Root, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (It.hasNext()) { const auto Path = Wide(It.next()); SetFileAttributesW(Path.c_str(), FILE_ATTRIBUTE_NORMAL); }
    }
    // Metric counts of one job: the engine records "transfer.*" when detailed.
    std::map<QString, double> Counts(const QString& Scratch)
    {
        std::map<QString, double> Values;
        const auto Path = QDir(Scratch).filePath("metrics.json");
        if (!OperationMetrics::Instance().Save(Path, 1)) return Values;
        QFile File(Path); if (!File.open(QIODevice::ReadOnly)) return Values;
        const auto Metrics = QJsonDocument::fromJson(File.readAll()).object()["metrics"].toObject();
        for (auto It = Metrics.begin(); It != Metrics.end(); ++It) Values[It.key()] = It.value().toObject()["count"].toDouble();
        return Values;
    }
}

class FileTransferTests : public QObject
{
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> root_;
    std::shared_ptr<IStorageProvider> reader_;
    std::shared_ptr<IWritableStorage> writer_, target_;

    QString path(const QString& Name) const { return root_->filePath(Name); }
    Locator at(const QString& Name) const { return {LocatorKind::Local, QDir::toNativeSeparators(path(Name)).toStdString()}; }
    bool write(const QString& Name, const QByteArray& Bytes, DWORD Attributes = 0, std::optional<qint64> ModifiedUtcMs = {})
    {
        QDir().mkpath(QFileInfo(path(Name)).absolutePath());
        QFile File(path(Name));
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size()) return false;
        File.close();
        if (ModifiedUtcMs) {
            const HANDLE Handle = CreateFileW(Wide(path(Name)).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) return false;
            const auto Value = Time(*ModifiedUtcMs);
            const bool Set = SetFileTime(Handle, nullptr, nullptr, &Value);
            CloseHandle(Handle); if (!Set) return false;
        }
        return !Attributes || SetFileAttributesW(Wide(path(Name)).c_str(), Attributes);
    }
    // A tree with nested, empty, hidden, readonly, empty-file and multi-MiB entries.
    void buildTree(const QString& Base)
    {
        for (int Index = 0; Index < 40; ++Index)
            QVERIFY(write(QStringLiteral("%1/f%2/small-%3.txt").arg(Base).arg(Index % 4).arg(Index), Payload(100 + Index * 37, Index)));
        QVERIFY(write(Base + "/f1/deep/deeper/deepest/leaf.bin", Payload(4096, 99)));
        QVERIFY(write(Base + "/large.bin", Payload(3 * MiB + 17, 7)));
        QVERIFY(write(Base + "/empty.dat", {}));
        QVERIFY(write(Base + "/hidden.txt", "hidden", FILE_ATTRIBUTE_HIDDEN, 1500000000000LL));
        QVERIFY(write(Base + "/readonly.txt", "readonly", FILE_ATTRIBUTE_READONLY, 1400000000000LL));
        QVERIFY(QDir().mkpath(path(Base + "/f2/empty-folder")));
        // Empty folders finish right after their creation is reported; the
        // ledger must still receive every one of them.
        for (int Index = 0; Index < 50; ++Index) QVERIFY(QDir().mkpath(path(QStringLiteral("%1/f3/empty/%2").arg(Base).arg(Index))));
    }
    JobResult run(FileOperationRequest Request, OperationContext Context,
        const std::function<InteractionChoice(const InteractionRequest&)>& Answer = {},
        const std::function<void(const JobSnapshot&)>& Observe = {})
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context);
        if (!Job.HasValue()) { JobResult Failed; Failed.snapshot_.state_ = JobState::Failed; Failed.snapshot_.error_ = Job.Failure(); return Failed; }
        QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 60000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue() && Observe) Observe(State.Value());
            if (State.HasValue() && State.Value().interaction_ && Answer) {
                const auto Query = *State.Value().interaction_;
                Scheduler.Reply(Job.Value().id_, {Query.id_, Answer(Query), {}});
            }
            QTest::qWait(5);
        }
        if (Timer.elapsed() >= 60000) Scheduler.Cancel(Job.Value().id_);
        return Job.Value().completion_.get();
    }
    FileOperationRequest request(FileOperation Operation, const QString& Source, const QString& Destination)
    {
        FileOperationRequest Request; Request.operation_ = Operation;
        // The panel's own listing entry, as product requests carry it.
        auto Entry = reader_->Resolve(at(Source), {}).get();
        if (Entry.HasValue()) Request.sources_.push_back({Entry.Value(), reader_, writer_});
        Request.destination_ = at(Destination); Request.destinationWriter_ = target_;
        Request.fileLockInteractions_ = true;
        return Request;
    }
    static OperationContext engine(std::size_t Workers = 4)
    {
        OperationContext Context; Context.flushFileContents_ = false; Context.fileTransferWorkers_ = Workers;
        return Context;
    }
    // Drives the engine directly until it finishes.
    static Result<TreeTransferBatch> drain(ITreeTransfer& Transfer, std::vector<TreeTransferEntry>& Done)
    {
        QElapsedTimer Timer; Timer.start();
        for (;;) {
            auto Batch = Transfer.Collect(128, std::chrono::milliseconds(50));
            if (!Batch.HasValue()) return Batch;
            for (auto& Entry : Batch.Value().done_) Done.push_back(std::move(Entry));
            if (Batch.Value().finished_) return Batch;
            if (Timer.elapsed() > 60000) return Error{ErrorCategory::Unavailable, "test-timeout"};
        }
    }

private slots:
    void initTestCase()
    {
        root_ = std::make_unique<QTemporaryDir>(); QVERIFY(root_->isValid());
        reader_ = MakeNativeReadProvider(LocatorKind::Local);
        writer_ = MakeNativeWritableStorage(LocatorKind::Local, reader_);
        target_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
    }
    void smbPreparedPublication_data()
    {
        QTest::addColumn<unsigned>("Expected"); QTest::addColumn<bool>("Prepare"); QTest::addColumn<bool>("Publish");
        QTest::newRow("normal") << unsigned(FILE_ATTRIBUTE_NORMAL) << true << true;
        QTest::newRow("archive") << unsigned(FILE_ATTRIBUTE_ARCHIVE) << true << true;
        QTest::newRow("hidden") << unsigned(FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE) << true << true;
        QTest::newRow("readonly") << unsigned(FILE_ATTRIBUTE_READONLY) << true << true;
        QTest::newRow("unprepared") << unsigned(FILE_ATTRIBUTE_ARCHIVE) << false << true;
        QTest::newRow("abort") << unsigned(FILE_ATTRIBUTE_ARCHIVE) << true << false;
    }
    // A worker sends the metadata of a stage before the job publishes the file.
    void smbPreparedPublication()
    {
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QFETCH(unsigned, Expected); QFETCH(bool, Prepare); QFETCH(bool, Publish);
        constexpr DWORD Mask = FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_TEMPORARY;
        constexpr qint64 Modified = 1700000000000LL;
        QTemporaryDir Remote(QDir(Share).filePath("hc-prepared-XXXXXX")), Scratch; QVERIFY(Remote.isValid() && Scratch.isValid());
        const auto Clean = qScopeGuard([&] { ClearReadOnly(Remote.path()); });
        {
            const auto Probe = Wide(Remote.filePath("probe")); QFile File(Remote.filePath("probe")); QVERIFY(File.open(QIODevice::WriteOnly)); File.close();
            QVERIFY(SetFileAttributesW(Probe.c_str(), Expected)); const auto Stored = GetFileAttributesW(Probe.c_str());
            QVERIFY(SetFileAttributesW(Probe.c_str(), FILE_ATTRIBUTE_NORMAL) && QFile::remove(File.fileName()));
            if ((Stored ^ Expected) & Mask) QSKIP("The share does not store these attributes");
        }
        const auto Reader = MakeNativeReadProvider(LocatorKind::Smb); const auto Writer = MakeNativeWritableStorage(LocatorKind::Smb, Reader);
        const auto Path = Remote.filePath("file.bin"); const Locator Target{LocatorKind::Smb, QDir::toNativeSeparators(Path).toStdString()};
        const auto Content = Payload(70001, 12);
        OperationContext Context; Context.flushFileContents_ = false; Context.expectedWriteBytes_ = Content.size();
        OperationMetrics::Instance().Reset(true);
        auto Stage = Writer->BeginWrite(Target, {}, Context); QVERIFY(Stage.HasValue());
        QVERIFY(Stage.Value()->Append(std::as_bytes(std::span(Content.constData(), std::size_t(Content.size()))), Context).HasValue());
        QVERIFY(Stage.Value()->SetMetadata({Modified, Expected}, Context).HasValue());
        if (Prepare) { QVERIFY(Stage.Value()->PreparePublication(Context, false).HasValue()); QVERIFY(Stage.Value()->PreparePublication(Context, false).HasValue()); }
        QVERIFY(!QFileInfo::exists(Path));
        const auto All = [&] { return QDir(Remote.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot); };
        if (!Publish) { QVERIFY(Stage.Value()->Abort().HasValue()); QCOMPARE(All(), QStringList{}); return; }
        auto Receipt = Stage.Value()->Commit(Context); QVERIFY(Receipt.HasValue());
        QVERIFY2(Receipt.Value().cleanupErrors_.empty(), Receipt.Value().cleanupErrors_.empty() ? "" : Receipt.Value().cleanupErrors_.front().code_.c_str());
        QVERIFY(!Receipt.Value().destinationIdentity_.empty());
        const auto Metrics = Counts(Scratch.path());
        QCOMPARE(Metrics.contains("native.stage.prepare-parallel"), Prepare); QCOMPARE(Metrics.contains("native.commit.prepare"), !Prepare);
        QCOMPARE(All(), QStringList{"file.bin"}); QCOMPARE(ModifiedMs(Path), Modified);
        // Samba hides the dot name of the stage, and the client caches that for 10 s.
        QTRY_COMPARE_WITH_TIMEOUT((Attributes(Path) ^ Expected) & Mask, DWORD(0), 20000);
        QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); QVERIFY(File.readAll() == Content);
    }
    void smbCopyFile2Streams_data()
    {
        QTest::addColumn<bool>("Move");
        QTest::addColumn<bool>("Named");
        QTest::newRow("copy-default") << false << false;
        QTest::newRow("copy-named") << false << true;
        QTest::newRow("move-default") << true << false;
        QTest::newRow("move-named") << true << true;
    }
    void smbCopyFile2Streams()
    {
        QFETCH(bool, Move);
        QFETCH(bool, Named);
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root supporting named streams");
        QTemporaryDir Remote(QDir(Share).filePath("hc-ads-XXXXXX"));
        QTemporaryDir Local(QDir(qEnvironmentVariable("HC_ADS_LOCAL_ROOT", QDir::tempPath())).filePath("hc-ads-XXXXXX"));
        QVERIFY(Remote.isValid() && Local.isValid());

        // Keep this above the local CopyFile2 cutoff to exercise large SMB transfers.
        const auto Source = Remote.filePath("sample.bin");
        std::map<QString, QByteArray> Streams{{QString{}, Payload(MiB + 1, 17)}};
        if (Named) {
            Streams.emplace(":notes", "notes");
            Streams.emplace(QStringLiteral(":한글"), QByteArray(8193, 'x'));
        }
        for (const auto& [Suffix, Bytes] : Streams) {
            QFile Stream(Source + Suffix);
            QVERIFY(Stream.open(QIODevice::WriteOnly));
            QCOMPARE(Stream.write(Bytes), Bytes.size());
        }
        auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Smb, Reader);
        auto Entry = Reader->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Source).toStdString()}, {}).get();
        QVERIFY(Entry.HasValue());
        FileOperationRequest Request;
        Request.operation_ = Move ? FileOperation::Move : FileOperation::Copy;
        Request.confirmDelete_ = false;
        Request.sources_ = {{Entry.Value(), Reader, Writer}};
        Request.destination_ = {LocatorKind::Local, QDir::toNativeSeparators(Local.path()).toStdString()};
        Request.destinationWriter_ = target_;
        Request.copyOptions_.streams_ = true;
        const auto Result = run(std::move(Request), engine());
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "incomplete");
        QCOMPARE(QFileInfo::exists(Source), !Move);
        for (const auto& [Suffix, Bytes] : Streams) {
            QFile Stream(Local.filePath("sample.bin") + Suffix);
            QVERIFY(Stream.open(QIODevice::ReadOnly));
            QCOMPARE(Stream.readAll(), Bytes);
        }
    }
    void smbTransferResumes_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"automatic", "headless-limit", "reconnect", "cancel", "changed-source"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void smbTransferResumes()
    {
        QFETCH(QString, Scenario);
        const bool Interactive = Scenario != "headless-limit" && Scenario != "automatic";
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QTemporaryDir Remote(QDir(Share).filePath("hc-resume-XXXXXX"));
        QTemporaryDir Local;
        QVERIFY(Remote.isValid() && Local.isValid());
        const auto Input = Remote.filePath("resume.bin");
        const auto Content = Payload(2 * MiB + 17, 71);
        QFile Source(Input);
        QVERIFY(Source.open(QIODevice::WriteOnly));
        QCOMPARE(Source.write(Content), Content.size());
        Source.close();

        struct RetryAttempts { int reads_ = 0, opens_ = 0, seeks_ = 0; std::uint64_t offset_ = 0; bool persistent_ = false; } Attempts;
        Attempts.persistent_ = Scenario != "automatic";
        class InterruptedStream final : public IReadStream {
        public:
            InterruptedStream(std::shared_ptr<IReadStream> Inner, RetryAttempts& State) : inner_(std::move(Inner)), state_(State) {}
            bool CanSeek() const override { return inner_->CanSeek(); }
            Task<ReadChunk> Read(std::size_t MaxBytes, OperationContext Context) override {
                const auto Call = ++state_.reads_;
                if (Call == 2 || (state_.persistent_ && Call > 2))
                    return Ready<ReadChunk>(Error{ErrorCategory::Unavailable, "win32:64", {"smb"}});
                return inner_->Read(MaxBytes, Context);
            }
            Task<Unit> Seek(std::uint64_t Offset, OperationContext Context) override {
                ++state_.seeks_; state_.offset_ = Offset;
                return inner_->Seek(Offset, Context);
            }
        private:
            std::shared_ptr<IReadStream> inner_;
            RetryAttempts& state_;
        };
        class InterruptedReader final : public IStorageProvider {
        public:
            explicit InterruptedReader(RetryAttempts& State) : state_(State) {}
            std::shared_ptr<IStorageProvider> inner_ = MakeNativeReadProvider(LocatorKind::Smb);
            ProviderId Id() const override { return inner_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return inner_->Supports(Op, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator L, OperationContext C) override { return inner_->Enumerate(L, C); }
            Task<EntrySnapshot> Stat(ResourceId R, OperationContext C) override { return inner_->Stat(R, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId R, OperationContext C) override {
                ++state_.opens_;
                auto Opened = inner_->OpenRead(R, C).get();
                if (!Opened.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Opened.Failure());
                std::shared_ptr<IReadStream> Stream = std::make_shared<InterruptedStream>(std::move(Opened.Value()), state_);
                return Ready<std::shared_ptr<IReadStream>>(std::move(Stream));
            }
        private:
            RetryAttempts& state_;
        };
        auto Reader = std::make_shared<InterruptedReader>(Attempts);
        auto Entry = Reader->inner_->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Input).toStdString()}, {}).get();
        QVERIFY(Entry.HasValue());
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Move;
        Request.sources_ = {{Entry.Value(), Reader, MakeNativeWritableStorage(LocatorKind::Smb, Reader->inner_)}};
        Request.destination_ = {LocatorKind::Local, Local.path().toStdString()};
        Request.destinationWriter_ = target_;
        Request.copyOptions_.verify_ = true;
        auto Context = engine(); Context.providerInteractions_ = Interactive;
        int Questions = 0;
        std::string Reason;
        bool Changed = false;
        const auto Done = run(std::move(Request), Context, [&](const InteractionRequest& Query) {
            ++Questions; Reason = Query.reason_;
            if (Scenario == "cancel" || Questions > 2) return InteractionChoice::Cancel;
            if (Scenario == "changed-source") {
                QFile Replacement(Input);
                Changed = Replacement.open(QIODevice::Append) && Replacement.write("x", 1) == 1;
            }
            if (Questions == 2 || Changed) Attempts.persistent_ = false;
            return InteractionChoice::Retry;
        });
        const bool Completed = Scenario == "automatic" || Scenario == "reconnect";
        QCOMPARE(Done.snapshot_.state_, Completed ? JobState::Completed : Scenario == "cancel" ? JobState::Cancelled : JobState::Failed);
        QCOMPARE(Questions, Scenario == "reconnect" ? 2 : Interactive ? 1 : 0);
        if (Interactive) QCOMPARE(Reason, std::string("network-disconnected:win32:64"));
        if (Scenario == "changed-source") QVERIFY(Changed);
        QCOMPARE(Attempts.opens_, Scenario == "automatic" ? 2 : Scenario == "reconnect" ? 6 : Scenario == "changed-source" ? 5 : 4);
        QCOMPARE(Attempts.offset_, uint64_t(MiB));
        QCOMPARE(QFileInfo::exists(Input), !Completed);
        QVERIFY(!StageArtifacts(Local.path()));
        if (!Completed) {
            if (Scenario == "headless-limit") QVERIFY(Done.snapshot_.error_ && Done.snapshot_.error_->code_ == "win32:64");
            QVERIFY(QDir(Local.path()).isEmpty());
        } else {
            QFile Output(Local.filePath("resume.bin"));
            QVERIFY(Output.open(QIODevice::ReadOnly));
            QCOMPARE(Output.readAll(), Content);
            QCOMPARE(Done.snapshot_.progress_.bytesDone_, uint64_t(Content.size()));
        }
    }
    void serverSideCopy_data()
    {
        QTest::addColumn<QString>("Scenario");
        QTest::addColumn<int>("Keys");
        QTest::addColumn<int>("Requests");
        QTest::addColumn<int>("Reads");
        QTest::newRow("whole") << "whole" << 1 << 3 << 0;
        QTest::newRow("refused-first") << "refused-first" << 1 << 1 << 3;
        QTest::newRow("refused-later") << "refused-later" << 1 << 2 << 2;
        QTest::newRow("reconnect") << "reconnect" << 2 << 4 << 0;
        QTest::newRow("cancel") << "cancel" << 1 << 2 << 0;
        QTest::newRow("cancel-unanswered") << "cancel-unanswered" << 1 << 2 << 0;
        QTest::newRow("one-request") << "one-request" << 1 << 1 << 0;
        QTest::newRow("small") << "small" << 0 << 0 << 1;
        QTest::newRow("disabled") << "disabled" << 0 << 0 << 3;
        QTest::newRow("paced") << "paced" << 0 << 0 << 3;
    }
    void serverSideCopy()
    {
        QFETCH(QString, Scenario);
        QFETCH(int, Keys);
        QFETCH(int, Requests);
        QFETCH(int, Reads);
        const auto Share = std::make_shared<hc::storage::test::MemoryShare>();
        const std::string Root = "\\\\memory\\share", Source = Root + "\\in\\file.bin", Target = Root + "\\out\\file.bin";
        const auto Content = Payload(Scenario == "small" ? 64 * 1024 - 1 : Scenario == "one-request" ? 300000 : 2 * MiB + 17, 73);
        Share->Put(Source, Content); Share->folders_ = {Root + "\\in", Root + "\\out"};
        std::atomic_bool Blocked = false, TimedOut = false;
        Share->serverCopy_ = [&](int Request, std::uint64_t, std::uint64_t Bytes, const OperationContext& Context) -> Result<ServerCopyStep> {
            if (Request == (Scenario == "refused-first" ? 1 : Scenario == "refused-later" ? 2 : 0)) return ServerCopyStep{};
            if (Scenario == "reconnect" && Request == 2) return Error{ErrorCategory::Unavailable, "win32:64", {"smb"}};
            if (Scenario == "cancel" && Request == 2) {
                Blocked = true;
                while (!Context.stopToken_.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return *Context.Check({"smb"});
            }
            if (Scenario == "cancel-unanswered" && Request == 2) {
                // Windows ends a request without an answer after 60 s, not earlier.
                Blocked = true;
                while (!TimedOut) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return Error{ErrorCategory::Unavailable, "win32:121", {"smb"}};
            }
            return ServerCopyStep{true, std::min<std::uint64_t>(Bytes, MiB)};
        };
        const auto Reader = std::make_shared<hc::storage::test::MemoryReader>(Share);
        const auto Writer = std::make_shared<hc::storage::test::MemoryWriter>(Share);
        FileOperationRequest Request;
        Request.sources_ = {{*Share->Find({LocatorKind::Smb, Source}), Reader, Writer}};
        Request.destination_ = {LocatorKind::Smb, Root + "\\out"}; Request.destinationWriter_ = Writer;
        if (Scenario == "paced") Request.bytesPerSecondLimit_ = 1ull << 30;
        auto Context = engine(); Context.serverSideCopy_ = Scenario != "disabled";
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context);
        QVERIFY(Job.HasValue());
        if (Scenario == "cancel") {
            QTRY_VERIFY(Blocked);
            Scheduler.Cancel(Job.Value().id_);
        }
        if (Scenario == "cancel-unanswered") {
            const auto Answer = qScopeGuard([&] { TimedOut = true; });
            QTRY_VERIFY(Blocked);
            QElapsedTimer Timer; Timer.start();
            Scheduler.Cancel(Job.Value().id_);
            QVERIFY2(Timer.elapsed() < 200, qPrintable(QString::number(Timer.elapsed())));
            // The request still owns the stage and both files.
            QTest::qWait(300);
            QVERIFY(Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready);
            QCOMPARE(Share->activeStages_, 1); QCOMPARE(Share->aborted_, 0);
        }
        QTRY_VERIFY(Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
        const auto Done = Job.Value().completion_.get();
        const bool Cancelled = Scenario.startsWith("cancel");
        QVERIFY2(Done.snapshot_.state_ == (Cancelled ? JobState::Cancelled : JobState::Completed),
            Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        const auto Output = Share->Get(Target);
        QCOMPARE(Output.has_value(), !Cancelled);
        if (Output) { QVERIFY(*Output == Content); QCOMPARE(Done.snapshot_.progress_.bytesDone_, std::uint64_t(Content.size())); }
        QCOMPARE(Share->aborted_, Cancelled ? 1 : 0);
        QCOMPARE(Share->activeStages_, 0);
        QCOMPARE(Share->stages_, 1);
        QCOMPARE(Share->keys_, Keys);
        QCOMPARE(Share->serverRequests_, Requests);
        if (Scenario != "paced") QCOMPARE(Share->reads_, Reads);
        if (Scenario == "refused-later") QCOMPARE(Share->seekOffset_, std::uint64_t(MiB));
        QVERIFY(*Share->Get(Source) == Content);
    }
    void replacingMoveRenames_data()
    {
        QTest::addColumn<QString>("Scenario");
        QTest::addColumn<int>("Replacements");
        QTest::addColumn<int>("Copies");
        QTest::newRow("replace-policy") << "replace-policy" << 1 << 0;
        QTest::newRow("replace-answer") << "replace-answer" << 1 << 0;
        QTest::newRow("skip-answer") << "skip-answer" << 0 << 0;
        QTest::newRow("new-name") << "new-name" << 0 << 0;
        QTest::newRow("unsupported") << "unsupported" << 0 << 1;
        QTest::newRow("reconnect") << "reconnect" << 1 << 0;
        QTest::newRow("backup-lost") << "backup-lost" << 0 << 0;
        QTest::newRow("backup-kept") << "backup-kept" << 1 << 0;
        QTest::newRow("other-volume") << "other-volume" << 0 << 1;
        QTest::newRow("filtered") << "filtered" << 0 << 1;
        QTest::newRow("recovery-journal") << "recovery-journal" << 0 << 1;
    }
    void replacingMoveRenames()
    {
        QFETCH(QString, Scenario);
        QFETCH(int, Replacements);
        QFETCH(int, Copies);
        const auto Share = std::make_shared<hc::storage::test::MemoryShare>();
        const std::string Root = "\\\\memory\\share", Source = Root + "\\in\\file.bin", Target = Root + "\\out\\file.bin";
        const auto Content = Payload(100000, 76);
        Share->Put(Source, Content); Share->Put(Target, "previous"); Share->folders_ = {Root + "\\in", Root + "\\out"};
        Share->canRename_ = Scenario != "other-volume"; Share->canReplace_ = Scenario != "unsupported";
        int Failures = 0;
        Share->fail_ = [&](const char* Step, const std::string&) -> std::optional<Error> {
            if (!std::strcmp(Step, "replace") && Scenario == "reconnect" && ++Failures < 3) return Error{ErrorCategory::Unavailable, "win32:64", {"smb"}};
            if (!std::strcmp(Step, "replace") && Scenario == "backup-lost") return Error{ErrorCategory::Unavailable, "backup-restore-failed", {"smb"}, {}, false, "preserved-backup:kept"};
            if (!std::strcmp(Step, "backup") && Scenario == "backup-kept") return Error{ErrorCategory::Unavailable, "win32:5", {"smb"}, {}, false, "preserved-backup:kept"};
            return {};
        };
        const auto Reader = std::make_shared<hc::storage::test::MemoryReader>(Share);
        const auto Writer = std::make_shared<hc::storage::test::MemoryWriter>(Share);
        FileOperationRequest Request; Request.operation_ = FileOperation::Move;
        Request.sources_ = {{*Share->Find({LocatorKind::Smb, Source}), Reader, Writer}};
        Request.destination_ = {LocatorKind::Smb, Root + "\\out"}; Request.destinationWriter_ = Writer;
        const bool Asks = Scenario.endsWith("-answer") || Scenario == "new-name" || Scenario == "reconnect";
        Request.conflict_ = Asks ? ConflictPolicy::Ask : ConflictPolicy::Replace;
        if (Scenario == "filtered") Request.includePattern_ = "*.bin";
        auto Context = engine();
        if (Scenario == "recovery-journal") Context.writeCheckpoint_ = [](const WriteRecoveryRecord&, std::optional<std::uint64_t>) -> Result<std::uint64_t> { return std::uint64_t(1); };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context);
        QVERIFY(Job.HasValue());
        int Questions = 0; std::string Asked;
        QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 20000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue() && State.Value().interaction_ && State.Value().interaction_->id_ != Asked) {
                const auto Query = *State.Value().interaction_; ++Questions; Asked = Query.id_;
                Scheduler.Reply(Job.Value().id_, {Query.id_, Scenario == "new-name" ? InteractionChoice::Rename
                    : Scenario == "skip-answer" ? InteractionChoice::Skip : InteractionChoice::Replace, Scenario == "new-name" ? "other.bin" : ""});
            }
            QTest::qWait(2);
        }
        const auto Done = Job.Value().completion_.get();
        const bool Kept = Scenario == "backup-kept", Lost = Scenario == "backup-lost";
        QVERIFY2(Done.snapshot_.state_ == (Kept || Lost ? JobState::Failed : JobState::Completed), Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        // One conflict question, also after two lost connections.
        QCOMPARE(Questions, Asks ? 1 : 0);
        QCOMPARE(Share->replacements_, Replacements);
        QCOMPARE(Share->commits_, Copies);
        QCOMPARE(Share->reads_ > 0, Copies > 0);
        const bool Untouched = Lost || Scenario == "skip-answer";
        QCOMPARE(Share->Get(Source).has_value(), Untouched);
        QVERIFY(*Share->Get(Scenario == "new-name" ? Root + "\\out\\other.bin" : Target) == (Untouched ? QByteArray("previous") : Content));
        if (Scenario == "new-name") { QCOMPARE(Share->renames_, 1); QCOMPARE(*Share->Get(Target), QByteArray("previous")); }
        if (Kept || Lost) QCOMPARE(Done.snapshot_.error_->userAction_, std::string("preserved-backup:kept"));
        if (Lost) QCOMPARE(Done.snapshot_.error_->code_, std::string("backup-restore-failed"));
        if (!Untouched) QCOMPARE(Done.snapshot_.progress_.bytesDone_, std::uint64_t(Content.size()));
    }
    void concurrentNetworkMove_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"complete", "streaming", "one-worker", "selection", "selection-unsized", "selection-reconnect", "page-reconnect", "page-kept-backup", "remove-busy", "remove-denied", "disk-full", "reconnect", "cancel", "conflict", "readonly",
                 "streams", "selection-streams", "selection-unsized-streams", "page-streams", "page-streams-reconnect", "streams-limited"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void concurrentNetworkMove()
    {
        QFETCH(QString, Scenario);
        const auto Share = std::make_shared<hc::storage::test::MemoryShare>();
        const std::string Root = "\\\\memory\\share", From = Root + "\\in", To = "\\\\memory\\other";
        // Without a size calculation the job moves a selection in pages of files.
        const bool Page = Scenario.startsWith("page"), Selected = Page || Scenario.startsWith("selection");
        std::map<std::string, QByteArray> Files; // relative path -> contents
        Share->folders_ = {From, To};
        const int Folders = Selected ? 1 : 3;
        for (int Folder = 0; Folder < Folders; ++Folder) {
            const auto Prefix = Selected ? std::string{} : "tree\\f" + std::to_string(Folder) + "\\";
            for (int Index = 0; Index < (Selected ? 80 : 14); ++Index)
                Files[Prefix + (Index < 10 ? "file-0" : "file-") + std::to_string(Index) + ".bin"] = Payload(1000 + Index * 9000, Folder * 100 + Index);
            if (!Selected) Share->folders_.insert(From + "\\tree\\f" + std::to_string(Folder));
        }
        if (!Selected) Share->folders_.insert(From + "\\tree");
        std::uint64_t Total = 0;
        for (const auto& [Name, Bytes] : Files) { Share->Put(From + "\\" + Name, Bytes, Scenario == "readonly" && Name.ends_with("file-05.bin") ? 0x21 : 0x20); Total += Bytes.size(); }
        const std::string Below = Selected ? "\\file-06.bin" : "\\tree\\f1\\file-06.bin", Special = From + Below, SpecialTarget = To + Below;
        const bool Renames = Scenario == "page-kept-backup";
        // Named streams are found while a file is copied. They join the totals.
        const bool Streams = Scenario.contains("streams"), OneWorker = Scenario == "one-worker" || Scenario == "streams-limited";
        const std::uint64_t StreamBytes = Streams ? 700 : 0;
        if (Streams) Share->streamBytes_ = StreamBytes;
        bool Within = true;
        if (Renames) {
            Share->canRename_ = Share->canReplace_ = true;
            for (const auto& [Name, Bytes] : Files) Share->Put(To + "\\" + Name, "previous");
        }
        if (Scenario == "conflict") {
            Share->folders_.insert({To + "\\tree", To + "\\tree\\f1"});
            for (const char* Name : {"02", "04", "06"}) Share->Put(To + "\\tree\\f1\\file-" + Name + ".bin", "previous");
        }
        std::atomic<int> Busy = 0, Removed = 0;
        Share->fail_ = [&](const char* Step, const std::string& Path) -> std::optional<Error> {
            const bool Remove = !std::strcmp(Step, "remove");
            // The network time of a real share. Without it one worker is enough.
            if (!std::strcmp(Step, "append")) std::this_thread::sleep_for(std::chrono::milliseconds(3));
            if (Remove) ++Removed;
            if (Remove && Path == Special && Scenario == "remove-busy" && ++Busy <= 2) return Error{ErrorCategory::Unavailable, "win32:32", {"smb"}, {}, true};
            if (Remove && Path == Special && Scenario == "remove-denied") return Error{ErrorCategory::AccessDenied, "win32:5", {"smb"}};
            if (Remove && Path == Special && Scenario == "reconnect" && ++Busy <= 1) return Error{ErrorCategory::Unavailable, "win32:64", {"smb"}};
            // Not repeatable in the worker. The job starts this file again.
            if (!std::strcmp(Step, "commit") && Path == SpecialTarget && Selected && Scenario.endsWith("reconnect") && ++Busy <= 1) return Error{ErrorCategory::Unavailable, "win32:64", {"smb"}};
            if (!std::strcmp(Step, "backup") && Path == Special) return Error{ErrorCategory::Unavailable, "win32:5", {"smb"}, {}, false, "preserved-backup:kept"};
            if (!std::strcmp(Step, "commit") && Path == SpecialTarget && Scenario == "disk-full") return Error{ErrorCategory::Unavailable, "win32:112", {"smb"}};
            return {};
        };
        const auto Reader = std::make_shared<hc::storage::test::MemoryReader>(Share);
        const auto Writer = std::make_shared<hc::storage::test::MemoryWriter>(Share);
        FileOperationRequest Request; Request.operation_ = FileOperation::Move;
        Request.fileLockInteractions_ = true;
        Request.calculateSizeBefore_ = Scenario != "streaming" && !Scenario.startsWith("selection-unsized") && !Page;
        Request.copyOptions_.streams_ = Streams;
        if (Scenario == "streams-limited") Request.maxBytes_ = Total + Files.size() * StreamBytes;
        if (Renames) Request.conflict_ = ConflictPolicy::Replace;
        if (Selected) {
            std::vector<EntrySnapshot> Entries;
            for (const auto& [Name, Bytes] : Files) Entries.push_back(*Share->Find({LocatorKind::Smb, From + "\\" + Name}));
            Request.selection_ = std::make_shared<hc::storage::test::MemorySelection>(std::move(Entries), Reader);
            Request.selectionRoot_ = {LocatorKind::Smb, From}; Request.selectionWriter_ = Writer;
        }
        else Request.sources_ = {{*Share->Find({LocatorKind::Smb, From + "\\tree"}), Reader, Writer}};
        Request.destination_ = {LocatorKind::Smb, To}; Request.destinationWriter_ = Writer;
        auto Context = engine(); Context.fileCopyWorkers_ = Scenario == "one-worker" ? 1 : 0;
        Context.providerInteractions_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context);
        QVERIFY(Job.HasValue());
        std::vector<std::string> Questions; std::string Asked; std::uint64_t Seen = 0; bool Monotonic = true, Cancelled = false;
        QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 30000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue()) {
                const auto& Progress = State.Value().progress_;
                Monotonic &= Progress.bytesDone_ >= Seen; Seen = (std::max)(Seen, Progress.bytesDone_);
                Within &= !Progress.bytesTotal_ || Progress.bytesDone_ <= *Progress.bytesTotal_;
                if (Scenario == "cancel" && Removed >= 5 && !std::exchange(Cancelled, true)) Scheduler.Cancel(Job.Value().id_);
                if (State.Value().interaction_ && State.Value().interaction_->id_ != Asked) {
                    const auto Query = *State.Value().interaction_; Asked = Query.id_;
                    Questions.push_back(Query.destination_);
                    auto Answer = InteractionChoice::Retry; std::string Value;
                    if (Query.kind_ == InteractionKind::ReadOnlyRemoval) Answer = InteractionChoice::Confirm;
                    if (Query.kind_ == InteractionKind::Overwrite) {
                        // Automatic renames exist for copies only.
                        QVERIFY(std::ranges::find(Query.choices_, InteractionChoice::RenameIncoming) == Query.choices_.end());
                        Answer = Questions.size() == 1 ? InteractionChoice::Replace : Questions.size() == 2 ? InteractionChoice::Skip : InteractionChoice::Rename;
                        if (Answer == InteractionChoice::Rename) Value = "renamed.bin";
                    }
                    Scheduler.Reply(Job.Value().id_, {Query.id_, Answer, Value});
                }
            }
            QTest::qWait(1);
        }
        QVERIFY(Timer.elapsed() < 30000);
        const auto Done = Job.Value().completion_.get();
        const bool Fails = Scenario == "remove-denied" || Scenario == "disk-full" || Renames;
        QVERIFY2(Done.snapshot_.state_ == (Fails ? JobState::Failed : Scenario == "cancel" ? JobState::Cancelled : JobState::Completed),
            Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        QVERIFY(Monotonic);
        QVERIFY(Within);
        if (Renames) {
            // One backup stays behind. The files after it still move.
            QCOMPARE(Share->replacements_, int(Files.size())); QCOMPARE(Share->mostStages_, 0);
            for (const auto& [Name, Bytes] : Files) QVERIFY2(!Share->Get(From + "\\" + Name) && *Share->Get(To + "\\" + Name) == Bytes, Name.c_str());
            QCOMPARE(Done.items_.size(), Files.size());
            return;
        }
        if (Streams) QVERIFY(Share->streamCopies_ >= int(Files.size()));
        if (OneWorker) QCOMPARE(Share->mostStages_, 1);
        else QVERIFY2(Share->mostStages_ > 2 && Share->mostStages_ <= 8, qPrintable(QString::number(Share->mostStages_)));
        QCOMPARE(Share->activeStages_, 0);
        // Every file keeps its source or has its committed copy, and no source
        // disappears before that commit.
        std::map<std::string, std::size_t> Order;
        for (std::size_t Index = 0; Index < Share->events_.size(); ++Index) Order[Share->events_[Index]] = Index;
        for (const auto& [Name, Bytes] : Files) {
            const auto Source = Share->Get(From + "\\" + Name);
            auto Target = To + "\\" + Name;
            if (Scenario == "conflict" && Name.ends_with("f1\\file-06.bin")) Target = To + "\\tree\\f1\\renamed.bin";
            const auto Copy = Share->Get(Target);
            QVERIFY2((Source && *Source == Bytes) || (Copy && *Copy == Bytes), Name.c_str());
            if (!Source) {
                QVERIFY(Order.contains("commit " + Target) && Order.contains("remove " + From + "\\" + Name));
                QVERIFY(Order["commit " + Target] < Order["remove " + From + "\\" + Name]);
            }
            const bool Skipped = Scenario == "conflict" && Name.ends_with("f1\\file-04.bin");
            if (Done.snapshot_.state_ == JobState::Completed) QCOMPARE(Source.has_value(), Skipped);
            if (Skipped) QCOMPARE(*Copy, QByteArray("previous"));
            // A folder is removed after all of its files.
            const auto Folder = "remove " + From + "\\" + Name.substr(0, Name.find_last_of('\\'));
            if (!Selected && Order.contains(Folder)) QVERIFY(Order["remove " + From + "\\" + Name] < Order[Folder]);
        }
        QCOMPARE(int(Questions.size()), Scenario == "conflict" ? 3 : Scenario == "reconnect" ? 1 : Scenario == "readonly" ? 3 : 0);
        if (Scenario == "conflict") {
            QVERIFY(Questions[0].ends_with("file-02.bin") && Questions[1].ends_with("file-04.bin") && Questions[2].ends_with("file-06.bin"));
            QVERIFY(Share->folders_.contains(From + "\\tree\\f1") && Share->folders_.contains(From + "\\tree"));
            QVERIFY(!Share->folders_.contains(From + "\\tree\\f0"));
        }
        else if (Done.snapshot_.state_ == JobState::Completed) {
            QCOMPARE(Done.snapshot_.progress_.bytesDone_, Total + Files.size() * StreamBytes);
            if (Done.snapshot_.progress_.bytesTotal_) QCOMPARE(*Done.snapshot_.progress_.bytesTotal_, Total + Files.size() * StreamBytes);
            if (!Selected) QVERIFY(!Share->folders_.contains(From + "\\tree"));
        }
        if (Scenario == "remove-denied") QVERIFY(Share->Get(Special) && Share->Get(SpecialTarget));
    }
    void concurrentArchiveExtraction_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"complete", "encrypted", "large-members", "budget", "skip-existing", "questions", "replace-all", "damaged", "damaged-first", "append-fails", "cancel",
                 "one-worker", "speed-limit", "nested", "local-target", "unordered"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void concurrentArchiveExtraction()
    {
        QFETCH(QString, Scenario);
        const bool Local = Scenario == "local-target", Budget = Scenario == "budget";
        const std::string To = Local ? "C:\\memory" : "\\\\memory\\share"; const auto Kind = Local ? LocatorKind::Local : LocatorKind::Smb;
        const auto Share = std::make_shared<hc::storage::test::MemoryShare>(); Share->folders_ = {To};
        const auto Archive = std::make_shared<hc::storage::test::MemoryArchive>("D:\\input\\solid.7z");
        Archive->ordered_ = Scenario != "unordered"; Archive->encrypted_ = Scenario == "encrypted"; Archive->nesting_ = Scenario == "nested" ? 2 : 1;
        const int Count = Budget ? 14 : 50;
        for (int Index = 0; Index < Count; ++Index) {
            auto Size = Budget ? 11 * 1024 * 1024 : Index % 9 == 4 ? 0 : 500 + Index * 7000;
            if (Scenario == "large-members" && (Index == 0 || Index == 20 || Index == 21 || Index == 49)) Size = 17 * 1024 * 1024;
            Archive->members_.push_back({"/tree/f" + std::to_string(Index % 3) + (Index < 10 ? "/file-0" : "/file-") + std::to_string(Index) + ".bin", Payload(Size, Index)});
        }
        const auto Target = [&](int Index) { auto Path = Archive->members_[std::size_t(Index)].path_; std::ranges::replace(Path, '/', '\\'); return To + Path; };
        if (Scenario == "damaged") Archive->members_[23].broken_ = true;
        if (Scenario == "damaged-first") Archive->members_[0].broken_ = true;
        std::set<int> Existing;
        if (Scenario == "skip-existing") Existing = {0, 1, 12, 13, 14, 30, 49};
        if (Scenario == "questions") Existing = {0, 7, 19};
        if (Scenario == "replace-all") Existing = {5, 9, 40};
        for (const auto Index : Existing) { Share->folders_.insert({To + "\\tree", To + "\\tree\\f" + std::to_string(Index % 3)}); Share->Put(Target(Index), "previous"); }
        std::atomic<std::uint64_t> Decoded = 0, Stored = 0, Most = 0; std::atomic<int> Reads = 0, MostAhead = 0;
        Archive->reading_ = [&](int, std::uint64_t Bytes) {
            const auto Held = (Decoded += Bytes) - Stored; Most = (std::max)(Most.load(), Held);
            ++Reads; { const std::lock_guard Lock(Share->guard_); MostAhead = (std::max)(MostAhead.load(), Reads - Share->commits_); }
        };
        Share->fail_ = [&](const char* Step, const std::string& Path) -> std::optional<Error> {
            if (!std::strcmp(Step, "append")) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                if (Scenario == "append-fails" && Path == Target(23)) return Error{ErrorCategory::Unavailable, "win32:112", {"smb"}};
            }
            if (!std::strcmp(Step, "commit") && Budget) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); Stored += 11 * 1024 * 1024; }
            return {};
        };
        const auto Writer = std::make_shared<hc::storage::test::MemoryWriter>(Share);
        FileOperationRequest Request; Request.operation_ = FileOperation::Copy;
        Request.sources_ = {{*Archive->Find("/tree"), Archive, {}}};
        Request.destination_ = {Kind, To}; Request.destinationWriter_ = Writer; Request.createParents_ = true;
        if (Scenario == "skip-existing") Request.conflict_ = ConflictPolicy::Skip;
        if (Scenario == "speed-limit") Request.bytesPerSecondLimit_ = 1000u * 1024 * 1024;
        auto Context = engine(); Context.fileCopyWorkers_ = Scenario == "one-worker" ? 1 : 0; Context.providerInteractions_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context);
        QVERIFY(Job.HasValue());
        std::vector<std::string> Questions; std::string Asked; std::uint64_t Seen = 0; bool Monotonic = true, Cancelled = false;
        QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 30000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue()) {
                Monotonic &= State.Value().progress_.bytesDone_ >= Seen; Seen = (std::max)(Seen, State.Value().progress_.bytesDone_);
                if (Scenario == "cancel" && Share->Get(Target(10)) && !std::exchange(Cancelled, true)) Scheduler.Cancel(Job.Value().id_);
                if (State.Value().interaction_ && State.Value().interaction_->id_ != Asked) {
                    const auto Query = *State.Value().interaction_; Asked = Query.id_; Questions.push_back(Query.destination_);
                    auto Answer = InteractionChoice::ReplaceAll; std::string Value;
                    if (Scenario == "questions") Answer = Questions.size() == 1 ? InteractionChoice::Replace : Questions.size() == 2 ? InteractionChoice::Skip : InteractionChoice::Rename;
                    if (Answer == InteractionChoice::Rename) Value = "renamed.bin";
                    QTest::qWait(30); // the decoder may run ahead while the question is open
                    Scheduler.Reply(Job.Value().id_, {Query.id_, Answer, Value});
                }
            }
            QTest::qWait(1);
        }
        QVERIFY(Timer.elapsed() < 30000);
        const auto Done = Job.Value().completion_.get();
        const int FailedAt = Scenario == "damaged" || Scenario == "append-fails" ? 23 : Scenario == "damaged-first" ? 0 : -1;
        QVERIFY2(Done.snapshot_.state_ == (FailedAt >= 0 ? JobState::Failed : Scenario == "cancel" ? JobState::Cancelled : JobState::Completed),
            Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        if (FailedAt >= 0) QCOMPARE(Done.snapshot_.error_->code_, std::string(Scenario == "append-fails" ? "win32:112" : "7zip-extract-result:3"));
        QVERIFY(Monotonic); QVERIFY(Done.cleanupErrors_.empty()); QCOMPARE(Share->activeStages_, 0);
        const bool Sequential = Scenario == "one-worker" || Scenario == "speed-limit" || Scenario == "nested" || Local || !Archive->ordered_;
        qInfo() << Scenario << "stages" << Share->mostStages_ << "ahead" << MostAhead.load() << "most held" << Most.load() << "ms" << Timer.elapsed();
        if (Sequential || Scenario == "damaged-first") QCOMPARE(Share->mostStages_, 1);
        else QVERIFY2(Share->mostStages_ > 2 && Share->mostStages_ <= 8, qPrintable(QString::number(Share->mostStages_)));
        // The decoder advances once through the archive.
        if (Archive->ordered_) { QCOMPARE(Archive->violations_, 0); QVERIFY(std::ranges::is_sorted(Archive->decoded_)); }
        std::ranges::sort(Archive->decoded_); QVERIFY(std::ranges::adjacent_find(Archive->decoded_) == Archive->decoded_.end());
        QCOMPARE(Archive->passwords_, Archive->encrypted_ ? 1 : 0);
        if (Archive->ordered_) QCOMPARE(Archive->separate_, 0);
        if (Budget) QVERIFY2(Most <= 64u * 1024 * 1024 && Most > 33u * 1024 * 1024, qPrintable(QString::number(Most)));
        // Files appear in the stored order, complete or not at all.
        std::vector<std::string> Expected;
        for (int Index = 0; Index < Count; ++Index) {
            auto Path = Target(Index); const auto Found = Share->Get(Path);
            const bool Skipped = Scenario == "skip-existing" ? Existing.contains(Index) : Scenario == "questions" && Index == 7;
            if (Scenario == "questions" && Index == 19) { QCOMPARE(*Found, QByteArray("previous")); Path = To + "\\tree\\f1\\renamed.bin"; }
            if (Skipped) { QCOMPARE(*Found, QByteArray("previous")); continue; }
            const auto Copy = Share->Get(Path);
            if (FailedAt >= 0 && Index >= FailedAt) { QVERIFY(!Copy); continue; }
            if (Scenario == "cancel" && !Copy) continue;
            QVERIFY2(Copy && *Copy == Archive->members_[std::size_t(Index)].bytes_, Path.c_str()); Expected.push_back("commit " + Path);
        }
        auto Committed = Share->events_; if (!Archive->ordered_) { std::ranges::sort(Committed); std::ranges::sort(Expected); }
        QVERIFY(Committed == Expected);
        if (Scenario == "questions") {
            QCOMPARE(int(Questions.size()), 3);
            QVERIFY(Questions[0].ends_with("file-00.bin") && Questions[1].ends_with("file-07.bin") && Questions[2].ends_with("file-19.bin"));
        }
        else QCOMPARE(int(Questions.size()), Scenario == "replace-all" ? 1 : 0);
    }
    void nativeReplaceByRename_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"replace", "keeps-source-properties", "target-locked", "source-locked", "target-changed", "source-changed",
                 "same-file", "hard-link", "readonly-target", "mapped-target", "other-volume"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void nativeReplaceByRename()
    {
        QFETCH(QString, Scenario);
        const auto Base = "replace-rename/" + Scenario;
        const auto Input = Base + "/in/file.bin"; auto Output = Base + "/out/file.bin";
        const auto Content = Payload(70000, 77); const QByteArray Previous("previous");
        QVERIFY(write(Input, Content, 0, 1400000000000LL));
        std::unique_ptr<QTemporaryDir> Other;
        auto Target = path(Output);
        if (Scenario == "other-volume") {
            const auto Root = qEnvironmentVariable("HC_TEST_OTHER_VOLUME");
            if (Root.isEmpty()) QSKIP("Requires a folder on a second local volume");
            Other = std::make_unique<QTemporaryDir>(QDir(Root).filePath("hc-replace-XXXXXX")); QVERIFY(Other->isValid());
            Target = Other->filePath("file.bin");
            QFile File(Target); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(Previous), Previous.size());
        }
        else if (Scenario == "hard-link") {
            QVERIFY(QDir().mkpath(QFileInfo(Target).absolutePath()));
            QVERIFY(CreateHardLinkW(Wide(Target).c_str(), Wide(path(Input)).c_str(), nullptr));
        }
        else if (Scenario == "same-file") Target = path(Input);
        else QVERIFY(write(Output, Previous, Scenario == "readonly-target" ? FILE_ATTRIBUTE_READONLY : 0, 1300000000000LL));
        const auto Folder = QFileInfo(Target).absolutePath();
        const Locator To{LocatorKind::Local, QDir::toNativeSeparators(Target).toStdString()};
        if (Scenario == "keeps-source-properties") {
            QFile Stream(path(Input) + ":notes"); QVERIFY(Stream.open(QIODevice::WriteOnly)); QCOMPARE(Stream.write("stream"), 6);
        }
        const auto SourceIndex = FileIndex(path(Input));
        const auto Created = [](const QString& Path) { WIN32_FILE_ATTRIBUTE_DATA Data{}; GetFileAttributesExW(Wide(Path).c_str(), GetFileExInfoStandard, &Data);
            return (std::uint64_t(Data.ftCreationTime.dwHighDateTime) << 32) | Data.ftCreationTime.dwLowDateTime; };
        const auto SourceCreated = Created(path(Input)); const auto SourceModified = ModifiedMs(path(Input));
        auto Entry = reader_->Resolve(at(Input), {}).get(); QVERIFY(Entry.HasValue());
        const auto Existing = target_->Inspect(To, {}); QVERIFY(Existing.HasValue() && Existing.Value());
        HANDLE Held = INVALID_HANDLE_VALUE, Mapping = nullptr; void* View = nullptr;
        const auto Release = [&] { if (View) UnmapViewOfFile(std::exchange(View, nullptr)); if (Mapping) CloseHandle(std::exchange(Mapping, nullptr));
            if (Held != INVALID_HANDLE_VALUE) CloseHandle(std::exchange(Held, INVALID_HANDLE_VALUE)); };
        const auto Guard = qScopeGuard(Release);
        if (Scenario.endsWith("-locked") || Scenario == "mapped-target") {
            const auto Path = Scenario == "source-locked" ? path(Input) : Target;
            Held = CreateFileW(Wide(Path).c_str(), GENERIC_READ, FILE_SHARE_READ | (Scenario == "mapped-target" ? FILE_SHARE_DELETE : 0), nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(Held != INVALID_HANDLE_VALUE);
            if (Scenario == "mapped-target") {
                Mapping = CreateFileMappingW(Held, nullptr, PAGE_READONLY, 0, 0, nullptr); QVERIFY(Mapping);
                View = MapViewOfFile(Mapping, FILE_MAP_READ, 0, 0, 0); QVERIFY(View);
            }
        }
        if (Scenario.endsWith("-changed")) {
            QFile File(Scenario == "source-changed" ? path(Input) : Target);
            QVERIFY(File.open(QIODevice::Append)); QCOMPARE(File.write("x"), 1);
        }
        const auto Replaced = writer_->ReplaceByRename(Entry.Value(), To, {true, Existing.Value()->id_.revision_}, engine());
        Release();
        const auto Read = [](const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("<missing>"); };
        const auto Backups = QDir(Folder).entryList({".hc-backup-*"}, QDir::Files | QDir::Hidden | QDir::System);
        if (Scenario == "replace" || Scenario == "keeps-source-properties" || Scenario == "mapped-target") {
            QVERIFY2(Replaced.HasValue(), Replaced.HasValue() ? "" : Replaced.Failure().code_.c_str());
            QVERIFY(Replaced.Value().supported_);
            QVERIFY(!QFileInfo::exists(path(Input)));
            QVERIFY(Read(Target) == Content);
            QCOMPARE(FileIndex(Target), SourceIndex);
            QCOMPARE(Created(Target), SourceCreated);
            QCOMPARE(ModifiedMs(Target), SourceModified);
            if (Scenario == "keeps-source-properties") QCOMPARE(Read(Target + ":notes"), QByteArray("stream"));
            QCOMPARE(Backups.size(), qsizetype(Replaced.Value().cleanupErrors_.size()));
            if (!Backups.isEmpty()) {
                QCOMPARE(Read(QDir(Folder).filePath(Backups.front())), Previous);
                QVERIFY(Replaced.Value().cleanupErrors_.front().userAction_.ends_with(Backups.front().toStdString()));
                QCOMPARE(Replaced.Value().preservedArtifacts_.size(), std::size_t(1));
            }
            return;
        }
        // Nothing may change if the replacement does not happen.
        const bool Unsupported = Scenario == "hard-link" || Scenario == "readonly-target" || Scenario == "other-volume";
        QCOMPARE(Replaced.HasValue(), Unsupported);
        if (Unsupported) QVERIFY(!Replaced.Value().supported_);
        else QCOMPARE(Replaced.Failure().code_, std::string(Scenario.endsWith("-locked") ? "win32:32" : Scenario == "same-file" ? "destination-is-source" : "revision-changed"));
        QVERIFY(Backups.isEmpty());
        QCOMPARE(FileIndex(path(Input)), SourceIndex);
        QVERIFY(Read(path(Input)).startsWith(Content));
        if (Scenario != "hard-link" && Scenario != "same-file") QVERIFY(Read(Target).startsWith(Previous));
        if (Scenario == "readonly-target") SetFileAttributesW(Wide(Target).c_str(), FILE_ATTRIBUTE_NORMAL);
    }
    void smbRenamingMove_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"replace", "drive-to-share", "share-to-drive", "drive-to-share-folder", "drive-to-share-replace", "same-location"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void smbRenamingMove()
    {
        QFETCH(QString, Scenario);
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QTemporaryDir Remote(QDir(Share).filePath("hc-rename-move-XXXXXX")), Scratch;
        QVERIFY(Remote.isValid() && Scratch.isValid());
        const auto Folder = Remote.filePath("in/tree"), Input = Remote.filePath("in/file.bin"), Output = Remote.filePath("out/file.bin");
        QVERIFY(QDir().mkpath(Folder + "/deep") && QDir().mkpath(Remote.filePath("out")));
        const auto Content = Payload(3 * MiB, 78);
        const auto Put = [](const QString& Path, const QByteArray& Bytes) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size(); };
        QVERIFY(Put(Input, Content) && Put(Folder + "/one.bin", Content) && Put(Folder + "/deep/two.bin", "two"));
        const bool Replaces = Scenario.endsWith("replace"), Tree = Scenario.endsWith("folder"), Same = Scenario == "same-location";
        if (Replaces) QVERIFY(Put(Output, "previous"));
        QString Drive;
        const auto Unmap = qScopeGuard([&] { if (!Drive.isEmpty()) WNetCancelConnection2W(Drive.toStdWString().c_str(), 0, TRUE); });
        if (Scenario != "replace") {
            auto Root = QDir::toNativeSeparators(Remote.path()).toStdWString();
            const auto Drives = GetLogicalDrives();
            for (char Letter = 'Y'; Letter > 'F' && Drive.isEmpty(); --Letter) if (!(Drives & (1u << (Letter - 'A')))) Drive = QString(QChar(Letter)) + ':';
            auto Name = Drive.toStdWString();
            NETRESOURCEW Resource{}; Resource.dwType = RESOURCETYPE_DISK; Resource.lpRemoteName = Root.data(); Resource.lpLocalName = Name.data();
            const auto Mapped = WNetAddConnection2W(&Resource, nullptr, nullptr, CONNECT_TEMPORARY);
            if (Mapped != NO_ERROR) { Drive.clear(); QSKIP(qPrintable(QString("Cannot map a drive: %1").arg(Mapped))); }
        }
        // The answer about a drive letter is kept for a second.
        if (!Drive.isEmpty()) QTest::qWait(1100);
        const auto At = [&](bool Mapped, const QString& Name) {
            return Mapped ? Locator{LocatorKind::Local, (Drive + "\\" + QDir::toNativeSeparators(Name)).toStdString()}
                : Locator{LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath(Name)).toStdString()};
        };
        const auto From = At(!Drive.isEmpty() && Scenario != "share-to-drive", Tree ? "in/tree" : "in/file.bin");
        const auto Into = At(Scenario == "share-to-drive", Same ? "in" : "out");
        const auto Reader = MakeNativeReadProvider(From.kind_);
        auto Entry = Reader->Resolve(From, {}).get();
        QVERIFY2(Entry.HasValue(), Entry.HasValue() ? "" : Entry.Failure().code_.c_str());
        const auto Index = FileIndex(Input);
        FileOperationRequest Request; Request.operation_ = FileOperation::Move; Request.conflict_ = ConflictPolicy::Replace;
        Request.sources_ = {{Entry.Value(), Reader, MakeNativeWritableStorage(From.kind_, Reader)}};
        Request.destination_ = Into; Request.destinationWriter_ = MakeNativeWritableStorage(Into.kind_, MakeNativeReadProvider(Into.kind_));
        auto Context = engine(); Context.serverSideCopy_ = true;
        OperationMetrics::Instance().Reset(true);
        const auto Done = run(std::move(Request), Context);
        const auto Metrics = Counts(Scratch.path());
        QCOMPARE(Metrics.contains("native.begin-copy.total"), false);
        QCOMPARE(Metrics.contains("native.replace-by-rename"), Replaces);
        if (Same) {
            // Both paths name one file. Nothing may be copied, renamed or removed.
            QCOMPARE(Done.snapshot_.state_, JobState::Failed);
            QCOMPARE(Done.snapshot_.error_->code_, std::string("destination-inside-source"));
            QCOMPARE(FileIndex(Input), Index);
            return;
        }
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        const auto Read = [](const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("<missing>"); };
        if (Tree) {
            QVERIFY(!QFileInfo::exists(Folder));
            QVERIFY(Read(Remote.filePath("out/tree/one.bin")) == Content);
            QCOMPARE(Read(Remote.filePath("out/tree/deep/two.bin")), QByteArray("two"));
        } else {
            QVERIFY(!QFileInfo::exists(Input));
            QVERIFY(Read(Output) == Content);
            QCOMPARE(FileIndex(Output), Index);
        }
        QVERIFY(!StageArtifacts(Remote.path()));
    }
    void smbServerSideCopy_data()
    {
        QTest::addColumn<QString>("Scenario");
        QTest::addColumn<qint64>("Size");
        QTest::addColumn<bool>("OnServer");
        for (const auto Size : {qint64(0), qint64(1), qint64(64 * 1024 - 1)})
            QTest::newRow(qPrintable(QString("stream-%1").arg(Size))) << "size" << Size << false;
        for (const auto Size : {qint64(64 * 1024), MiB - 1, MiB, MiB + 1, 16 * MiB - 1, 16 * MiB, 16 * MiB + 1, 40 * MiB + 12345})
            QTest::newRow(qPrintable(QString("server-%1").arg(Size))) << "size" << Size << true;
        QTest::newRow("disabled") << "disabled" << 3 * MiB << false;
        QTest::newRow("other-server-name") << "other-server-name" << 3 * MiB << false;
        QTest::newRow("replace") << "replace" << 3 * MiB << true;
        QTest::newRow("previous-stage") << "previous-stage" << 3 * MiB << true;
        QTest::newRow("foreign-stage") << "foreign-stage" << 3 * MiB << true;
        QTest::newRow("streams") << "streams" << 3 * MiB << true;
        QTest::newRow("mapped-drive") << "mapped-drive" << 3 * MiB << true;
    }
    void smbServerSideCopy()
    {
        QFETCH(QString, Scenario);
        QFETCH(qint64, Size);
        QFETCH(bool, OnServer);
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QTemporaryDir Remote(QDir(Share).filePath("hc-server-copy-XXXXXX"));
        QTemporaryDir Scratch;
        QVERIFY(Remote.isValid() && Scratch.isValid());
        QVERIFY(QDir(Remote.path()).mkdir("in") && QDir(Remote.path()).mkdir("out"));
        const auto Content = Payload(Size, 74), Named = Payload(70000, 75);
        const auto Put = [](const QString& Path, const QByteArray& Bytes) {
            QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
        };
        const auto Input = Remote.filePath("in/file.bin"), Output = Remote.filePath("out/file.bin");
        QVERIFY(Put(Input, Content));
        if (Scenario == "streams") QVERIFY(Put(Input + ":notes", Named));
        if (Scenario == "replace") QVERIFY(Put(Output, "previous"));
        // It has no source in its name, so it can belong to a job which reconnects.
        const auto Stage = Remote.filePath("out/.hc-stage-{04FBF001-DCD1-4D99-8F0A-2471D5D2DC43}");
        const auto Foreign = Payload(2 * MiB + 3, 77);
        if (Scenario == "foreign-stage") {
            QVERIFY(Put(Stage, Foreign));
            QVERIFY(SetFileAttributesW(Wide(Stage).c_str(), FILE_ATTRIBUTE_TEMPORARY));
            // Samba can accept the attribute without storing it.
            if (!(GetFileAttributesW(Wide(Stage).c_str()) & FILE_ATTRIBUTE_TEMPORARY)) QSKIP("The share does not store the temporary attribute");
        }
        {
            const HANDLE File = CreateFileW(Wide(Input).c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(File != INVALID_HANDLE_VALUE);
            const auto Value = Time(1500000000000LL);
            const bool Set = SetFileTime(File, nullptr, nullptr, &Value); CloseHandle(File); QVERIFY(Set);
        }
        std::uint64_t Previous = 0;
        if (Scenario == "previous-stage") {
            QCOMPARE(QProcess::execute(QCoreApplication::applicationFilePath(), {"--write-unfinished-stage", Input, Output}), 0);
            const auto Stages = QDir(Remote.filePath("out")).entryList({".hc-stage-*"}, QDir::Files | QDir::Hidden | QDir::System);
            QCOMPARE(Stages.size(), 1); Previous = FileIndex(Remote.filePath("out/" + Stages.front())); QVERIFY(Previous);
        }
        auto Source = QDir::toNativeSeparators(Input), Target = QDir::toNativeSeparators(Remote.filePath("out"));
        auto Kind = LocatorKind::Smb;
        if (Scenario == "other-server-name") {
            const auto Server = Target.section('\\', 2, 2);
            if (Server.compare("localhost", Qt::CaseInsensitive)) QSKIP("Requires a loopback share");
            Target.replace(2, Server.size(), "127.0.0.1");
        }
        QString Drive;
        const auto Unmap = qScopeGuard([&] { if (!Drive.isEmpty()) WNetCancelConnection2W(Drive.toStdWString().c_str(), 0, TRUE); });
        if (Scenario == "mapped-drive") {
            auto Root = QDir::toNativeSeparators(Remote.path()).toStdWString();
            const auto Drives = GetLogicalDrives();
            for (char Letter = 'Z'; Letter > 'F' && Drive.isEmpty(); --Letter) if (!(Drives & (1u << (Letter - 'A')))) Drive = QString(QChar(Letter)) + ':';
            auto Name = Drive.toStdWString();
            NETRESOURCEW Resource{}; Resource.dwType = RESOURCETYPE_DISK; Resource.lpRemoteName = Root.data(); Resource.lpLocalName = Name.data();
            const auto Mapped = WNetAddConnection2W(&Resource, nullptr, nullptr, CONNECT_TEMPORARY);
            if (Mapped != NO_ERROR) { Drive.clear(); QSKIP(qPrintable(QString("Cannot map a drive: %1").arg(Mapped))); }
            Source = Drive + "\\in\\file.bin"; Target = Drive + "\\out"; Kind = LocatorKind::Local;
        }
        const auto Reader = MakeNativeReadProvider(Kind);
        const auto Writer = MakeNativeWritableStorage(Kind, Reader);
        auto Entry = Reader->Resolve({Kind, Source.toStdString()}, {}).get();
        QVERIFY2(Entry.HasValue(), Entry.HasValue() ? "" : Entry.Failure().code_.c_str());
        FileOperationRequest Request;
        Request.sources_ = {{Entry.Value(), Reader, Writer}};
        Request.destination_ = {Kind, Target.toStdString()}; Request.destinationWriter_ = Writer;
        Request.conflict_ = ConflictPolicy::Replace;
        Request.copyOptions_.streams_ = Scenario == "streams";
        auto Context = engine(); Context.serverSideCopy_ = Scenario != "disabled";
        OperationMetrics::Instance().Reset(true);
        const auto Done = run(std::move(Request), Context);
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        const auto Metrics = Counts(Scratch.path());
        const auto Count = [&](const char* Name) { const auto Found = Metrics.find(Name); return Found == Metrics.end() ? 0.0 : Found->second; };
        QCOMPARE(Count("native.append-from-server") > 0, OnServer || Scenario == "other-server-name");
        QCOMPARE(Count("native.server-copy.key") > 0, OnServer || Scenario == "other-server-name");
        QCOMPARE(Count("native.read.io") > 0, !OnServer && Size > 0);
        QFile Copied(Output); QVERIFY(Copied.open(QIODevice::ReadOnly));
        QVERIFY(Copied.readAll() == Content);
        QCOMPARE(ModifiedMs(Output), 1500000000000LL);
        QCOMPARE(Attributes(Output), Attributes(Input));
        QCOMPARE(Done.snapshot_.progress_.bytesDone_, std::uint64_t(Size + (Scenario == "streams" ? Named.size() : 0)));
        if (Scenario == "streams") { QFile Stream(Output + ":notes"); QVERIFY(Stream.open(QIODevice::ReadOnly)); QVERIFY(Stream.readAll() == Named); }
        if (Previous) QCOMPARE(FileIndex(Output), Previous);
        if (Scenario == "foreign-stage") {
            QFile Kept(Stage); QVERIFY(Kept.open(QIODevice::ReadOnly)); QVERIFY(Kept.readAll() == Foreign);
            Kept.close(); QVERIFY(Kept.remove());
        }
        QVERIFY(!StageArtifacts(Remote.path()));
    }
    void smbConcurrentStreams_data()
    {
        QTest::addColumn<bool>("Limited");
        QTest::newRow("concurrent") << false;
        QTest::newRow("byte-limit") << true;
    }
    // The setting for named streams is on in a new installation. Files on a
    // server still overlap, and every stream arrives with its file.
    void smbConcurrentStreams()
    {
        QFETCH(bool, Limited);
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QTemporaryDir Remote(QDir(Share).filePath("hc-streams-XXXXXX")); QVERIFY(Remote.isValid());
        QVERIFY(QDir(Remote.path()).mkpath("in") && QDir(Remote.path()).mkdir("out"));
        const auto Put = [](const QString& Path, const QByteArray& Bytes) {
            QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
        };
        const auto Get = [](const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("missing"); };
        const auto Name = [](int Index) { return QString("file-%1.bin").arg(Index, 2, 10, QChar('0')); };
        std::uint64_t Total = 0;
        for (int Index = 0; Index < 24; ++Index) {
            const auto Path = Remote.filePath("in/" + Name(Index)); const auto Bytes = Payload(30000 + Index * 90000, Index);
            QVERIFY(Put(Path, Bytes)); Total += Bytes.size();
            // No stream, one, or two in turn.
            if (Index % 3) { QVERIFY(Put(Path + ":notes", Payload(500 + Index, 100 + Index))); Total += 500 + Index; }
            if (Index % 3 == 2) { QVERIFY(Put(Path + ":more", Payload(70000, 200 + Index))); Total += 70000; }
        }
        const auto Reader = MakeNativeReadProvider(LocatorKind::Smb); const auto Writer = MakeNativeWritableStorage(LocatorKind::Smb, Reader);
        auto Entry = Reader->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath("in")).toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Entry.Value(), Reader, Writer}};
        Request.destination_ = {LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath("out")).toStdString()}; Request.destinationWriter_ = Writer;
        Request.copyOptions_.streams_ = true; if (Limited) Request.maxBytes_ = Total;
        auto Context = engine(); Context.serverSideCopy_ = true; Context.fileCopyWorkers_ = 0;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context); QVERIFY(Job.HasValue());
        std::uint32_t Active = 0; QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 60000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue()) Active = (std::max)(Active, State.Value().progress_.activeFiles_);
            QTest::qWait(1);
        }
        QVERIFY(Timer.elapsed() < 60000);
        const auto Done = Job.Value().completion_.get();
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        QVERIFY2(Limited ? Active <= 1 : Active > 2, qPrintable(QString::number(Active)));
        QCOMPARE(Done.snapshot_.progress_.bytesDone_, Total);
        for (int Index = 0; Index < 24; ++Index) {
            const auto Path = Remote.filePath("out/in/" + Name(Index));
            QVERIFY(Get(Path) == Payload(30000 + Index * 90000, Index));
            QVERIFY(Get(Path + ":notes") == (Index % 3 ? Payload(500 + Index, 100 + Index) : QByteArray("missing")));
            QVERIFY(Get(Path + ":more") == (Index % 3 == 2 ? Payload(70000, 200 + Index) : QByteArray("missing")));
        }
        QVERIFY(!StageArtifacts(Remote.path()));
    }
    void smbWriteRetriesCurrentChunk()
    {
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
        if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QTemporaryDir Target(QDir(Share).filePath("hc-write-retry-XXXXXX"));
        QVERIFY(Target.isValid());
        class InterruptedWriter final : public IWritableStorage {
        public:
            std::shared_ptr<IWritableStorage> inner_ = MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb));
            int stages_ = 0, appends_ = 0;
            ProviderId Id() const override { return inner_->Id(); }
            Result<SupportDecision> Supports(Mutation Change, Locator At, OperationContext C) override { return inner_->Supports(Change, At, C); }
            Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext C) override { return inner_->Inspect(At, C); }
            Result<Unit> MakeDirectory(Locator At, OperationContext C) override { return inner_->MakeDirectory(At, C); }
            Result<Unit> Remove(EntrySnapshot Entry, OperationContext C) override { return inner_->Remove(Entry, C); }
            Result<Unit> Rename(EntrySnapshot Entry, Locator At, OperationContext C) override { return inner_->Rename(Entry, At, C); }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext C) override {
                class InterruptedSession final : public IWriteSession {
                public:
                    InterruptedSession(std::unique_ptr<IWriteSession> Inner, int& Appends) : inner_(std::move(Inner)), appends_(Appends) {}
                    Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext C) override {
                        ++appends_;
                        if (appends_ >= 2 && appends_ <= 5) return Error{ErrorCategory::Unavailable, "win32:121", {"smb"}};
                        return inner_->Append(Bytes, C);
                    }
                    Result<Unit> SetMetadata(FileMetadata M, OperationContext C) override { return inner_->SetMetadata(M, C); }
                    Result<WriteReceipt> Commit(OperationContext C) override { return inner_->Commit(C); }
                    Result<Unit> Abort() override { return inner_->Abort(); }
                private:
                    std::unique_ptr<IWriteSession> inner_;
                    int& appends_;
                };
                ++stages_;
                auto Started = inner_->BeginWrite(At, Expected, C);
                if (!Started.HasValue()) return Started.Failure();
                std::unique_ptr<IWriteSession> Session = std::make_unique<InterruptedSession>(std::move(Started.Value()), appends_);
                return Session;
            }
        };
        const auto Writer = std::make_shared<InterruptedWriter>();
        const auto Content = Payload(2 * MiB + 17, 72);
        QVERIFY(write("retry-upload/source.bin", Content));
        auto Request = request(FileOperation::Copy, "retry-upload/source.bin", "");
        Request.destination_ = {LocatorKind::Smb, QDir::toNativeSeparators(Target.path()).toStdString()};
        Request.destinationWriter_ = Writer;
        auto Context = engine(); Context.providerInteractions_ = true;
        int Questions = 0;
        const auto Done = run(std::move(Request), Context, [&](const InteractionRequest& Query) {
            ++Questions;
            return Query.reason_ == "network-disconnected:win32:121" && Questions == 1 ? InteractionChoice::Retry : InteractionChoice::Cancel;
        });
        QCOMPARE(Questions, 1);
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        QCOMPARE(Writer->stages_, 1);
        QCOMPARE(Writer->appends_, 7);
        QFile Output(Target.filePath("source.bin"));
        QVERIFY(Output.open(QIODevice::ReadOnly));
        QCOMPARE(Output.readAll(), Content);
        QCOMPARE(Done.snapshot_.progress_.bytesDone_, uint64_t(Content.size()));
        QVERIFY(!StageArtifacts(Target.path()));
    }
    void smbShareDisconnect_data()
    {
        QTest::addColumn<bool>("Upload");
        QTest::addColumn<bool>("DuringStream");
        QTest::addColumn<bool>("BetweenShares");
        QTest::newRow("upload") << true << false << false;
        QTest::newRow("download") << false << false << false;
        QTest::newRow("upload-stream") << true << true << false;
        QTest::newRow("download-stream") << false << true << false;
        QTest::newRow("copy-between-shares") << true << false << true;
    }
    void smbShareDisconnect()
    {
        if (!qEnvironmentVariableIsSet("HC_TEST_LOOPBACK_SMB")) QSKIP("Requires administrative loopback SMB fixtures");
        QFETCH(bool, Upload);
        QFETCH(bool, DuringStream);
        QFETCH(bool, BetweenShares);
        QTemporaryDir Shared, Local;
        QVERIFY(Shared.isValid() && Local.isValid());
        const auto Name = "hc-retry-" + QUuid::createUuid().toString(QUuid::Id128);
        const auto Publish = [&] { return QProcess::execute("net.exe", {"share", Name + "=" + QDir::toNativeSeparators(Shared.path()),
            "/GRANT:" + qEnvironmentVariable("USERNAME") + ",FULL"}); };
        const auto Disconnect = [&] { return QProcess::execute("net.exe", {"share", Name, "/delete", "/y"}); };
        QCOMPARE(Publish(), 0);
        const auto Cleanup = qScopeGuard([&] { Disconnect(); });
        const auto Input = (Upload ? Local : Shared).filePath("sample.bin");
        const auto Content = Payload(3 * MiB, 33);
        QFile Source(Input);
        QVERIFY(Source.open(QIODevice::WriteOnly)); QCOMPARE(Source.write(Content), Content.size()); Source.close();
        const auto Named = Payload(2 * MiB, 91);
        QFile Stream(Input + ":notes");
        QVERIFY(Stream.open(QIODevice::WriteOnly)); QCOMPARE(Stream.write(Named), Named.size()); Stream.close();
        auto Remote = MakeNativeReadProvider(LocatorKind::Smb);
        auto RemoteWriter = MakeNativeWritableStorage(LocatorKind::Smb, Remote);
        const QString UNC = QStringLiteral("\\\\localhost\\") + Name;
        const auto LocalInput = QDir::toNativeSeparators(Input);
        Locator From{LocatorKind::Local, LocalInput.toStdString()};
        if (BetweenShares) From = {LocatorKind::Smb, (QStringLiteral("\\\\localhost\\") + LocalInput.left(1) + '$' + LocalInput.mid(2)).toStdString()};
        else if (!Upload) From = {LocatorKind::Smb, (UNC + "\\sample.bin").toStdString()};
        const auto Reader = From.kind_ == LocatorKind::Local ? reader_ : Remote;
        auto Entry = Reader->Resolve(From, {}).get();
        QVERIFY(Entry.HasValue());
        FileOperationRequest Request;
        Request.operation_ = BetweenShares ? FileOperation::Copy : FileOperation::Move;
        Request.sources_ = {{Entry.Value(), Reader, From.kind_ == LocatorKind::Local ? writer_ : RemoteWriter}};
        Request.destination_ = Upload ? Locator{LocatorKind::Smb, UNC.toStdString()} : Locator{LocatorKind::Local, QDir::toNativeSeparators(Local.path()).toStdString()};
        Request.destinationWriter_ = Upload ? RemoteWriter : target_;
        Request.bytesPerSecondLimit_ = MiB;
        Request.copyOptions_.verify_ = true; Request.copyOptions_.streams_ = true;
        auto Context = engine(); Context.providerInteractions_ = true;
        OperationMetrics::Instance().Reset(true);
        int Down = -1, Up = -1;
        std::uint64_t Confirmed = 0, AtPrompt = 0;
        QStringList Reasons;
        const auto Done = run(std::move(Request), Context, [&](const InteractionRequest& Query) {
            Reasons.append(QString::fromStdString(Query.reason_));
            if (Reasons.size() > 6 || !Query.reason_.starts_with("network-disconnected:")) return InteractionChoice::Cancel;
            if (Up == -1) Up = Publish();
            else QTest::qWait(1000); // The redirector may still cache the missing share.
            return Up == 0 ? InteractionChoice::Retry : InteractionChoice::Cancel;
        }, [&](const JobSnapshot& State) {
            const auto Cutoff = (DuringStream ? Content.size() : 0) + MiB / 2;
            if (Down == -1 && State.progress_.bytesDone_ >= std::uint64_t(Cutoff)) {
                Confirmed = State.progress_.bytesDone_; Down = Disconnect();
            }
            if (State.interaction_) AtPrompt = State.progress_.bytesDone_;
        });
        QCOMPARE(Down, 0);
        const auto Detail = Reasons.join(", ") + " / " + (Done.snapshot_.error_ ? QString::fromStdString(Done.snapshot_.error_->code_) : QString{});
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, qPrintable(Detail));
        QCOMPARE(Up, 0); QVERIFY(AtPrompt >= Confirmed && Confirmed > 0);
        QCOMPARE(QFileInfo::exists(Input), BetweenShares);
        QFile Output((Upload ? Shared : Local).filePath("sample.bin")); QVERIFY(Output.open(QIODevice::ReadOnly));
        QCOMPARE(Output.readAll(), Content);
        QFile CopiedStream(Output.fileName() + ":notes"); QVERIFY(CopiedStream.open(QIODevice::ReadOnly));
        QCOMPARE(CopiedStream.readAll(), Named);
        QCOMPARE(Done.snapshot_.progress_.bytesDone_, std::uint64_t(Content.size() + Named.size()));
        const auto MetricsPath = Local.filePath("metrics.json");
        QVERIFY(OperationMetrics::Instance().Save(MetricsPath, 1));
        QFile Metrics(MetricsPath); QVERIFY(Metrics.open(QIODevice::ReadOnly));
        const auto Writes = QJsonDocument::fromJson(Metrics.readAll()).object()["metrics"].toObject()["native.append"].toObject();
        QCOMPARE(Writes["bytes"].toInteger(), Content.size());
        QVERIFY(!StageArtifacts((Upload ? Shared : Local).path()));
    }
    void resumesStageFromPreviousProcess_data()
    {
        QTest::addColumn<QString>("Scenario");
        for (const char* Name : {"legacy-copy", "legacy-move", "complete", "wrong-content", "locked", "streams", "process-exit", "attribute-lost", "smb-move"})
            QTest::newRow(Name) << QString::fromLatin1(Name);
    }
    void resumesStageFromPreviousProcess()
    {
        QFETCH(QString, Scenario);
        const auto Base = "resume-stage/" + Scenario;
        const auto Input = Base + "/source/긴 이름.bin";
        const auto Output = Base + "/target/긴 이름.bin";
        const auto Target = Base + "/target";
        auto Stage = Target + "/.hc-stage-{04FBF001-DCD1-4D99-8F0A-2471D5D2DC42}";
        const auto Bytes = Payload(4 * MiB + 17, 71);
        auto Prefix = Scenario == "complete" ? Bytes : Bytes.first(2 * MiB + 3);
        if (Scenario == "wrong-content") Prefix[MiB + 23] = ~Prefix[MiB + 23];
        QVERIFY(QDir().mkpath(path(Target)));
        QVERIFY(write(Input, Bytes));

        if (Scenario == "process-exit" || Scenario == "attribute-lost") {
            QProcess Worker;
            Worker.start(QCoreApplication::applicationFilePath(),
                {"--write-unfinished-stage", path(Input), path(Output)});
            QVERIFY(Worker.waitForFinished(15000));
            QCOMPARE(Worker.exitCode(), 0);
            const auto Stages = QDir(path(Target)).entryList({".hc-stage-*"}, QDir::Files);
            QCOMPARE(Stages.size(), 1);
            Stage = Target + "/" + Stages.front();
            QVERIFY(Stages.front().size() > sizeof(".hc-stage-{04FBF001-DCD1-4D99-8F0A-2471D5D2DC42}") - 1);
            QCOMPARE(QFileInfo(path(Stage)).size(), qint64(MiB));
            // Like a server which does not store it. The name still has the tag.
            if (Scenario == "attribute-lost") QVERIFY(SetFileAttributesW(Wide(path(Stage)).c_str(), FILE_ATTRIBUTE_NORMAL));
        } else {
            QVERIFY(write(Stage, Prefix, FILE_ATTRIBUTE_TEMPORARY));
        }
        if (Scenario == "streams") {
            const auto Stream = CreateFileW(Wide(path(Stage) + ":old").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            QVERIFY(Stream != INVALID_HANDLE_VALUE);
            CloseHandle(Stream);
        }
        const auto OriginalIndex = FileIndex(path(Stage));
        QVERIFY(OriginalIndex);
        HANDLE Live = INVALID_HANDLE_VALUE;
        if (Scenario == "locked") {
            Live = CreateFileW(Wide(path(Stage)).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(Live != INVALID_HANDLE_VALUE);
        }
        const auto Unlock = qScopeGuard([&] { if (Live != INVALID_HANDLE_VALUE) CloseHandle(Live); });
        const bool Move = Scenario == "legacy-move" || Scenario == "smb-move";
        auto Request = request(Move ? FileOperation::Move : FileOperation::Copy, Input, Target);
        Request.copyOptions_.verify_ = Scenario != "legacy-copy" && Scenario != "process-exit";
        std::unique_ptr<QTemporaryDir> Remote;
        QString RemoteInput;
        if (Scenario == "smb-move") {
            const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT");
            if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
            Remote = std::make_unique<QTemporaryDir>(QDir(Share).filePath("hc-restart-XXXXXX"));
            QVERIFY(Remote->isValid());
            RemoteInput = Remote->filePath("긴 이름.bin");
            QVERIFY(QFile::copy(path(Input), RemoteInput));
            auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
            auto Entry = Reader->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(RemoteInput).toStdString()}, {}).get();
            QVERIFY(Entry.HasValue());
            Request.sources_ = {{Entry.Value(), Reader, MakeNativeWritableStorage(LocatorKind::Smb, Reader)}};
        }
        const auto Done = run(std::move(Request), engine());
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "incomplete");
        const bool Reused = Scenario != "wrong-content" && Scenario != "locked" && Scenario != "streams";
        QCOMPARE(FileIndex(path(Output)) == OriginalIndex, Reused);
        QCOMPARE(QFileInfo::exists(path(Stage)), !Reused);
        QFile Final(path(Output));
        QVERIFY(Final.open(QIODevice::ReadOnly));
        QCOMPARE(Final.readAll(), Bytes);
        QCOMPARE(QFileInfo::exists(Scenario == "smb-move" ? RemoteInput : path(Input)), !Move);
    }
    void copyFile2FileOnlyDestination_data()
    {
        QTest::addColumn<bool>("Cancel");
        QTest::newRow("copy-readonly") << false;
        QTest::newRow("cancel-copy") << true;
    }
    void copyFile2FileOnlyDestination()
    {
        QFETCH(bool, Cancel);
        QTemporaryDir Target;
        QVERIFY(Target.isValid());
        auto TargetPath = Wide(Target.path());
        PACL Original = nullptr;
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QCOMPARE(GetNamedSecurityInfoW(TargetPath.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            nullptr, nullptr, &Original, nullptr, &Descriptor), DWORD(ERROR_SUCCESS));
        const auto FreeDescriptor = qScopeGuard([&] { LocalFree(Descriptor); });
        BYTE Everyone[SECURITY_MAX_SID_SIZE]{};
        DWORD SidBytes = sizeof(Everyone);
        QVERIFY(CreateWellKnownSid(WinWorldSid, nullptr, Everyone, &SidBytes));
        EXPLICIT_ACCESSW Deny{};
        Deny.grfAccessPermissions = FILE_ADD_SUBDIRECTORY;
        Deny.grfAccessMode = DENY_ACCESS;
        BuildTrusteeWithSidW(&Deny.Trustee, Everyone);
        PACL Restricted = nullptr;
        QCOMPARE(SetEntriesInAclW(1, &Deny, Original, &Restricted), DWORD(ERROR_SUCCESS));
        const auto FreeAcl = qScopeGuard([&] { LocalFree(Restricted); });
        const auto SetAcl = [&](PACL Acl) {
            return SetNamedSecurityInfoW(TargetPath.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, Acl, nullptr);
        };
        QCOMPARE(SetAcl(Restricted), DWORD(ERROR_SUCCESS));
        const auto Restore = qScopeGuard([&] { SetAcl(Original); ClearReadOnly(Target.path()); });
        const auto CreatedDirectory = CreateDirectoryW(Wide(Target.filePath("forbidden")).c_str(), nullptr);
        const auto DirectoryError = GetLastError();
        QVERIFY(!CreatedDirectory);
        QCOMPARE(DirectoryError, DWORD(ERROR_ACCESS_DENIED));

        const auto Source = Cancel ? "direct-stage/source/cancel.bin" : "direct-stage/source/readonly.bin";
        const auto Bytes = Payload(4 * MiB + 1, 20);
        const DWORD SourceAttributes = Cancel ? FILE_ATTRIBUTE_NORMAL : FILE_ATTRIBUTE_READONLY;
        constexpr qint64 Modified = 1500000000000LL;
        QVERIFY(write(Source, Bytes, SourceAttributes, Modified));
        const auto ClearSource = qScopeGuard([&] { SetFileAttributesW(Wide(path(Source)).c_str(), FILE_ATTRIBUTE_NORMAL); });
        const auto Final = Target.filePath(QFileInfo(path(Source)).fileName());
        auto Request = request(FileOperation::Copy, Source, "");
        Request.destination_ = {LocatorKind::Local, Target.path().toStdString()};
        Request.copyOptions_.metadata_ = true;
        auto Context = engine();
        std::stop_source Stop;
        Context.stopToken_ = Stop.get_token();
        std::atomic<bool> SawStage = false;
        Context.progress_ = [&](std::uint64_t) {
            const auto Items = QDir(Target.path()).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
            SawStage = Items.size() == 1 && Items.front().isFile() && Items.front().fileName().startsWith(".hc-stage-");
            if (Cancel) Stop.request_stop();
        };
        const auto Result = run(std::move(Request), Context);
        QVERIFY2(Result.snapshot_.state_ == (Cancel ? JobState::Cancelled : JobState::Completed),
            Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "incomplete");
        QVERIFY(SawStage.load());
        QVERIFY(QFileInfo::exists(path(Source)));
        QVERIFY(!StageArtifacts(Target.path()));
        if (Cancel) { QVERIFY(!QFileInfo::exists(Final)); return; }
        QFile Output(Final);
        QVERIFY(Output.open(QIODevice::ReadOnly));
        QCOMPARE(Output.readAll(), Bytes);
        QCOMPARE(ModifiedMs(Final), Modified);
        QVERIFY(Attributes(Final) & FILE_ATTRIBUTE_READONLY);
    }
    void moveMixedSelectionToParent_data()
    {
        QTest::addColumn<bool>("useSmb");
        QTest::newRow("local") << false;
        if (qEnvironmentVariableIsSet("HC_TEST_LOOPBACK_SMB")) QTest::newRow("loopback-smb") << true;
    }
    void moveMixedSelectionToParent()
    {
        QFETCH(bool, useSmb);
        const QString Base = useSmb ? QStringLiteral("parent-smb") : QStringLiteral("parent-local");
        buildTree(Base + "/current/folder");
        QVERIFY(write(Base + "/current/file.txt", "selected"));
        const auto Expected = Snapshot(path(Base + "/current/folder"));
        const auto Kind = useSmb ? LocatorKind::Smb : LocatorKind::Local;
        const auto Reader = MakeNativeReadProvider(Kind);
        const auto Writer = MakeNativeWritableStorage(Kind, Reader);
        const auto Location = [&](const QString& Name) {
            auto Path = QDir::toNativeSeparators(path(Name));
            if (useSmb) Path = QStringLiteral("\\\\localhost\\") + Path.left(1) + '$' + Path.mid(2);
            return Locator{Kind, Path.toStdString()};
        };
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Move;
        Request.destination_ = Location(Base);
        Request.destinationWriter_ = Writer;
        Request.fileLockInteractions_ = true;
        for (const auto Name : {Base + "/current/folder", Base + "/current/file.txt"}) {
            auto Entry = Reader->Resolve(Location(Name), {}).get();
            QVERIFY(Entry.HasValue());
            Request.sources_.push_back({Entry.Value(), Reader, Writer});
        }
        Request.copyOptions_.streams_ = true;
        Request.calculateSizeBefore_ = true;
        OperationMetrics::Instance().Reset(true);
        const auto Result = run(std::move(Request), engine());
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QCOMPARE(Result.snapshot_.completedItems_, 2u);
        QCOMPARE(Counts(path(Base))["native.inspect"], 4.0);
        QCOMPARE(Snapshot(path(Base + "/folder")), Expected);
        QVERIFY(QFileInfo::exists(path(Base + "/file.txt")));
        QVERIFY(QDir(path(Base + "/current")).isEmpty());
    }
    void streamsNestedCopyAcrossPages()
    {
        buildTree("paged/source");
        QVERIFY(QDir().mkpath(path("paged/to")));
        auto Request = request(FileOperation::Copy, "paged/source", "paged/to");
        Request.calculateSizeBefore_ = false;
        auto Context = engine(1);
        Context.maxPageItems_ = 4;
        Context.fileCopyWorkers_ = 4;
        const auto Result = run(std::move(Request), Context);
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QCOMPARE(Result.snapshot_.failedItems_, std::uint64_t(0));
        QCOMPARE(Snapshot(path("paged/to/source")), Snapshot(path("paged/source")));
        ClearReadOnly(path("paged"));
    }
    void copiesFolderLikeItemPath()
    {
        // The engine and the per-item path produce the same tree and ledger.
        buildTree("copy/source");
        QVERIFY(QDir().mkpath(path("copy/engine"))); QVERIFY(QDir().mkpath(path("copy/items")));
        OperationMetrics::Instance().Reset(true);
        const auto Engine = run(request(FileOperation::Copy, "copy/source", "copy/engine"), engine());
        const auto Metrics = Counts(path("copy"));
        QVERIFY2(Engine.snapshot_.state_ == JobState::Completed, Engine.snapshot_.error_ ? Engine.snapshot_.error_->code_.c_str() : "copy");
        QVERIFY2(Metrics.contains("transfer.folder") && Metrics.at("transfer.folder") > 0, "the folder engine did not run");
        const auto Items = run(request(FileOperation::Copy, "copy/source", "copy/items"), engine(1));
        QCOMPARE(Items.snapshot_.state_, JobState::Completed);
        QCOMPARE(Engine.snapshot_.completedItems_, Items.snapshot_.completedItems_);
        QCOMPARE(Engine.snapshot_.failedItems_, std::uint64_t(0));
        const auto Source = Snapshot(path("copy/source"));
        QCOMPARE(Snapshot(path("copy/engine/source")), Source);
        QCOMPARE(Snapshot(path("copy/items/source")), Source);
        QCOMPARE(Folders(path("copy/engine/source")), Folders(path("copy/source")));
        QVERIFY(!StageArtifacts(path("copy/engine")));
        for (const auto& Name : {"hidden.txt", "readonly.txt", "large.bin", "f1/small-1.txt"}) {
            const auto From = path(QStringLiteral("copy/source/%1").arg(Name)), To = path(QStringLiteral("copy/engine/source/%1").arg(Name));
            QCOMPARE(ModifiedMs(To), ModifiedMs(From));
            constexpr DWORD Kept = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM;
            QCOMPARE(Attributes(To) & Kept, Attributes(From) & Kept);
        }
    }
    void engineMovesAndRemovesSources()
    {
        // Cross-volume moves use Move mode; the engine itself is volume agnostic.
        buildTree("move/source");
        const auto Expected = Snapshot(path("move/source"));
        auto Root = reader_->Resolve(at("move/source"), {}).get(); QVERIFY(Root.HasValue());
        TreeTransferOptions Options; Options.mode_ = TreeTransferMode::Move; Options.workers_ = 4; Options.allowReadOnly_ = true; Options.countFirst_ = true;
        QVERIFY(QDir().mkpath(path("move/target")));
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), at("move/target/source"), Options, {});
        QVERIFY2(Transfer.HasValue(), Transfer.HasValue() ? "" : Transfer.Failure().code_.c_str());
        std::vector<TreeTransferEntry> Done;
        auto Last = drain(*Transfer.Value(), Done); QVERIFY(Last.HasValue());
        QVERIFY(Last.Value().deferred_.empty()); QVERIFY(Last.Value().remaining_.empty());
        QCOMPARE(Snapshot(path("move/target/source")), Expected);
        QVERIFY(!QFileInfo::exists(path("move/source")));
        // Every moved file and folder is reported once, the root last.
        QCOMPARE(qsizetype(Done.size()), qsizetype(Expected.size() + Folders(path("move/target/source")).size() + 1));
        QCOMPARE(Done.back().entry_.locator_, at("move/source"));
    }
    void moveKeepsLockedFileForItemPath()
    {
        QVERIFY(write("locked/source/a/kept.txt", "kept"));
        QVERIFY(write("locked/source/a/moved.txt", "moved"));
        QVERIFY(write("locked/source/b/moved.txt", "moved"));
        // No sharing: neither copy nor removal can open it.
        const HANDLE Lock = CreateFileW(Wide(path("locked/source/a/kept.txt")).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Lock != INVALID_HANDLE_VALUE);
        const auto Release = qScopeGuard([&] { CloseHandle(Lock); });
        auto Root = reader_->Resolve(at("locked/source"), {}).get(); QVERIFY(Root.HasValue());
        TreeTransferOptions Options; Options.mode_ = TreeTransferMode::Move; Options.workers_ = 2;
        QVERIFY(QDir().mkpath(path("locked/target")));
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), at("locked/target/source"), Options, {});
        QVERIFY(Transfer.HasValue());
        std::vector<TreeTransferEntry> Done;
        auto Last = drain(*Transfer.Value(), Done); QVERIFY(Last.HasValue());
        QCOMPARE(Last.Value().deferred_.size(), std::size_t(1));
        QCOMPARE(Last.Value().deferred_.front().entry_.locator_, at("locked/source/a/kept.txt"));
        QCOMPARE(Last.Value().deferred_.front().destination_, at("locked/target/source/a/kept.txt"));
        // Its folders stay, ancestors first and with revisions for verified removal.
        QCOMPARE(Last.Value().remaining_.size(), std::size_t(2));
        QCOMPARE(Last.Value().remaining_[0].entry_.locator_, at("locked/source"));
        QCOMPARE(Last.Value().remaining_[1].entry_.locator_, at("locked/source/a"));
        for (const auto& Kept : Last.Value().remaining_) QVERIFY(Kept.entry_.id_.revision_);
        QVERIFY(QFileInfo::exists(path("locked/source/a/kept.txt")));
        QVERIFY(!QFileInfo::exists(path("locked/target/source/a/kept.txt")));
        QVERIFY(!QFileInfo::exists(path("locked/source/b")));
        QVERIFY(QFileInfo::exists(path("locked/target/source/b/moved.txt")));
        QVERIFY(QFileInfo::exists(path("locked/target/source/a/moved.txt")));
    }
    void moveJobFinishesDeferredEntries()
    {
        // The coordinator moves what the engine returned and removes the kept
        // folders. On one volume an existing destination folder selects Merge;
        // a readonly file there needs the user's answer, a renamed folder not.
        QVERIFY(write("deferred/source/readonly.txt", "readonly", FILE_ATTRIBUTE_READONLY));
        QVERIFY(write("deferred/source/x/plain.txt", "plain"));
        QVERIFY(write("deferred/source/y.txt", "y"));
        QVERIFY(QDir().mkpath(path("deferred/target/source")));
        auto Request = request(FileOperation::Move, "deferred/source", "deferred/target");
        Request.readOnly_ = ReadOnlyPolicy::Ask;
        int Questions = 0;
        const auto Result = run(std::move(Request), engine(), [&](const InteractionRequest& Query) {
            ++Questions; return Query.kind_ == InteractionKind::ReadOnlyRemoval ? InteractionChoice::Confirm : InteractionChoice::Cancel;
        });
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "move");
        QCOMPARE(Questions, 1);
        QVERIFY(!QFileInfo::exists(path("deferred/source")));
        QCOMPARE(Snapshot(path("deferred/target/source")).size(), std::size_t(3));
        ClearReadOnly(path("deferred/target"));
    }
    void mergeSkipsConflictsAndKeepsTheirFolders()
    {
        QVERIFY(write("merge/source/a/new.txt", "new"));
        QVERIFY(write("merge/source/a/clash.txt", "incoming"));
        QVERIFY(write("merge/source/b/sub/file.txt", "file"));
        QVERIFY(write("merge/source/top.txt", "top"));
        QVERIFY(write("merge/target/source/a/clash.txt", "existing"));
        QVERIFY(QDir().mkpath(path("merge/target/source/b")));
        auto Request = request(FileOperation::Move, "merge/source", "merge/target");
        Request.conflict_ = ConflictPolicy::Skip;
        OperationMetrics::Instance().Reset(true);
        const auto Result = run(std::move(Request), engine());
        const auto Metrics = Counts(path("merge"));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "merge");
        QVERIFY2(Metrics.contains("transfer.merge-folder"), "the merge engine did not run");
        // The skipped file and the two source folders that keep it.
        QCOMPARE(Result.snapshot_.skippedItems_, std::uint64_t(3));
        QFile Existing(path("merge/target/source/a/clash.txt")); QVERIFY(Existing.open(QIODevice::ReadOnly)); QCOMPARE(Existing.readAll(), QByteArray("existing"));
        QVERIFY(QFileInfo::exists(path("merge/source/a/clash.txt")));
        QVERIFY(!QFileInfo::exists(path("merge/source/b")));
        QVERIFY(!QFileInfo::exists(path("merge/source/top.txt")));
        QVERIFY(QFileInfo::exists(path("merge/target/source/a/new.txt")));
        QVERIFY(QFileInfo::exists(path("merge/target/source/b/sub/file.txt")));
        QVERIFY(QFileInfo::exists(path("merge/target/source/top.txt")));
    }
    void copyIntoExistingFolderKeepsItemPath()
    {
        QVERIFY(write("existing/source/same.txt", "incoming"));
        QVERIFY(write("existing/target/source/same.txt", "existing"));
        auto Request = request(FileOperation::Copy, "existing/source", "existing/target");
        Request.conflict_ = ConflictPolicy::Skip;
        OperationMetrics::Instance().Reset(true);
        const auto Result = run(std::move(Request), engine());
        const auto Metrics = Counts(path("existing"));
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QVERIFY(!Metrics.contains("transfer.folder"));
        QCOMPARE(Result.snapshot_.skippedItems_, std::uint64_t(1));
        QFile Existing(path("existing/target/source/same.txt")); QVERIFY(Existing.open(QIODevice::ReadOnly)); QCOMPARE(Existing.readAll(), QByteArray("existing"));
    }
    void redirectedNewFolder()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE for a redirected copy fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-tree-XXXXXX").arg(Share));
        QVERIFY(Remote.isValid());
        const auto At = [&](const QString& Name) {
            return Locator{LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath(Name)).toStdString()};
        };
        const auto RemoteWriter = MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb));
        QVERIFY(write("rdp/source/ordinary", "ordinary", FILE_ATTRIBUTE_ARCHIVE, 1450000000000LL));
        QVERIFY(write("rdp/source/first", "complete", FILE_ATTRIBUTE_HIDDEN, 1500000000000LL));
        QVERIFY(write("rdp/source/sub/last", "readonly", FILE_ATTRIBUTE_READONLY, 1400000000000LL));
        QVERIFY(QDir().mkpath(path("rdp/source/empty")));
        auto Request = request(FileOperation::Copy, "rdp/source", "");
        Request.destination_ = At(""); Request.destinationWriter_ = RemoteWriter;
        // The UI enables elevation support even when no operation needs to elevate.
        // A normal copy must still select the non-elevated folder engine.
        class AvailableElevation final : public IFileElevationService {
        public:
            bool CanExecute(const FileElevationRequest&) const override { return true; }
            Result<std::unique_ptr<IFileElevationSession>> Begin(FileElevationRequest, OperationContext) override
            { return Error{ErrorCategory::Internal, "unexpected-elevation"}; }
        };
        Request.elevation_ = std::make_shared<AvailableElevation>();
        OperationMetrics::Instance().Reset(true);
        const auto Done = run(Request, engine());
        QCOMPARE(Done.snapshot_.state_, JobState::Completed);
        QCOMPARE(Counts(path("rdp"))["transfer.file"], 1.0);
        const auto Output = Remote.filePath("source");
        QCOMPARE(Snapshot(Output), Snapshot(path("rdp/source")));
        QCOMPARE(Folders(Output), Folders(path("rdp/source")));
        for (const auto Name : {"ordinary", "first", "sub/last"}) {
            const auto Original = path("rdp/source/" + QString::fromLatin1(Name));
            const auto Target = QDir(Output).filePath(Name);
            QCOMPARE(ModifiedMs(Target), ModifiedMs(Original));
            QCOMPARE(Attributes(Target) & 0x27, Attributes(Original) & 0x27);
        }
        // An existing root never enables bulk publication for its new descendants.
        QVERIFY(write("rdp/source/new/child", "new"));
        Request.conflict_ = ConflictPolicy::Skip;
        OperationMetrics::Instance().Reset(true);
        const auto Merge = run(Request, engine(), [](const InteractionRequest&) { return InteractionChoice::Skip; });
        QCOMPARE(Merge.snapshot_.state_, JobState::Completed);
        QCOMPARE(Counts(path("rdp"))["transfer.file"], 0.0);
        ClearReadOnly(Remote.path());
        QVERIFY(Remote.remove());
    }
    void redirectedSourceMetadata()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE for a redirected read fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-read-XXXXXX").arg(Share));
        QVERIFY(Remote.isValid());
        QFile File(Remote.filePath("child.bin"));
        QVERIFY(File.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(File.write("first"), 5);
        File.close();
        const Locator Folder{LocatorKind::Smb, QDir::toNativeSeparators(Remote.path()).toStdString()};
        const auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        auto Context = engine();
        for (const bool Fresh : {false, true}) {
            Context.freshEnumerationMetadata_ = Fresh;
            auto Cursor = Reader->Enumerate(Folder, Context).get();
            QVERIFY(Cursor.HasValue());
            const auto Page = Cursor.Value()->Next(16, Context).get();
            QVERIFY(Page.HasValue());
            QCOMPARE(Page.Value().verifiedChildMetadata_, Fresh);
            QCOMPARE(Page.Value().entries_.size(), std::size_t(1));
            if (!Fresh) continue;
            const auto& Entry = Page.Value().entries_.front();
            QVERIFY(Entry.id_.revision_ && Entry.id_.revision_->token_.starts_with("rdp:"));
            QVERIFY(File.open(QIODevice::Append));
            QCOMPARE(File.write(" again"), 6);
            File.close();
            Context.denyConcurrentMutation_ = true;
            const auto Stale = Reader->OpenRead(Entry.id_, Context).get();
            QVERIFY(!Stale.HasValue());
            QCOMPARE(Stale.Failure().category_, ErrorCategory::StaleRevision);
        }
        const auto Root = Reader->Resolve(Folder, {}).get();
        QVERIFY(Root.HasValue());
        QVERIFY(QDir().mkpath(path("rdp-input")));
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Copy;
        Request.sources_.push_back({Root.Value(), Reader, MakeNativeWritableStorage(LocatorKind::Smb, Reader)});
        Request.destination_ = at("rdp-input");
        Request.destinationWriter_ = target_;
        QCOMPARE(run(std::move(Request), engine()).snapshot_.state_, JobState::Completed);
        QCOMPARE(Snapshot(path("rdp-input/" + QFileInfo(Remote.path()).fileName())).at("child.bin"), QByteArray("first again"));
    }
    void redirectedSourceReadAhead()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE for a redirected read-ahead fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-ahead-XXXXXX").arg(Share));
        QVERIFY(Remote.isValid());
        QStringList Names;
        for (int I = 0; I < 12; ++I) {
            const auto Name = QString("entry-%1.bin").arg(I);
            QFile File(Remote.filePath(Name));
            QVERIFY(File.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            QCOMPARE(File.write(Name.toUtf8()), Name.size()); File.close();
            QVERIFY(SetFileAttributesW(Wide(File.fileName()).c_str(), FILE_ATTRIBUTE_ARCHIVE));
            Names.push_back(Name);
        }
        const auto Locked = [&] {
            int Count = 0;
            for (const auto& Name : Names) {
                const auto Handle = CreateFileW(Wide(Remote.filePath(Name)).c_str(), GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (Handle != INVALID_HANDLE_VALUE) CloseHandle(Handle);
                else if (GetLastError() == ERROR_SHARING_VIOLATION) ++Count;
                else return -1;
            }
            return Count;
        };
        class ReaderProbe final : public IStorageProvider {
        public:
            std::shared_ptr<IStorageProvider> inner_ = MakeNativeReadProvider(LocatorKind::Smb);
            std::atomic<int> early_{0}, normal_{0};
            std::function<void(int)> opened_;
            std::function<void()> openingLarge_;
            std::atomic<bool> failNext_{false};
            ProviderId Id() const override { return inner_->Id(); }
            bool SupportsParallelReads() const override { return true; }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return inner_->Supports(Op, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator L, OperationContext C) override { return inner_->Enumerate(L, C); }
            Task<EntrySnapshot> Stat(ResourceId R, OperationContext C) override { return inner_->Stat(R, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId R, OperationContext C) override {
                if (C.workerRead_) {
                    ++normal_;
                    if (openingLarge_ && C.expectedWriteBytes_.value_or(0) > 16 * 1024 * 1024) openingLarge_();
                    return inner_->OpenRead(R, C);
                }
                if (failNext_.exchange(false)) return Ready<std::shared_ptr<IReadStream>>(Error{ErrorCategory::Unavailable, "injected-open"});
                auto Opened = inner_->OpenRead(R, C).get();
                if (Opened.HasValue()) { const auto N = ++early_; if (opened_) opened_(N); }
                return Ready<std::shared_ptr<IReadStream>>(std::move(Opened));
            }
        };
        const auto Reader = std::make_shared<ReaderProbe>();
        const auto Root = Reader->inner_->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Remote.path()).toStdString()}, {}).get();
        QVERIFY(Root.HasValue());
        auto MakeRequest = [&](QString Destination) {
            FileOperationRequest Request;
            Request.operation_ = FileOperation::Copy; Request.fileLockInteractions_ = true;
            Request.sources_.push_back({Root.Value(), Reader, MakeNativeWritableStorage(LocatorKind::Smb, Reader->inner_)});
            Request.destination_ = at(Destination); Request.destinationWriter_ = target_; Request.destinationName_ = "new";
            return Request;
        };
        auto Context = engine(); Context.fileCopyWorkers_ = 0;
        for (const auto& Dest : {"ahead", "ahead-conflict", "ahead-stop"}) QVERIFY(QDir().mkpath(path(Dest)));
        int Peak = 0;
        Reader->opened_ = [&](int N) { if (N == 8) Peak = Locked(); };
        QCOMPARE(run(MakeRequest("ahead"), Context).snapshot_.state_, JobState::Completed);
        QCOMPARE(Peak, 8); QCOMPARE(Reader->early_.load(), 12); QCOMPARE(Reader->normal_.load(), 0);
        QCOMPARE(Snapshot(path("ahead/new")), Snapshot(Remote.path())); QCOMPARE(Locked(), 0);
        Reader->opened_ = {}; Reader->early_ = 0; Reader->normal_ = 0;
        auto Merge = MakeRequest("ahead"); Merge.conflict_ = ConflictPolicy::Replace;
        QCOMPARE(run(std::move(Merge), Context).snapshot_.state_, JobState::Completed);
        QCOMPARE(Reader->early_.load(), 0); QCOMPARE(Reader->normal_.load(), 12);
        std::atomic<bool> CompetitorsReady{true};
        Reader->opened_ = [&](int N) {
            if (N == 1) for (const auto& Name : Names) if (!write("ahead-conflict/new/" + Name, "competitor")) CompetitorsReady = false;
        };
        int AtQuestion = -1;
        const auto Conflict = run(MakeRequest("ahead-conflict"), Context, [&](const InteractionRequest&) {
            AtQuestion = Locked(); return InteractionChoice::SkipAll;
        });
        QVERIFY(CompetitorsReady.load()); QCOMPARE(Conflict.snapshot_.state_, JobState::Completed); QCOMPARE(AtQuestion, 0);
        for (const auto& [Name, Bytes] : Snapshot(path("ahead-conflict/new"))) QCOMPARE(Bytes, QByteArray("competitor"));
        Reader->early_ = 0;
        std::atomic<bool> Held{false}, Continue{false};
        Reader->opened_ = [&](int N) {
            if (N != 8) return;
            Held = true;
            QElapsedTimer Wait; Wait.start();
            while (!Continue && Wait.elapsed() < 15000) QThread::msleep(2);
        };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 64);
        const auto Job = SubmitFileOperation(Scheduler, MakeRequest("ahead-stop"), Context); QVERIFY(Job.HasValue());
        QElapsedTimer Wait; Wait.start();
        while (!Held && Wait.elapsed() < 15000) QTest::qSleep(2);
        const bool WasHeld = Held;
        const auto Cancelled = Scheduler.Cancel(Job.Value().id_); Continue = true;
        QVERIFY(WasHeld); QVERIFY(Cancelled.HasValue());
        QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        QCOMPARE(Locked(), 0); QVERIFY(!StageArtifacts(path("ahead-stop")));

        QVERIFY(QDir().mkpath(path("ahead-pause")));
        Held = false; Continue = false; Reader->early_ = 0;
        const auto Paused = SubmitFileOperation(Scheduler, MakeRequest("ahead-pause"), Context); QVERIFY(Paused.HasValue());
        Wait.restart(); while (!Held && Wait.elapsed() < 15000) QTest::qSleep(2);
        const bool ReachedWindow = Held;
        const auto Pause = Scheduler.Pause(Paused.Value().id_, true); Continue = true;
        QVERIFY(ReachedWindow); QVERIFY(Pause.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Scheduler.Snapshot(Paused.Value().id_).Value().state_ == JobState::Paused, 15000);
        QCOMPARE(Locked(), 0);
        QVERIFY(Scheduler.Pause(Paused.Value().id_, false).HasValue());
        QCOMPARE(Paused.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(Snapshot(path("ahead-pause/new")), Snapshot(Remote.path()));
        Reader->opened_ = {}; Reader->early_ = 0; Reader->normal_ = 0; Reader->failNext_ = true;
        QVERIFY(QDir().mkpath(path("ahead-reopen")));
        QCOMPARE(run(MakeRequest("ahead-reopen"), Context).snapshot_.state_, JobState::Completed);
        QCOMPARE(Reader->normal_.load(), 1); QCOMPARE(Snapshot(path("ahead-reopen/new")), Snapshot(Remote.path()));

        QFile Large(Remote.filePath("000-large.bin")); QVERIFY(Large.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QVERIFY(Large.resize(16 * 1024 * 1024 + 1)); Large.close();
        int LockedBehindLarge = -1;
        Reader->openingLarge_ = [&] { LockedBehindLarge = Locked(); };
        QVERIFY(QDir().mkpath(path("ahead-large")));
        QCOMPARE(run(MakeRequest("ahead-large"), Context).snapshot_.state_, JobState::Completed);
        QCOMPARE(LockedBehindLarge, 0); QCOMPARE(Snapshot(path("ahead-large/new")), Snapshot(Remote.path()));
        Reader->openingLarge_ = {}; QVERIFY(Large.remove());

        // Two selections with the same basename share a destination. Only the
        // selection that created it may acquire its source handles early.
        Reader->opened_ = {}; Reader->early_ = 0; Reader->normal_ = 0;
        QVERIFY(QDir().mkpath(path("ahead-twins")));
        auto Twins = MakeRequest("ahead-twins"); Twins.sources_.clear(); Twins.destinationName_.clear();
        Twins.conflict_ = ConflictPolicy::Replace;
        for (const QString Name : {QStringLiteral("first"), QStringLiteral("second")}) {
            const auto Dir = Remote.filePath(Name + "/same");
            QVERIFY(QDir().mkpath(Dir));
            QFile File(Dir + "/" + Name); QVERIFY(File.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            QCOMPARE(File.write(Name.toUtf8()), Name.size()); File.close();
            QVERIFY(SetFileAttributesW(Wide(File.fileName()).c_str(), FILE_ATTRIBUTE_ARCHIVE));
            const auto Entry = Reader->inner_->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Dir).toStdString()}, {}).get();
            QVERIFY(Entry.HasValue());
            Twins.sources_.push_back({Entry.Value(), Reader, MakeNativeWritableStorage(LocatorKind::Smb, Reader->inner_)});
        }
        QCOMPARE(run(std::move(Twins), Context).snapshot_.state_, JobState::Completed);
        QCOMPARE(Reader->early_.load(), 1); QCOMPARE(Reader->normal_.load(), 1);
        const auto Copied = Snapshot(path("ahead-twins/same"));
        QCOMPARE(Copied.size(), 2); QCOMPARE(Copied.at("first"), QByteArray("first")); QCOMPARE(Copied.at("second"), QByteArray("second"));
        QVERIFY(Remote.remove());
    }
    void redirectedConcurrentName()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE for a redirected collision fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-race-XXXXXX").arg(Share));
        QVERIFY(Remote.isValid());
        QVERIFY(write("rdp-race/source/ordinary", "copy"));
        QVERIFY(write("rdp-race/source/collision", "from source"));
        const auto Root = reader_->Resolve(at("rdp-race/source"), {}).get(); QVERIFY(Root.HasValue());
        const Locator Target{LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath("source")).toStdString()};
        TreeTransferOptions Options; Options.workers_ = 1;
        auto Context = engine();
        const auto RemoteReader = MakeNativeReadProvider(LocatorKind::Smb);
        const auto RemoteWriter = MakeNativeWritableStorage(LocatorKind::Smb, RemoteReader);
        const auto RemoteRoot = RemoteReader->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Remote.path()).toStdString()}, {}).get();
        QVERIFY(RemoteRoot.HasValue());
        const auto Unsupported = RemoteWriter->BeginTreeTransfer(RemoteRoot.Value(), Target, Options, Context);
        QVERIFY(!Unsupported.HasValue());
        QCOMPARE(Unsupported.Failure().code_, std::string("tree-transfer-source"));
        Context.flushFileContents_ = true;
        QVERIFY(!writer_->BeginTreeTransfer(Root.Value(), Target, Options, Context).HasValue());
        QVERIFY(!QFileInfo::exists(Remote.filePath("source")));
        Context.flushFileContents_ = false;
        std::atomic<bool> Paused{true};
        Context.pauseRequested_ = [&] { return Paused.load(); };
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), Target, Options, Context); QVERIFY(Transfer.HasValue());
        QFile Competing(Remote.filePath("source/collision"));
        QVERIFY(Competing.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(Competing.write("keep me"), 7); Competing.close();
        Paused = false;
        std::vector<TreeTransferEntry> Done;
        const auto Last = drain(*Transfer.Value(), Done); QVERIFY(Last.HasValue());
        QCOMPARE(Last.Value().deferred_.size(), std::size_t(1));
        QCOMPARE(Last.Value().deferred_.front().entry_.name_, std::string("collision"));
        Transfer.Value()->Release();
        const auto Files = Snapshot(Remote.filePath("source"));
        QCOMPARE(Files.at("collision"), QByteArray("keep me"));
        QCOMPARE(Files.at("ordinary"), QByteArray("copy"));
        QVERIFY(Remote.remove());
    }
    void redirectedCancelCopy()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE for a redirected cancellation fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-cancel-XXXXXX").arg(Share));
        QVERIFY(Remote.isValid());
        QVERIFY(write("rdp-stop/source/first", "completed"));
        QVERIFY(write("rdp-stop/source/later/active.bin", Payload(32 * MiB, 42)));
        const auto Root = reader_->Resolve(at("rdp-stop/source"), {}).get(); QVERIFY(Root.HasValue());
        const Locator Target{LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath("source")).toStdString()};
        TreeTransferOptions Options; Options.workers_ = 1;
        const auto Active = Wide(Remote.filePath("source/later/active.bin"));
        std::atomic<bool> WriterPaused{false};
        auto Context = engine(); std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        // Pause inside the copy while its destination writer is still open.
        // A remote name lookup from the test thread can arrive after completion.
        Context.pauseRequested_ = [&] {
            if (WriterPaused.load()) return true;
            const auto Probe = CreateFileW(Active.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (Probe != INVALID_HANDLE_VALUE) CloseHandle(Probe);
            else if (GetLastError() == ERROR_SHARING_VIOLATION) WriterPaused = true;
            return WriterPaused.load();
        };
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), Target, Options, Context);
        QVERIFY(Transfer.HasValue());
        QElapsedTimer Timer; Timer.start();
        while (!WriterPaused.load() && Timer.elapsed() < 30000) QTest::qSleep(2);
        QVERIFY(WriterPaused.load());
        Stop.request_stop(); Transfer.Value()->Release();
        const auto Remaining = CreateFileW(Active.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        const auto OpenError = GetLastError();
        if (Remaining != INVALID_HANDLE_VALUE) CloseHandle(Remaining);
        QVERIFY2(Remaining == INVALID_HANDLE_VALUE, "Destination file survived cancellation of its open writer");
        QCOMPARE(OpenError, DWORD(ERROR_FILE_NOT_FOUND));
        QFile First(Remote.filePath("source/first")); QVERIFY(First.open(QIODevice::ReadOnly));
        QCOMPARE(First.readAll(), QByteArray("completed")); First.close();
        QVERIFY(!StageArtifacts(Remote.path()));
        QVERIFY(Remote.remove());
    }
    void stopLeavesNoIncompleteFile()
    {
        // Cancelling removes only the files being copied; completed ones stay.
        for (int Index = 0; Index < 6; ++Index) QVERIFY(write(QStringLiteral("stop/source/part-%1.bin").arg(Index), Payload(48 * MiB, Index)));
        for (int Index = 0; Index < 200; ++Index) QVERIFY(write(QStringLiteral("stop/source/small/%1.txt").arg(Index), Payload(500, Index)));
        auto Root = reader_->Resolve(at("stop/source"), {}).get(); QVERIFY(Root.HasValue());
        QVERIFY(QDir().mkpath(path("stop/target")));
        std::stop_source Stop; OperationContext Context; Context.stopToken_ = Stop.get_token();
        TreeTransferOptions Options; Options.workers_ = 4;
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), at("stop/target/source"), Options, Context);
        QVERIFY(Transfer.HasValue());
        QElapsedTimer Timer; Timer.start();
        std::vector<TreeTransferEntry> Done;
        while (Timer.elapsed() < 30000) {
            auto Batch = Transfer.Value()->Collect(16, std::chrono::milliseconds(5));
            QVERIFY(Batch.HasValue());
            for (auto& Entry : Batch.Value().done_) Done.push_back(std::move(Entry));
            if (Batch.Value().finished_ || (Batch.Value().bytes_ > 20 * MiB && Done.size() > 2)) break;
        }
        Stop.request_stop(); Transfer.Value()->Release();
        if (auto Rest = Transfer.Value()->Collect(1u << 20, std::chrono::milliseconds(0)); Rest.HasValue())
            for (auto& Entry : Rest.Value().done_) Done.push_back(std::move(Entry));
        const auto Source = Snapshot(path("stop/source")), Copied = Snapshot(path("stop/target/source"));
        std::size_t Files = 0;
        for (const auto& [Name, Bytes] : Copied) {
            QVERIFY2(Source.contains(Name) && Source.at(Name) == Bytes, qPrintable("incomplete copy left: " + Name));
            ++Files;
        }
        std::size_t ReportedFiles = 0;
        for (const auto& Entry : Done) if (!Entry.entry_.directory_) ++ReportedFiles;
        QCOMPARE(Files, ReportedFiles);
        QVERIFY(!StageArtifacts(path("stop/target")));
    }
    void doesNotFollowLinks()
    {
        QVERIFY(write("links/outside/secret.txt", "secret"));
        QVERIFY(write("links/source/plain.txt", "plain"));
        QProcess Link; Link.start("cmd.exe", {"/c", "mklink", "/J", QDir::toNativeSeparators(path("links/source/junction")), QDir::toNativeSeparators(path("links/outside"))});
        QVERIFY(Link.waitForFinished(10000)); QCOMPARE(Link.exitCode(), 0);
        auto Root = reader_->Resolve(at("links/source"), {}).get(); QVERIFY(Root.HasValue());
        QVERIFY(QDir().mkpath(path("links/target")));
        TreeTransferOptions Options; Options.workers_ = 2;
        auto Transfer = writer_->BeginTreeTransfer(Root.Value(), at("links/target/source"), Options, {});
        QVERIFY(Transfer.HasValue());
        std::vector<TreeTransferEntry> Done;
        auto Last = drain(*Transfer.Value(), Done); QVERIFY(Last.HasValue());
        QCOMPARE(Last.Value().deferred_.size(), std::size_t(1));
        QCOMPARE(Last.Value().deferred_.front().entry_.locator_, at("links/source/junction"));
        QVERIFY(!QFileInfo::exists(path("links/target/source/junction")));
        QVERIFY(QFileInfo::exists(path("links/target/source/plain.txt")));
        QVERIFY(RemoveDirectoryW(Wide(path("links/source/junction")).c_str()));
    }
    void schedulerHonoursShortDeferrals()
    {
        // A cooperative 1 ms delay must not wait for the 25 ms poll interval.
        class Deferring final : public IJobTask
        {
        public:
            JobStep Advance(JobStepContext) override
            {
                JobStep Step{++steps_ < 60 ? JobState::Running : JobState::Completed};
                if (Step.next_ == JobState::Running) Step.deferFor_ = std::chrono::milliseconds(1);
                return Step;
            }
            std::vector<Error> Finalize(JobState) override { return {}; }
            int steps_ = 0;
        };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16);
        QElapsedTimer Timer; Timer.start();
        JobRequest Request; Request.resourceLanes_ = {"deferral-test"};
        auto Job = Scheduler.Submit(Request, std::make_unique<Deferring>()); QVERIFY(Job.HasValue());
        QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Completed);
        // The 25 ms poll cost 25-31 ms per step before the change. A timed wait
        // still rounds up to the 15.6 ms default timer resolution.
        QVERIFY2(Timer.elapsed() < 60 * 22, qPrintable(QString::number(Timer.elapsed())));
    }
    void cleanupTestCase()
    {
        ClearReadOnly(root_->path());
        writer_.reset(); target_.reset(); reader_.reset();
        QVERIFY(root_->remove());
    }
};
int main(int Argc, char** Argv)
{
    QCoreApplication Application(Argc, Argv);
    const auto Args = Application.arguments();
    if (Args.size() == 4 && Args[1] == "--write-unfinished-stage") {
        const auto Kind = QDir::toNativeSeparators(Args[2]).startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
        const Locator Input{Kind, QDir::toNativeSeparators(Args[2]).toStdString()};
        const Locator Output{Kind, QDir::toNativeSeparators(Args[3]).toStdString()};
        const auto Reader = MakeNativeReadProvider(Kind);
        const auto Entry = Reader->Resolve(Input, {}).get();
        if (!Entry.HasValue() || !Entry.Value().id_.revision_) return 1;
        OperationContext Context;
        Context.expectedWriteBytes_ = Entry.Value().size_;
        Context.copyResumeSource_ = CopyResumeSource{Entry.Value().locator_, *Entry.Value().id_.revision_};
        auto Writer = MakeNativeWritableStorage(Kind, Reader);
        auto Stage = Writer->BeginCopy(Output, {}, {}, Context);
        QFile Source(Args[2]);
        if (!Stage.HasValue() || !Source.open(QIODevice::ReadOnly)) return 2;
        const auto Bytes = Source.read(MiB);
        if (Bytes.size() != MiB || !Stage.Value()->Append(std::as_bytes(std::span(Bytes.constData(), std::size_t(Bytes.size()))), Context).HasValue())
            return 3;
        // Bypass the write-session destructor as forced process termination does.
        TerminateProcess(GetCurrentProcess(), 0);
        return 4;
    }
    FileTransferTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstFileTransfer.moc"
