#include "stdafx.h"
#define NOMINMAX
#include <winsock2.h>
#include <QtTest>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDirIterator>
#include <QProcess>
#include <QtEndian>
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/zipxVolumes.hpp"
#include "UniqueLibs/wcxStorage.hpp"
#include "UniqueLibs/wcxMutation.hpp"
#include "commonLibs/operations/archiveOperation.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/sevenZipBackend.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/sevenZipJob.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/remoteArchiveFile.hpp"
#include "commonLibs/storage/contentCacheDirectory.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "pluginHost/archiveCodec.hpp"
#include <Windows.h>
#include <winioctl.h>
#include <set>
#include <algorithm>
#include <atomic>
#include <random>
#include <thread>
#include "msiBrowseFixture.hpp"
#include "remoteZipFixture.hpp"
#include "wireTraffic.hpp"
#include "UniqueLibs/archiveExtractJob.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "commonLibs/plugins/archiveSelectionDigest.hpp"
#include "commonLibs/storage/nativeTemporaryDirectory.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "UniqueLibs/operationMetrics.hpp"

using namespace hc::storage;
using namespace hc::plugins;
namespace {
QByteArray Read(const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; }
bool Put(const QString& Path, const QByteArray& Data) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size(); }
OperationContext PasswordContext(const QString& Password) {
    OperationContext Context; Context.passwordPrompt_ = [Password](const std::string&, unsigned, const OperationContext&) -> Result<hc::storage::Password> {
        return hc::storage::Password(Password.toStdString());
    }; return Context;
}
QByteArray RandomBytes(qsizetype Size, quint32 Seed) {
    QByteArray Out(Size, Qt::Uninitialized); std::mt19937 Next(Seed);
    for (qsizetype At = 0; At < Size; At += 4) { const auto Value = Next(); memcpy(Out.data() + At, &Value, size_t(qMin<qsizetype>(4, Size - At))); }
    return Out;
}
QByteArray ReadRemote(RemoteArchiveFile& File, quint64 At, quint32 Size) {
    QByteArray Out(Size, Qt::Uninitialized); qsizetype Filled = 0;
    while (Filled < Out.size()) {
        std::uint32_t Done = 0;
        if (!File.Read(At + quint64(Filled), Out.data() + Filled, std::uint32_t(Out.size() - Filled), Done, {})) return "failed";
        if (!Done) break;
        Filled += Done;
    }
    Out.truncate(Filled); return Out;
}
ContentCachePolicy CachePolicy(const QTemporaryDir& Directory, quint64 Limit = 1024ull * 1024 * 1024) { return {Directory.path().toStdString(), Limit, true, false, 0}; }
QStringList CacheFiles(const QTemporaryDir& Directory) { return QDir(Directory.path()).entryList({"*.hcblocks"}, QDir::Files); }
QJsonObject ZipxFixtures() { return QJsonDocument::fromJson(Read(QFINDTESTDATA("fixtures/zipx.json"))).object(); }
QJsonArray SplitFixtures() {
    auto Cases = QJsonDocument::fromJson(Read(QFINDTESTDATA("fixtures/split-volumes.json")))["cases"].toArray();
    for (const auto& Value : ZipxFixtures()["cases"].toArray()) {
        auto Case = Value.toObject(); if (!Case["name"].toString().contains("split")) continue;
        Case["first"] = Case["name"].toString() + ".zipx"; Cases.append(Case);
    }
    return Cases;
}
QString SplitName(QString Name, bool Upper, bool Padded) {
    if (Padded) {
        const QRegularExpression Pattern("\\.part([0-9]+)\\.rar$"); const auto Match = Pattern.match(Name);
        if (Match.hasMatch()) Name.replace(Match.capturedStart(1), Match.capturedLength(1), Match.captured(1).rightJustified(3, '0'));
        const QRegularExpression Numbered("\\.([0-9]{3})$"); const auto Number = Numbered.match(Name);
        if (Number.hasMatch()) Name.replace(Number.capturedStart(1), Number.capturedLength(1), Number.captured(1).rightJustified(4, '0'));
    }
    return Upper ? Name.toUpper() : Name;
}
bool WriteSplitFixture(const QJsonObject& Case, const QTemporaryDir& Directory, bool Upper = false, bool Padded = false) {
    for (const auto& Value : Case["volumes"].toArray()) {
        const auto Volume = Value.toObject(); const auto Bytes = QByteArray::fromBase64(Volume["data"].toString().toLatin1());
        if (QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex() != Volume["sha256"].toString().toLatin1()
            || !Put(Directory.filePath(SplitName(Volume["name"].toString(), Upper, Padded)), Bytes)) return false;
    }
    return true;
}
QString WriteZipxFixture(const QJsonObject& Case, const QTemporaryDir& Directory, bool Upper = false) {
    for (const auto& Value : Case["volumes"].toArray()) {
        const auto Volume = Value.toObject(); const auto Bytes = QByteArray::fromBase64(Volume["data"].toString().toLatin1());
        if (QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex() != Volume["sha256"].toString().toLatin1()) return {};
        auto Suffix = QFileInfo(Volume["name"].toString()).suffix(); if (Upper) Suffix = Suffix.toUpper();
        if (!Put(Directory.filePath("MiX.Ed." + Suffix), Bytes)) return {};
    }
    return Directory.filePath(Upper ? "MiX.Ed.ZIPX" : "MiX.Ed.zipx");
}
}
class SevenZipTests : public QObject {
    Q_OBJECT
    QJsonArray cases_;
    QString root_;
private slots:
    void extractAndOtherJobsUnderSameParent_data() {
        QTest::addColumn<bool>("Separate");
        QTest::addColumn<bool>("ChangeLater");
        QTest::newRow("separate-folder") << true << false;
        QTest::newRow("shared-folder") << false << false;
        QTest::newRow("changed-while-queued") << false << true;
    }
    void extractAndOtherJobsUnderSameParent() {
        using namespace hc::operations;
        QFETCH(bool, Separate); QFETCH(bool, ChangeLater);
        QTemporaryDir Input, Directory;
        QVERIFY(Input.isValid() && Directory.isValid());
        const auto Archive = Directory.filePath("[series] show.zip");
        const auto Output = Directory.filePath(Separate ? "[series] show/episode" : "episode");
        const auto Extra = Directory.filePath(Separate ? "[series] show/EXTRA" : "other-series/EXTRA");
        QVERIFY(QDir().mkpath(Input.filePath("episode")) && QDir().mkpath(Output) && QDir().mkpath(Extra));
        QVERIFY(Put(Input.filePath("episode/item.txt"), "extracted") && Put(Output + "/item.txt", "existing"));
        QVERIFY(Put(Extra + "/bonus.txt", "delete me"));
        const auto Binary = QDir::toNativeSeparators(BuiltinSevenZipOptions().binaryPath_);
        const auto Module = LoadLibraryExW(reinterpret_cast<const wchar_t*>(Binary.utf16()), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        QVERIFY(Module);
        const auto Unload = qScopeGuard([&] { FreeLibrary(Module); });
        auto Backend = MakeSevenZipBackend(Module);
        const auto Folder = Input.filePath("episode/nested");
        const auto Member = Folder + "/metadata.txt";
        QVERIFY(QDir().mkpath(Folder) && Put(Member, "metadata"));
        const auto Attributes = [](const QString& Path) { return GetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16())); };
        const auto Set = [](const QString& Path, DWORD Bits) { return SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()), Bits); };
        constexpr DWORD Bits = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
        const auto Reset = qScopeGuard([&] {
            for (const auto& Path : {Member, Folder, Output + "/nested/metadata.txt", Output + "/nested"})
                Set(Path, FILE_ATTRIBUTE_NORMAL);
        });
        const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Folder.utf16()), FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        QVERIFY(Handle != INVALID_HANDLE_VALUE);
        constexpr qint64 Modified = 1609459200000LL;
        constexpr auto Ticks = (Modified + 11644473600000LL) * 10000;
        const FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)};
        const bool Saved = SetFileTime(Handle, nullptr, nullptr, &Time);
        CloseHandle(Handle);
        QVERIFY(Saved && Set(Member, Bits) && Set(Folder, Bits));
        auto Created = Backend->Update({Archive.toStdString(), Input.path().toStdString(), {"episode/item.txt", "episode/nested/", "episode/nested/metadata.txt"}}, {});
        QVERIFY2(Created.HasValue(), Created.HasValue() ? "" : Created.Failure().code_.c_str());

        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        const auto At = [](const QString& Path) { return Locator{LocatorKind::Local, QDir::toNativeSeparators(Path).toStdString()}; };
        auto Source = Reader->Resolve(At(Archive), {}).get();
        QVERIFY(Source.HasValue());
        ExtractRequest Request;
        const auto Neighbour = [&](const QString& Name) {
            const auto Path = Directory.filePath(Name + ".zip");
            if (!Put(Input.filePath(Name), "neighbour")) return QString{};
            auto Made = Backend->Update({Path.toStdString(), Input.path().toStdString(), {Name.toStdString()}}, {});
            return Made.HasValue() ? Path : QString{};
        };
        const auto Before = Neighbour("before"), Later = Neighbour("later");
        QVERIFY(!Before.isEmpty() && !Later.isEmpty());
        auto First = Reader->Resolve(At(Before), {}).get(), Last = Reader->Resolve(At(Later), {}).get();
        QVERIFY(First.HasValue() && Last.HasValue() && Last.Value().id_.revision_);
        if (ChangeLater) {
            Last.Value().hints_["nativeListingRevision"] = Last.Value().id_.revision_->token_;
            Last.Value().id_.revision_.reset();
        }
        Request.archives_ = {{First.Value(), Reader, {}}, {Source.Value(), Reader, {}}, {Last.Value(), Reader, {}}};
        Request.sourceRoot_ = Request.destination_ = At(Directory.path());
        Request.writer_ = Writer;
        Request.separateFolders_ = Separate;
        Request.readers_ = [Backend, Base = Directory.path().toStdString()](const EntrySnapshot& Entry) {
            return std::vector{MakeWcxReadProvider({}, {LocatorKind::Archive, Entry.locator_.root_, {{"wcx", "/"}}}, Base, Backend)};
        };
        auto Prepared = PrepareExtract(std::move(Request));
        QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        auto Extract = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_));
        QVERIFY(Extract.HasValue());
        const auto Snapshot = [&] { return Scheduler.Snapshot(Extract.Value().id_).Value(); };
        QTRY_VERIFY_WITH_TIMEOUT(Snapshot().state_ == JobState::WaitingForUser || IsTerminal(Snapshot().state_), 10000);
        const auto Started = Snapshot();
        QVERIFY2(Started.state_ == JobState::WaitingForUser, Started.error_ ? Started.error_->code_.c_str() : "");
        const auto Question = Snapshot().interaction_;
        QVERIFY(Question && Question->kind_ == InteractionKind::Overwrite);

        for (const auto& Free : {Before, Later}) {
            const auto Old = QDir::toNativeSeparators(Free).toStdWString(), New = Old + L".moving";
            QVERIFY(MoveFileW(Old.c_str(), New.c_str()));
            QVERIFY(MoveFileW(New.c_str(), Old.c_str()));
        }
        using Operation = hc::operations::FileOperation;
        class SingleSelection final : public ISelectionManifest {
        public:
            SingleSelection(EntrySnapshot Entry, std::shared_ptr<IStorageProvider> Reader)
                : entry_(std::move(Entry)), reader_(std::move(Reader)) {}
            std::uint64_t Count() const override { return 1; }
            Result<EntryPage> Read(std::uint64_t, std::size_t, const OperationContext&) const override
            { return EntryPage{{entry_}, {}, true}; }
            std::shared_ptr<IStorageProvider> Provider() const override { return reader_; }
        private:
            EntrySnapshot entry_;
            std::shared_ptr<IStorageProvider> reader_;
        };
        const auto Submit = [&](Operation Kind, const QString& Path, const QString& Destination = {}, bool Manifest = false) -> Result<JobHandle> {
            auto Entry = Reader->Resolve(At(Path), {}).get();
            if (!Entry.HasValue()) return Entry.Failure();
            FileOperationRequest Request;
            Request.operation_ = Kind;
            Request.confirmDelete_ = false;
            Request.destination_ = At(Destination);
            Request.destinationWriter_ = Writer;
            if (Manifest) {
                Request.selectionRoot_ = At(QFileInfo(Path).absolutePath());
                Request.selection_ = std::make_shared<SingleSelection>(std::move(Entry.Value()), Reader);
                Request.selectionWriter_ = Writer;
            } else Request.sources_ = {{Entry.Value(), Reader, Writer}};
            return SubmitFileOperation(Scheduler, std::move(Request));
        };
        const auto Target = QFileInfo(Output).absolutePath();
        for (const auto& [Kind, Name] : {std::pair{Operation::Copy, "copied.txt"}, std::pair{Operation::Move, "moved.txt"}}) {
            const auto Path = Extra + '/' + Name;
            QVERIFY(Put(Path, "independent"));
            auto Transfer = Submit(Kind, Path, Target, true);
            QVERIFY(Transfer.HasValue());
            QVERIFY(Transfer.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            const auto Result = Transfer.Value().completion_.get();
            const auto Failure = std::ranges::find_if(Result.items_, [](const auto& Item) { return Item.error_.has_value(); });
            QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Failure == Result.items_.end()
                ? (Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "") : Failure->error_->code_.c_str());
            QCOMPARE(Read(Target + '/' + Name), QByteArray("independent"));
            QCOMPARE(QFileInfo::exists(Path), Kind == Operation::Copy);
        }
        auto Rename = Submit(Operation::Rename, Extra + "/bonus.txt", Extra + "/renamed.txt");
        QVERIFY(Rename.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Rename.Value().id_).Value().state_, JobState::Completed);
        QCOMPARE(Read(Extra + "/renamed.txt"), QByteArray("delete me"));
        auto RemoveExtra = Submit(Operation::Delete, Extra, {}, true);
        QVERIFY(RemoveExtra.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(RemoveExtra.Value().id_).Value().state_, JobState::Completed);
        QVERIFY(!QFileInfo::exists(Extra));
        QCOMPARE(Read(Output + "/item.txt"), QByteArray("existing"));
        for (const auto& Path : {Archive, Output, Output + "/item.txt", QFileInfo(Output).absolutePath()}) {
            auto Removal = Submit(Operation::Delete, Path);
            QVERIFY(Removal.HasValue());
            const auto Wait = [&] { return Scheduler.Snapshot(Removal.Value().id_).Value().wait_; };
            QTRY_COMPARE(Wait().reason_, JobWaitReason::Resource);
            QCOMPARE(Wait().jobId_, Extract.Value().id_);
            QVERIFY(Scheduler.Cancel(Removal.Value().id_).HasValue());
        }
        QVERIFY(Put(Extra + ".txt", "replacement"));
        auto RenameIntoOutput = Submit(Operation::Rename, Extra + ".txt", Output + "/item.txt");
        QVERIFY(RenameIntoOutput.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(RenameIntoOutput.Value().id_).Value().wait_.jobId_, Extract.Value().id_);
        QVERIFY(Scheduler.Cancel(RenameIntoOutput.Value().id_).HasValue());
        if (ChangeLater) QVERIFY(Put(Later, "changed archive"));
        QVERIFY(Scheduler.Reply(Extract.Value().id_, {Question->id_, InteractionChoice::Replace}).HasValue());
        QTRY_COMPARE(Snapshot().state_, ChangeLater ? JobState::Failed : JobState::Completed);
        if (ChangeLater) {
            QVERIFY(Snapshot().error_ && Snapshot().error_->category_ == ErrorCategory::StaleRevision);
            QVERIFY(!QFileInfo::exists(Directory.filePath("later")));
        }
        QCOMPARE(Read(Output + "/item.txt"), QByteArray("extracted"));
        QCOMPARE(Read(Directory.filePath(Separate ? "before/before" : "before")), QByteArray("neighbour"));
        if (!ChangeLater) QCOMPARE(Read(Directory.filePath(Separate ? "later/later" : "later")), QByteArray("neighbour"));
        QCOMPARE(Read(Output + "/nested/metadata.txt"), QByteArray("metadata"));
        QCOMPARE(QFileInfo(Output + "/nested").lastModified().toMSecsSinceEpoch(), Modified);
        for (const auto& Path : {Output + "/nested", Output + "/nested/metadata.txt"}) {
            const auto Restored = Attributes(Path);
            QVERIFY(Restored != INVALID_FILE_ATTRIBUTES);
            QCOMPARE(Restored & Bits, Bits);
        }
    }

    void nsisStoredArchiveIsOuter() {
        const auto Case = QJsonDocument::fromJson(Read(QFINDTESTDATA("fixtures/nsis-duplicates.json")))["storedArchive"].toObject();
        QTemporaryDir Directory;
        const auto Path = Directory.filePath("outer.exe");
        const auto Bytes = QByteArray::fromBase64(Case["data"].toString().toLatin1());
        QCOMPARE(QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex(), Case["sha256"].toString().toLatin1());
        QVERIFY(Put(Path, Bytes));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listed = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(Listed.HasValue());
        auto Page = Listed.Value()->Next(32, {}); QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().entries_.size(), size_t(5));
        QVERIFY(std::any_of(Page.Value().entries_.begin(), Page.Value().entries_.end(), [](const auto& H) { return H.name_ == "[NSIS].nsi"; }));
        const auto Header = Page.Value().entries_.front(); Listed.Value().reset();
        auto Extracted = Backend->Extract(Path.toStdString(), Header, Directory.filePath("inner.7z").toStdString(), {});
        QVERIFY(Extracted.HasValue());
        QCOMPARE(QCryptographicHash::hash(Read(Directory.filePath("inner.7z")), QCryptographicHash::Sha256).toHex(), Case["payloadSha256"].toString().toLatin1());
    }
    void nsisDuplicates_data() {
        QTest::addColumn<QJsonObject>("Case");
        const auto Fixture = QJsonDocument::fromJson(Read(QFINDTESTDATA("fixtures/nsis-duplicates.json"))).object();
        for (const auto& Value : Fixture["cases"].toArray()) {
            const auto Case = Value.toObject(); QTest::newRow(qPrintable(Case["name"].toString())) << Case;
        }
    }
    void nsisDuplicates() {
        QFETCH(QJsonObject, Case);
        QTemporaryDir Input, Individual, Batch, Selected, Copied;
        const auto Path = Input.filePath("installer.exe");
        const auto Installer = QByteArray::fromBase64(Case["data"].toString().toLatin1());
        QCOMPARE(QCryptographicHash::hash(Installer, QCryptographicHash::Sha256).toHex(), Case["sha256"].toString().toLatin1());
        QVERIFY(Put(Path, Installer));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); OperationContext Context;
        auto Listing = Backend->Enumerate(Path.toStdString(), false, Context);
        QVERIFY2(Listing.HasValue(), Listing.HasValue() ? "" : Listing.Failure().code_.c_str());
        std::vector<ArchiveHeader> Headers; std::set<std::string> Names;
        for (;;) {
            auto Page = Listing.Value()->Next(1, Context); QVERIFY(Page.HasValue());
            for (const auto& H : Page.Value().entries_) { QVERIFY(Names.insert(H.name_).second); Headers.push_back(H); }
            if (Page.Value().end_) break;
        }
        Listing.Value().reset(); QCOMPARE(Headers.size(), size_t(5));
        std::vector<uint32_t> Ordinals; QMap<uint32_t, QByteArray> Contents;
        const auto Payloads = QJsonDocument::fromJson(Read(QFINDTESTDATA("fixtures/nsis-duplicates.json")))["payloads"].toObject();
        std::multiset<QByteArray> Expected, Actual;
        for (const auto& Key : Payloads.keys()) Expected.insert(Payloads[Key].toString().toUtf8());
        bool Script = false, AliasCollision = false;
        for (uint32_t I = 0; I < Headers.size(); ++I) {
            const auto& H = Headers[I]; QVERIFY(!H.directory_); Ordinals.push_back(I);
            auto Done = Backend->Extract(Path.toStdString(), H, Individual.filePath(QString::number(I)).toStdString(), Context);
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            const auto Bytes = Read(Individual.filePath(QString::number(I))); Contents[I] = Bytes;
            QCOMPARE(H.size_, uint64_t(Bytes.size()));
            if (H.name_ == "[NSIS].nsi") { Script = true; QVERIFY(Bytes.contains("File")); QVERIFY(Bytes.contains("app.bin")); }
            else {
                Actual.insert(Bytes);
                if (Bytes == Payloads["collision.bin"].toString().toUtf8()) QVERIFY(H.name_.ends_with("app [NSIS 0].bin"));
                if (Bytes == Payloads["x86.bin"].toString().toUtf8()) { QVERIFY(H.name_.ends_with("app [NSIS 0-1].bin")); AliasCollision = true; }
            }
        }
        QVERIFY(Script); QVERIFY(AliasCollision); QVERIFY(Actual == Expected);
        auto All = Backend->ExtractAll(Path.toStdString(), Batch.path().toStdString(), Context);
        QVERIFY2(All.HasValue(), All.HasValue() ? "" : All.Failure().code_.c_str());
        auto Picked = Backend->ExtractSelected(Path.toStdString(), Selected.path().toStdString(), {1}, Context);
        QVERIFY2(Picked.HasValue(), Picked.HasValue() ? "" : Picked.Failure().code_.c_str());
        QCOMPARE(Read(Selected.filePath("1.bin")), Contents[1]); QVERIFY(!QFileInfo::exists(Selected.filePath("0.bin")));
        auto Stream = Backend->OpenReadSession(Path.toStdString(), Ordinals, Context); QVERIFY(Stream.HasValue());
        for (const auto I : Ordinals) {
            QCOMPARE(Read(Batch.filePath(QString::number(I) + ".bin")), Contents[I]);
            QByteArray Bytes;
            for (;;) {
                auto Chunk = Stream.Value()->Read(I, 257, Context); QVERIFY2(Chunk.HasValue(), Chunk.HasValue() ? "" : Chunk.Failure().code_.c_str());
                Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size()));
                if (Chunk.Value().eof_) break;
                QVERIFY(!Chunk.Value().bytes_.empty());
            }
            QCOMPARE(Bytes, Contents[I]);
        }
        Stream.Value().reset();
        // Exercise navigation identity, preview reads and the real copy job,
        // not just the SDK adapter. Equal original names must reach distinct outputs.
        const Locator Root{LocatorKind::Archive, Path.toStdString(), {{"wcx", "/"}}};
        auto Provider = MakeWcxReadProvider({}, Root, {}, Backend);
        auto Cursor = Provider->Enumerate(Root, Context).get(); QVERIFY(Cursor.HasValue());
        auto Page = Cursor.Value()->Next(32, Context).get(); QVERIFY(Page.HasValue()); Cursor.Value().reset();
        hc::operations::FileOperationRequest Request;
        Request.destination_ = {LocatorKind::Local, Copied.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
        for (uint32_t I = 0; I < Headers.size(); ++I) {
            auto At = Root; At.nesting_.back().entry_ = '/' + Headers[I].name_;
            auto Entry = Provider->Resolve(At, Context).get(); QVERIFY(Entry.HasValue());
            QCOMPARE(Entry.Value().hints_.at("ordinal"), std::to_string(I));
            auto Reader = Provider->OpenRead(Entry.Value().id_, Context).get(); QVERIFY(Reader.HasValue());
            QByteArray Bytes;
            for (;;) { auto Chunk = Reader.Value()->Read(257, Context).get(); QVERIFY(Chunk.HasValue());
                Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size()));
                if (Chunk.Value().eof_) break; QVERIFY(!Chunk.Value().bytes_.empty()); }
            QCOMPARE(Bytes, Contents[I]); Reader.Value().reset();
            Request.sources_.push_back({Entry.Value(), Provider, {}});
        }
        auto Prepared = hc::operations::PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        hc::operations::JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
        const auto Result = Job.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == hc::operations::JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "incomplete NSIS extraction");
        QVERIFY(Result.cleanupErrors_.empty());
        for (uint32_t I = 0; I < Headers.size(); ++I)
            QCOMPARE(Read(Copied.filePath(QFileInfo(QString::fromStdString(Headers[I].name_)).fileName())), Contents[I]);
        auto Tested = Backend->Enumerate(Path.toStdString(), true, Context); QVERIFY(Tested.HasValue());
        auto Verified = Tested.Value()->Next(32, Context); QVERIFY(Verified.HasValue()); Tested.Value().reset();
        auto Changed = Backend->Update({Path.toStdString(), Input.path().toStdString(), {}, {Headers[0].name_}}, Context);
        QVERIFY(!Changed.HasValue()); QCOMPARE(Changed.Failure().category_, ErrorCategory::Unsupported);
        QCOMPARE(Read(Path), Installer);
    }
    void smbArchiveMetadata() {
        using namespace hc::operations;
        const auto Target = qEnvironmentVariable("HC_SMB_EXTRACT_ROOT");
        if (Target.isEmpty()) QSKIP("Explicit owned SMB test path required");
        QVERIFY(QFileInfo::exists(QDir(Target).filePath(".hc-benchmark-owner.json")));
        QTemporaryDir Input, Output(QDir(Target).filePath("metadata-XXXXXX")); QVERIFY(Input.isValid()); QVERIFY(Output.isValid());
        const QByteArray Payload(4096, 'm');
        for (const auto& Name : {QString("normal.bin"), QString("protected.bin")}) {
            const auto Path = QDir::toNativeSeparators(Input.filePath(Name)); QVERIFY(Put(Path, Payload));
            const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(File != INVALID_HANDLE_VALUE); const auto Ticks = uint64_t(1577934246000LL + 11644473600000LL) * 10000;
            FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)}; const auto Timed = SetFileTime(File, nullptr, nullptr, &Time); CloseHandle(File); QVERIFY(Timed);
            QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()), Name == "normal.bin" ? FILE_ATTRIBUTE_NORMAL : FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_ARCHIVE));
        }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const auto Archive = Input.filePath("metadata.zip"); ArchiveUpdate Create;
        Create.archive_ = Archive.toStdString(); Create.inputDirectory_ = Input.path().toStdString(); Create.add_ = {"normal.bin", "protected.bin"}; Create.creation_ = ArchiveCreationOptions{};
        QVERIFY(Backend->Update(std::move(Create), {}).HasValue());
        for (const auto& Name : {QString("normal.bin"), QString("protected.bin")}) {
            const auto Path = QDir::toNativeSeparators(Input.filePath(Name)); QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_ATTRIBUTE_NORMAL));
        }
        const Locator Root{LocatorKind::Archive, Archive.toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, {}, Backend); auto Listed = Reader->Enumerate(Root, {}).get(); QVERIFY(Listed.HasValue());
        auto Page = Listed.Value()->Next(16, {}).get(); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(2));
        auto Entries = Page.Value().entries_; Listed.Value().reset();
        FileOperationRequest Request; Request.destination_ = {LocatorKind::Smb, Output.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb));
        for (const auto& Entry : Entries) Request.sources_.push_back({Entry, Reader, {}});
        OperationContext Context; Context.flushFileContents_ = false;
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
        const auto Result = Job.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "incomplete extraction"); QVERIFY(Result.cleanupErrors_.empty());
        for (const auto& Entry : Entries) {
            const auto Path = QDir::toNativeSeparators(Output.filePath(QString::fromStdString(Entry.name_)));
            QCOMPARE(Read(Path), Payload);
            const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            QVERIFY(File != INVALID_HANDLE_VALUE); BY_HANDLE_FILE_INFORMATION Info{}; const auto Queried = GetFileInformationByHandle(File, &Info); CloseHandle(File); QVERIFY(Queried);
            constexpr DWORD Mask = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_SYSTEM;
            QCOMPARE(Info.dwFileAttributes & Mask, DWORD(Entry.attributes_ & Mask));
            const auto Ticks = (uint64_t(Info.ftLastWriteTime.dwHighDateTime) << 32) | Info.ftLastWriteTime.dwLowDateTime;
            QCOMPARE(qint64(Ticks / 10000) - 11644473600000LL, qint64(Entry.modifiedUtcMs_));
            if (Entry.name_ == "protected.bin") QVERIFY(Entry.attributes_ & FILE_ATTRIBUTE_READONLY);
            QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_ATTRIBUTE_NORMAL));
        }
    }
    void smbExtractionCancellation() {
        using namespace hc::operations;
        const auto Source = qEnvironmentVariable("HC_SMB_EXTRACT_ARCHIVE");
        const auto Target = qEnvironmentVariable("HC_SMB_EXTRACT_ROOT");
        if (Source.isEmpty() || Target.isEmpty()) QSKIP("Explicit owned SMB archive paths required");
        QVERIFY(QFileInfo::exists(QDir(Target).filePath(".hc-benchmark-owner.json")));
        QTemporaryDir Output(QDir(Target).filePath("cancel-XXXXXX")); QVERIFY(Output.isValid());
        const auto Existing = Output.filePath("file-0000.bin"); QVERIFY(Put(Existing, "existing destination"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const Locator Root{LocatorKind::Archive, Source.toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, {}, Backend); auto Entry = Reader->Resolve({LocatorKind::Archive, Source.toStdString(), {{"wcx", "/file-0000.bin"}}}, {}).get();
        QVERIFY(Entry.HasValue()); QVERIFY(Entry.Value().size_ >= 256 * 1024 * 1024);
        FileOperationRequest Request; Request.sources_.push_back({Entry.Value(), Reader, {}});
        Request.destination_ = {LocatorKind::Smb, Output.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb)); Request.conflict_ = ConflictPolicy::Replace;
        OperationContext Context; Context.flushFileContents_ = false;
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QElapsedTimer Clock; Clock.start();
        while (Clock.elapsed() < 30000) {
            const auto Snapshot = Scheduler.Snapshot(Job.Value().id_); QVERIFY(Snapshot.HasValue());
            if (Snapshot.Value().progress_.bytesDone_ >= 1024 * 1024) break;
            QTest::qWait(1);
        }
        QVERIFY(Clock.elapsed() < 30000); QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
        const auto Result = Job.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Cancelled); QVERIFY(Result.cleanupErrors_.empty());
        QCOMPARE(Read(Existing), QByteArray("existing destination"));
        QCOMPARE(QDir(Output.path()).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot), QStringList{"file-0000.bin"});
        const auto Parent = QDir::toNativeSeparators(Output.path()); const auto Renamed = Parent + "-renamed";
        QVERIFY(MoveFileW(reinterpret_cast<LPCWSTR>(Parent.utf16()), reinterpret_cast<LPCWSTR>(Renamed.utf16())));
        QVERIFY(MoveFileW(reinterpret_cast<LPCWSTR>(Renamed.utf16()), reinterpret_cast<LPCWSTR>(Parent.utf16())));
    }
    void smbPanelDirectoryMetadata() {
        const auto Path = qEnvironmentVariable("HC_SMB_PANEL_DIRECTORY");
        if (Path.isEmpty()) QSKIP("Set HC_SMB_PANEL_DIRECTORY to check a real SMB listing");
        auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        OperationContext Context; Context.freshEnumerationMetadata_ = true;
        Context.allowUnavailableChildMetadata_ = true;
        QElapsedTimer Clock; Clock.start();
        auto Cursor = Reader->Enumerate({LocatorKind::Smb, Path.toStdString()}, Context).get();
        QVERIFY2(Cursor.HasValue(), Cursor.HasValue() ? "" : Cursor.Failure().code_.c_str());
        const auto Elapsed = Clock.elapsed();
        size_t Count = 0;
        for (;;) {
            auto Page = Cursor.Value()->Next(256, Context).get(); QVERIFY(Page.HasValue());
            for (const auto& Entry : Page.Value().entries_) {
                ++Count;
                if (!Entry.id_.revision_) continue;
                auto Fresh = Reader->Stat(Entry.id_, Context).get();
                QVERIFY2(Fresh.HasValue(), Entry.name_.c_str());
                QCOMPARE(Fresh.Value().name_, Entry.name_);
            }
            if (Page.Value().end_) break;
        }
        qInfo() << "SMB panel enumeration (ms)" << Elapsed << "entries" << Count;
    }
    void smbArchiveSelectionToLocal() {
        using namespace hc::operations;
        const auto Source = qEnvironmentVariable("HC_SMB_SELECTION_ARCHIVE");
        if (Source.isEmpty()) QSKIP("Set HC_SMB_SELECTION_ARCHIVE to measure a selected archive folder");
        const Locator Folder{LocatorKind::Archive, Source.toStdString(),
            {{"wcx", qEnvironmentVariable("HC_SMB_SELECTION_FOLDER", "/").toStdString()}}};
        auto Root = Folder; Root.nesting_.back().entry_ = "/";
        auto Reader = MakeWcxReadProvider({}, Root, {}, MakeApprovedWcxBackend(BuiltinSevenZipOptions()));
        auto Cursor = Reader->Enumerate(Folder, {}).get();
        QVERIFY2(Cursor.HasValue(), Cursor.HasValue() ? "" : Cursor.Failure().code_.c_str());
        QTemporaryDir Output; QVERIFY(Output.isValid());
        FileOperationRequest Request;
        Request.destination_ = {LocatorKind::Local, Output.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
        for (;;) {
            auto Page = Cursor.Value()->Next(256, {}).get(); QVERIFY(Page.HasValue());
            for (auto& Entry : Page.Value().entries_) Request.sources_.push_back({std::move(Entry), Reader, {}});
            if (Page.Value().end_) break;
        }
        QVERIFY(!Request.sources_.empty());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        QElapsedTimer Clock; Clock.start();
        OperationContext Context; Context.providerInteractions_ = true;
        auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context); QVERIFY(Job.HasValue());
        qint64 FirstBytesMs = -1;
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
            auto Snapshot = Scheduler.Snapshot(Job.Value().id_); QVERIFY(Snapshot.HasValue());
            if (FirstBytesMs < 0 && Snapshot.Value().progress_.bytesDone_) FirstBytesMs = Clock.elapsed();
            if (Clock.elapsed() > 600000) Scheduler.Cancel(Job.Value().id_);
        }
        const auto Final = Job.Value().completion_.get();
        QVERIFY2(Final.snapshot_.state_ == JobState::Completed, Final.snapshot_.error_ ? Final.snapshot_.error_->code_.c_str() : "incomplete");
        const auto Elapsed = Clock.elapsed();
        uint64_t OutputBytes = 0;
        QDirIterator It(Output.path(), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (It.hasNext()) { It.next(); OutputBytes += uint64_t(It.fileInfo().size()); }
        QCOMPARE(OutputBytes, Final.snapshot_.progress_.bytesDone_);
        qInfo() << "First copied bytes (ms)" << FirstBytesMs << "total (ms)" << Elapsed
                << "bytes" << Final.snapshot_.progress_.bytesDone_;
    }
    void smbExtractionBenchmark() {
        using namespace hc::operations;
        const auto Source = qEnvironmentVariable("HC_SMB_EXTRACT_ARCHIVE");
        const auto Target = qEnvironmentVariable("HC_SMB_EXTRACT_ROOT");
        const auto Metrics = qEnvironmentVariable("HC_SMB_EXTRACT_METRICS");
        if (Source.isEmpty() || Target.isEmpty() || Metrics.isEmpty()) QSKIP("Explicit owned SMB benchmark paths required");
        QVERIFY(Target.startsWith("\\\\"));
        QVERIFY(QFileInfo::exists(QDir(Target).filePath(".hc-benchmark-owner.json")));
        const auto Manifest = QJsonDocument::fromJson(Read(Source + ".json")).object();
        QVERIFY(!Manifest.isEmpty());
        const auto SourceInfo = QFileInfo(Source);
        const auto SourceSize = SourceInfo.size(); const auto SourceTime = SourceInfo.lastModified();
        const auto SourceHash = QCryptographicHash::hash(Read(Source), QCryptographicHash::Sha256);
        QTemporaryDir Output(QDir(Target).filePath("extract-XXXXXX")); QVERIFY(Output.isValid());
        QElapsedTimer EndToEnd;
        EndToEnd.start();
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const Locator Root{LocatorKind::Archive, Source.toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, {}, Backend);
        auto Listed = Reader->Enumerate(Root, {}).get(); QVERIFY(Listed.HasValue());
        FileOperationRequest Request; Request.destination_ = {LocatorKind::Smb, Output.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb));
        Request.copyOptions_.metadata_ = true; Request.conflict_ = ConflictPolicy::Replace;
        for (;;) {
            auto Page = Listed.Value()->Next(256, {}).get(); QVERIFY(Page.HasValue());
            for (auto& Entry : Page.Value().entries_) Request.sources_.push_back({std::move(Entry), Reader, {}});
            if (Page.Value().end_) break;
        }
        Listed.Value().reset();
        OperationContext Context; Context.flushFileContents_ = false;
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        hc::operations::OperationMetrics::Instance().Reset(true); QElapsedTimer Clock; Clock.start();
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready && Clock.elapsed() < 600000)
            QCoreApplication::processEvents();
        if (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) Scheduler.Cancel(Job.Value().id_);
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
        const auto Result = Job.Value().completion_.get(); const auto Wall = Clock.elapsed();
        const auto TotalMs = EndToEnd.elapsed();
        QVERIFY(OperationMetrics::Instance().Save(Metrics, Wall));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "incomplete extraction");
        QVERIFY2(Result.cleanupErrors_.empty(), Result.cleanupErrors_.empty() ? "" : Result.cleanupErrors_.front().code_.c_str());
        std::uint64_t Bytes = 0; qsizetype Files = 0;
        QElapsedTimer Drain; Drain.start();
        for (auto It = Manifest.begin(); It != Manifest.end(); ++It) {
            const auto Path = QDir::toNativeSeparators(QDir(Output.path()).filePath(It.key()));
            const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(File != INVALID_HANDLE_VALUE); const auto Flushed = FlushFileBuffers(File); CloseHandle(File); QVERIFY(Flushed);
        }
        const auto DrainMs = Drain.elapsed();
        for (auto It = Manifest.begin(); It != Manifest.end(); ++It) {
            QFile File(QDir(Output.path()).filePath(It.key())); QVERIFY(File.open(QIODevice::ReadOnly));
            QCryptographicHash Hash(QCryptographicHash::Sha256); QVERIFY(Hash.addData(&File));
            QCOMPARE(QString::fromLatin1(Hash.result().toHex()), It.value().toObject()["sha256"].toString());
            QCOMPARE(File.size(), It.value().toObject()["bytes"].toInteger()); Bytes += File.size(); ++Files;
        }
        QCOMPARE(QFileInfo(Source).size(), SourceSize); QCOMPARE(QFileInfo(Source).lastModified(), SourceTime);
        QCOMPARE(QCryptographicHash::hash(Read(Source), QCryptographicHash::Sha256), SourceHash);
        auto Summary = QJsonDocument(QJsonObject{{"wallMs", Wall}, {"enumerationThroughCompletionMs", TotalMs}, {"drainMs", DrainMs}, {"bytes", qint64(Bytes)}, {"files", Files},
            {"source", Source}, {"sourceSha256", QString::fromLatin1(SourceHash.toHex())}, {"target", Target}}).toJson();
        Summary.replace("\n", "\r\n");
        QVERIFY(Put(Metrics + ".summary.json", Summary));
        qInfo().noquote() << Summary;
    }
private:
    static QByteArray RandomBytes(qsizetype Size, quint32 Seed) {
        QByteArray Out(Size, Qt::Uninitialized); quint32 State = Seed * 2654435761u + 1;
        for (auto& Byte : Out) { State = State * 1664525u + 1013904223u; Byte = char(State >> 24); } return Out;
    }
    static std::vector<remoteZip::Entry> RemoteEntries() {
        using remoteZip::Numbers;
        std::vector<remoteZip::Entry> Out;
        const auto Add = [&](QByteArray Name, qsizetype Size) -> remoteZip::Entry& { remoteZip::Entry E; E.name_ = std::move(Name); E.payload_ = RandomBytes(Size, quint32(Out.size())); Out.push_back(std::move(E)); return Out.back(); };
        Add("first.bin", 400000);
        auto& Korean = Add(QStringLiteral("자료/보고서.bin").toUtf8(), 310001); Korean.flags_ = 0x800; Korean.comment_ = QStringLiteral("설명").toUtf8();
        Add(QByteArray::fromHex("c7d1b1db2e62696e"), 280003); // CP949 without the UTF-8 flag
        auto& Times = Add("times.bin", 350007);
        const auto Ntfs = Numbers({{2, 0x000a}, {2, 32}, {4, 0}, {2, 1}, {2, 24}, {8, 134000000000000000ULL}, {8, 134000100000000000ULL}, {8, 134000200000000000ULL}});
        Times.localExtra_ = Ntfs; Times.centralExtra_ = Ntfs; Times.comment_ = "with times";
        auto& Unix = Add("unix.sh", 260000); Unix.madeBy_ = (3 << 8) | 30; Unix.attributes_ = 0100755u << 16;
        Unix.localExtra_ = Numbers({{2, 0x5455}, {2, 9}, {1, 3}, {4, 1776900000}, {4, 1776900100}}); Unix.centralExtra_ = Numbers({{2, 0x5455}, {2, 5}, {1, 3}, {4, 1776900000}});
        Add("streamed.bin", 330000).descriptor_ = true;
        auto& Hidden = Add("hidden.bin", 270000); Hidden.attributes_ = 0x23;
        Add("empty.txt", 0);
        auto& Folder = Add("folder/", 0); Folder.attributes_ = 0x10;
        Add("folder/a.bin", 410000); Add("folder/sub/b.bin", 390000);
        for (int I = 0; I < 6; ++I) Add("plain-" + QByteArray::number(I) + ".bin", 300000 + I);
        Add("last.bin", 200000);
        return Out;
    }
    struct RemoteChange { ArchiveChangeKind kind_; QString path_, target_; QByteArray content_; };
    // Applies the changes like the application does. Empty: success.
    static QString RemoteEdit(const QString& Archive, const QString& Scratch, const std::vector<RemoteChange>& Edits, OperationContext Context,
        std::shared_ptr<IWritableStorage> Writer = {}, const std::function<void()>& BeforeCommit = {}) {
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        Locator Root{LocatorKind::Archive, QDir::toNativeSeparators(Archive).toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, Scratch.toStdString(), Backend); auto Local = MakeNativeReadProvider(LocatorKind::Local);
        std::vector<ArchiveChange> Changes; int Index = 0;
        for (const auto& Edit : Edits) {
            ArchiveChange Change; Change.kind_ = Edit.kind_; Change.path_ = Edit.path_.toStdString(); Change.target_ = Edit.target_.toStdString();
            auto At = Root; At.nesting_.back().entry_ = Change.path_; const auto Entry = Reader->Resolve(At, {}).get();
            if (Edit.kind_ == ArchiveChangeKind::Put) {
                const auto Path = QDir(Scratch).filePath("input-" + QString::number(Index++)); if (!Put(Path, Edit.content_)) return "fixture";
                { QFile Time(Path); if (!Time.open(QIODevice::ReadWrite) || !Time.setFileTime(QDateTime(QDate(2026, 5, 4), QTime(3, 2, 10)), QFileDevice::FileModificationTime)) return "fixture"; }
                const auto Input = Local->Resolve({LocatorKind::Local, QDir::toNativeSeparators(Path).toStdString()}, {}).get(); if (!Input.HasValue()) return "input";
                Change.content_ = std::make_shared<ProviderContentSource>(Local, Input.Value());
                if (Entry.HasValue()) Change.destination_ = {true, Entry.Value().id_.revision_};
            } else if (Edit.kind_ != ArchiveChangeKind::MakeDirectory) {
                if (!Entry.HasValue()) return "missing " + QString::fromStdString(Entry.Failure().code_);
                Change.source_ = Entry.Value().id_;
            }
            Changes.push_back(std::move(Change));
        }
        auto Session = BeginWcxMutation({}, Root, Reader, Scratch.toStdString(), {}, Context, std::move(Writer), Backend);
        if (!Session.HasValue()) return QString::fromStdString(Session.Failure().code_);
        auto Prepared = Session.Value()->Prepare(std::move(Changes), Context); if (!Prepared.HasValue()) return QString::fromStdString(Prepared.Failure().code_);
        if (BeforeCommit) BeforeCommit();
        auto Done = Session.Value()->Commit(Context); return Done.HasValue() ? QString{} : QString::fromStdString(Done.Failure().code_);
    }
    // 7-Zip's own description of every entry, without its position in the file.
    QMap<QString, QStringList> Described(const QString& Archive) const {
        QProcess Process; Process.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"), {"l", "-slt", "-sccUTF-8", QDir::toNativeSeparators(Archive)});
        QMap<QString, QStringList> Out; if (!Process.waitForFinished(60000) || Process.exitCode()) return Out;
        for (const auto& Block : QString::fromUtf8(Process.readAllStandardOutput()).section("----------", 1).split("\r\n\r\n", Qt::SkipEmptyParts)) {
            auto Lines = Block.trimmed().split("\r\n"); Lines.removeIf([](const QString& Line) { return Line.startsWith("Offset = ") || Line.startsWith("Volume Index = "); });
            if (Lines.front().startsWith("Path = ")) Out.insert(Lines.front().mid(7), Lines);
        }
        return Out;
    }
    int SevenZip(const QStringList& Arguments) const {
        QProcess Process; Process.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"), Arguments);
        return Process.waitForFinished(120000) ? Process.exitCode() : -1;
    }
    static qint64 ServerCopies(const QString& Folder) {
        const auto Path = QDir(Folder).filePath("metrics.json"); hc::operations::OperationMetrics::Instance().Save(Path, 0);
        return QJsonDocument::fromJson(Read(Path)).object()["metrics"].toObject()["native.append-from-server"].toObject()["count"].toInteger();
    }
private slots:
    void remoteZipEdit_data() {
        QTest::addColumn<bool>("OnServer");
        for (const char* Name : {"delete-first", "delete-middle", "delete-last", "delete-scattered", "delete-folder", "rename-file", "rename-korean", "rename-legacy",
                 "rename-folder", "rename-streamed", "rename-commented", "rename-times", "batch-rename", "add-file", "add-nested", "make-folder", "replace", "replace-times", "replace-unix", "mixed"})
            QTest::newRow(Name) << true;
        // Nothing is left to copy after "delete-all".
        for (const char* Name : {"delete-all", "setting-off", "small", "apk", "zipx", "encrypted", "signed-jar", "aligned", "orphan-data", "leading-data", "legacy-comment", "recovery-journal", "many-renames"})
            QTest::newRow(Name) << false;
    }
    void remoteZipEdit() {
        using Kind = ArchiveChangeKind;
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT"); if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QFETCH(bool, OnServer); const auto Scenario = QString::fromLatin1(QTest::currentDataTag());
        QTemporaryDir Remote(QDir(Share).filePath("hc-zip-XXXXXX")), Local; QVERIFY(Remote.isValid() && Local.isValid());
        auto Entries = RemoteEntries(); const auto Fresh = RandomBytes(150000, 99);
        const std::map<QString, std::vector<RemoteChange>> Plans{
            {"delete-first", {{Kind::Remove, "/first.bin"}}}, {"delete-last", {{Kind::Remove, "/last.bin"}}},
            {"delete-scattered", {{Kind::Remove, "/times.bin"}, {Kind::Remove, "/streamed.bin"}, {Kind::Remove, "/empty.txt"}, {Kind::Remove, "/plain-3.bin"}}},
            {"delete-folder", {{Kind::Remove, "/folder"}}}, {"rename-file", {{Kind::Rename, "/plain-2.bin", "/moved/other.bin"}}},
            {"rename-korean", {{Kind::Rename, "/plain-1.bin", QStringLiteral("/새 이름.bin")}}}, {"rename-folder", {{Kind::Rename, "/folder", "/renamed"}}},
            {"rename-streamed", {{Kind::Rename, "/streamed.bin", "/streamed-2.bin"}}}, {"rename-commented", {{Kind::Rename, QStringLiteral("/자료/보고서.bin"), QStringLiteral("/자료/새 보고서.bin")}}},
            {"rename-times", {{Kind::Rename, "/times.bin", "/a.bin"}, {Kind::Rename, "/unix.sh", "/b.sh"}, {Kind::Rename, "/hidden.bin", "/c.bin"}}},
            {"batch-rename", {{Kind::BatchRename, "/plain-0.bin", "/plain-1.bin"}, {Kind::BatchRename, "/plain-1.bin", "/plain-0.bin"}, {Kind::BatchRename, "/folder", "/dir"}}},
            {"add-file", {{Kind::Put, "/added.bin", {}, Fresh}}}, {"add-nested", {{Kind::Put, "/new/deep/added.txt", {}, "text"}, {Kind::Put, QStringLiteral("/folder/추가.bin"), {}, Fresh}}},
            {"make-folder", {{Kind::MakeDirectory, "/made"}}}, {"replace", {{Kind::Put, "/plain-4.bin", {}, Fresh}}}, {"replace-times", {{Kind::Put, "/times.bin", {}, Fresh}}}, {"replace-unix", {{Kind::Put, "/unix.sh", {}, Fresh}}},
            {"mixed", {{Kind::Remove, "/plain-0.bin"}, {Kind::Rename, "/folder", "/moved"}, {Kind::Put, "/added.bin", {}, Fresh}, {Kind::Put, "/first.bin", {}, "short"}, {Kind::MakeDirectory, "/made"}}},
            {"legacy-comment", {{Kind::Rename, "/plain-1.bin", QStringLiteral("/새 이름.bin")}}},
        };
        std::vector<RemoteChange> Changes{{Kind::Remove, "/plain-2.bin"}};
        if (Plans.contains(Scenario)) Changes = Plans.at(Scenario);
        auto Name = QString("fixture.zip");
        if (Scenario == "small") for (auto& E : Entries) E.payload_.truncate(1000);
        if (Scenario == "apk") Name = "fixture.apk";
        if (Scenario == "zipx") Name = "fixture.zipx";
        if (Scenario == "signed-jar") Entries[3].name_ = "META-INF/CERT.SF";
        if (Scenario == "aligned") Entries[3].localExtra_ = Entries[3].centralExtra_ = remoteZip::Numbers({{2, 0xd935}, {2, 2}, {2, 4}});
        if (Scenario == "orphan-data") Entries[5].gap_ = RandomBytes(200000, 5);
        if (Scenario == "legacy-comment") for (auto& E : Entries) if (E.name_ == "plain-1.bin") E.comment_ = QByteArray::fromHex("c7d1b1db");
        if (Scenario == "many-renames") for (int I = 0; I < 200; ++I) { remoteZip::Entry E; E.name_ = "many/" + QByteArray::number(I); E.payload_ = "x"; Entries.push_back(E); }
        if (Scenario == "many-renames") Changes = {{Kind::Rename, "/many", "/other"}};
        const auto Original = Local.filePath(Name);
        if (Scenario == "encrypted") { QVERIFY(Put(Local.filePath("plain-2.bin"), RandomBytes(2000000, 3)) && Put(Local.filePath("keep.bin"), "keep")); QCOMPARE(SevenZip({"a", "-tzip", "-psecret", Original, Local.filePath("plain-2.bin"), Local.filePath("keep.bin")}), 0); }
        else QVERIFY(Put(Original, remoteZip::Write(Entries, "archive comment", Scenario == "leading-data" ? RandomBytes(5000, 77) : QByteArray())));
        if (Scenario == "delete-all" || Scenario == "rename-legacy") {
            // The decoded legacy name depends on the code page of this computer.
            auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Listed = Backend->Enumerate(Original.toStdString(), false, {}); QVERIFY(Listed.HasValue());
            auto Page = Listed.Value()->Next(64, {}); QVERIFY(Page.HasValue()); const auto Legacy = "/" + QString::fromStdString(Page.Value().entries_[2].name_);
            if (Scenario == "rename-legacy") Changes = {{Kind::Rename, Legacy, QStringLiteral("/한글 2.bin")}};
            if (Scenario == "delete-all") { Changes.clear(); for (const auto& E : Page.Value().entries_) if (!E.name_.starts_with("folder")) Changes.push_back({Kind::Remove, "/" + QString::fromStdString(E.name_)}); Changes.push_back({Kind::Remove, "/folder"}); }
        }
        const auto Before = Read(Original); const auto Earlier = Described(Original).keys(); QMap<QString, QStringList> Results[2]; QString Codes[2]; QByteArray Bytes[2];
        for (const bool Server : {false, true}) {
            const auto Folder = Remote.filePath(Server ? "server" : "ordinary"), Archive = Folder + "/" + Name; QVERIFY(QDir().mkpath(Folder));
            QVERIFY(Put(Archive, Before)); QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Archive).utf16()), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
            QTemporaryDir Scratch; auto Context = PasswordContext("secret"); Context.serverSideCopy_ = Server && Scenario != "setting-off";
            if (Scenario == "recovery-journal") Context.writeCheckpoint_ = [](const WriteRecoveryRecord&, std::optional<std::uint64_t>) -> Result<std::uint64_t> { return std::uint64_t(1); };
            hc::operations::OperationMetrics::Instance().Reset(true);
            const auto Plan = std::make_shared<remoteZip::Fault>();
            const auto Writer = std::make_shared<remoteZip::FaultyWriter>(MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb)), Plan);
            Codes[Server] = RemoteEdit(Archive, Scratch.path(), Changes, Context, Writer);
            const auto Copies = ServerCopies(Local.path());
            // One session: the result was not built again with the ordinary path.
            QVERIFY2((Copies > 0) == (Server && OnServer) && (!OnServer || (Plan->sessions_ == 1 && !Plan->aborted_)),
                qPrintable(QString("%1 server copies, %2 sessions, result '%3'").arg(Copies).arg(Plan->sessions_).arg(Codes[Server])));
            QCOMPARE(QDir(Folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot), QStringList{Name});
            QCOMPARE(GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Archive).utf16())) & FILE_ATTRIBUTE_HIDDEN, DWORD(FILE_ATTRIBUTE_HIDDEN));
            Bytes[Server] = Read(Archive); if (Codes[Server].isEmpty()) QCOMPARE(SevenZip({"t", "-psecret", QDir::toNativeSeparators(Archive)}), 0);
            Results[Server] = Described(Archive);
            // The ordinary path writes a renamed member without its data descriptor.
            if (Scenario == "rename-streamed") Results[Server]["streamed-2.bin"].replaceInStrings("Characteristics = Descriptor", "Characteristics = ");
            // A new folder has the time of the edit.
            for (auto Item = Results[Server].begin(); Item != Results[Server].end(); ++Item)
                if (!Earlier.contains(Item.key()) && Item->contains("Folder = +")) Item->removeIf([](const QString& Line) { return Line.startsWith("Modified = "); });
        }
        QCOMPARE(Codes[1], Codes[0]);
        if (OnServer) QCOMPARE(Codes[1], QString{});
        if (!Codes[1].isEmpty()) { QVERIFY(Bytes[1] == Before); return; }
        QVERIFY(Bytes[1] != Before); QVERIFY(Bytes[1].endsWith("archive comment") || Scenario == "encrypted");
        QCOMPARE(Results[1].keys(), Results[0].keys());
        for (const auto& Key : Results[0].keys()) QCOMPARE(Results[1][Key].join('\n'), Results[0][Key].join('\n'));
        if (Scenario != "delete-all") QVERIFY(!Results[1].isEmpty());
    }
    void remoteZipLimits_data() {
        QTest::addColumn<int>("Entries"); QTest::addColumn<qint64>("Bytes");
        QTest::newRow("entries-10000") << 10000 << qint64(0);
        QTest::newRow("entries-70000") << 70000 << qint64(0);
        QTest::newRow("over-4-gib") << 3 << (Q_INT64_C(1) << 32) + 5000;
    }
    // Both limits of the original ZIP format, and requests which do not grow with
    // the entries. HC_TEST_LARGE_ZIP names a folder of a share and keeps the results.
    void remoteZipLimits() {
        QFETCH(int, Entries); QFETCH(qint64, Bytes);
        const auto Row = QString::fromLatin1(QTest::currentDataTag()); const bool Small = Row == "entries-10000"; const auto Kept = qEnvironmentVariable("HC_TEST_LARGE_ZIP");
        const auto Share = Small ? qEnvironmentVariable("HC_ADS_SMB_ROOT") : Kept; if (Share.isEmpty()) QSKIP("Requires a writable SMB folder; see HC_TEST_LARGE_ZIP");
        QTemporaryDir Remote(QDir(Share).filePath("hc-zip-XXXXXX")), Local, Scratch; QVERIFY(Remote.isValid() && Local.isValid() && Scratch.isValid());
        const auto Archive = Remote.filePath("fixture.zip"), Native = QDir::toNativeSeparators(Archive);
        if (Bytes) {
            QVERIFY(Put(Local.filePath("a.bin"), RandomBytes(70000, 1)) && Put(Local.filePath("c.bin"), RandomBytes(80000, 2)));
            QFile Large(Local.filePath("b.bin")); QVERIFY(Large.open(QIODevice::WriteOnly) && Large.resize(Bytes)); Large.close();
            QCOMPARE(SevenZip({"a", "-tzip", "-mx0", Native, Local.filePath("a.bin"), Local.filePath("b.bin"), Local.filePath("c.bin")}), 0); QVERIFY(QFile::remove(Large.fileName()));
        } else {
            std::vector<remoteZip::Entry> List(size_t(Entries), remoteZip::Entry{});
            for (int I = 0; I < Entries; ++I) { List[size_t(I)].name_ = QString("file-%1.bin").arg(I, 6, 10, QChar('0')).toLatin1(); List[size_t(I)].payload_ = QByteArray(200, char('a' + I % 26)); }
            QVERIFY(Put(Archive, remoteZip::Write(List)));
        }
        const auto Removed = Bytes ? QString("/a.bin") : QString("/file-000005.bin");
        OperationContext Context; Context.serverSideCopy_ = true; hc::operations::OperationMetrics::Instance().Reset(true);
        QCOMPARE(RemoteEdit(Archive, Scratch.path(), {{ArchiveChangeKind::Remove, Removed}}, Context), QString{});
        const auto Path = Local.filePath("metrics.json"); QVERIFY(hc::operations::OperationMetrics::Instance().Save(Path, 0));
        const auto Metrics = QJsonDocument::fromJson(Read(Path)).object()["metrics"].toObject();
        const auto Count = [&](const char* Name) { return Metrics[Name].toObject()["count"].toInteger(); };
        qInfo().noquote() << Row << "server copies" << Count("native.append-from-server") << "reads" << Count("native.read.io") << "writes" << Count("native.append");
        QVERIFY(Count("native.append-from-server") > 0 && Count("native.append-from-server") <= 2 + QFileInfo(Archive).size() / (1024 * 1024));
        // The directory is read in pieces of 1 MiB, never one request for each entry.
        QVERIFY2(Count("native.read.io") <= 20 + Entries / 1000, qPrintable(QString::number(Count("native.read.io"))));
        QCOMPARE(SevenZip({"t", Native}), 0); QCOMPARE(int(Described(Archive).size()), Entries - 1);
        if (!Small) { QVERIFY(QFile::remove(QDir(Kept).filePath(Row + ".zip")) || !QFile::exists(QDir(Kept).filePath(Row + ".zip"))); QVERIFY(QFile::rename(Archive, QDir(Kept).filePath(Row + ".zip"))); }
    }
    void remoteZipEditFaults_data() {
        QTest::addColumn<int>("Fault"); QTest::addColumn<int>("Request"); QTest::addColumn<QString>("Code");
        using F = remoteZip::Fault::Kind;
        QTest::newRow("refused-first") << int(F::Refuse) << 0 << QString{}; QTest::newRow("refused-later") << int(F::Refuse) << 1 << QString{};
        QTest::newRow("mismatch") << int(F::Mismatch) << 0 << QString{};
        QTest::newRow("disconnected") << int(F::Disconnect) << 1 << QString("win32:64"); QTest::newRow("cancelled") << int(F::Cancel) << 1 << QString("cancelled");
        QTest::newRow("source-changed") << int(F::None) << 0 << QString("revision-changed");
    }
    void remoteZipEditFaults() {
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT"); if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QFETCH(int, Fault); QFETCH(int, Request); QFETCH(QString, Code);
        QTemporaryDir Remote(QDir(Share).filePath("hc-zip-XXXXXX")), Local, Scratch; QVERIFY(Remote.isValid() && Local.isValid() && Scratch.isValid());
        const auto Archive = Remote.filePath("fixture.zip"); auto Before = remoteZip::Write(RemoteEntries()); QVERIFY(Put(Archive, Before));
        const auto Plan = std::make_shared<remoteZip::Fault>(); Plan->kind_ = remoteZip::Fault::Kind(Fault); Plan->request_ = Request;
        OperationContext Context; Context.serverSideCopy_ = true; Context.stopToken_ = Plan->stop_.get_token();
        const auto Writer = std::make_shared<remoteZip::FaultyWriter>(MakeNativeWritableStorage(LocatorKind::Smb, MakeNativeReadProvider(LocatorKind::Smb)), Plan);
        const auto Result = RemoteEdit(Archive, Scratch.path(), {{ArchiveChangeKind::Remove, "/plain-0.bin"}, {ArchiveChangeKind::Rename, "/plain-3.bin", "/other.bin"}, {ArchiveChangeKind::Put, "/added.bin", {}, "added"}}, Context, Writer, [&] {
            if (Code != "revision-changed") return;
            QFile File(Archive); QVERIFY(File.open(QIODevice::ReadWrite)); QVERIFY(File.seek(100)); QCOMPARE(File.write("changed"), 7); File.close(); Before = Read(Archive);
        });
        QVERIFY2(Result == Code, qPrintable(QString("'%1' after %2 requests, %3 sessions, %4 aborted").arg(Result).arg(Plan->requests_).arg(Plan->sessions_).arg(Plan->aborted_)));
        QVERIFY(Plan->requests_ > Request); if (Code == "revision-changed") QCOMPARE(Plan->sessions_, 1);
        QCOMPARE(QDir(Remote.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot), QStringList{"fixture.zip"});
        QCOMPARE(QDir(Scratch.path()).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::System), QStringList{});
        if (!Code.isEmpty()) { QVERIFY(Read(Archive) == Before); return; }
        // A refusal starts again with the ordinary path.
        QCOMPARE(Plan->sessions_, 2); QCOMPARE(SevenZip({"t", QDir::toNativeSeparators(Archive)}), 0);
        const auto Keys = Described(Archive).keys(); QVERIFY(Keys.contains("other.bin") && Keys.contains("added.bin") && !Keys.contains("plain-0.bin") && !Keys.contains("plain-3.bin"));
    }
    void msiBrowse_data() {
        QTest::addColumn<bool>("External"); QTest::addColumn<bool>("Loose");
        QTest::newRow("embedded") << false << false;
        QTest::newRow("external") << true << false;
        QTest::newRow("loose") << false << true;
    }
    void msiBrowse() {
        QFETCH(bool, External); QFETCH(bool, Loose); QTemporaryDir Input, Output, Cache;
        const auto Path = Input.filePath("sample.msi"); QCOMPARE(msiFixture::Create(Path, External, Loose), UINT(ERROR_SUCCESS));
        if (Loose) { QVERIFY(QDir().mkpath(Input.filePath("source/plugins"))); QVERIFY(Put(Input.filePath("source/MyApplication.exe"), "application\n")); QVERIFY(Put(Input.filePath("source/plugins/image.dll"), "plugin\n")); }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listing = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY2(Listing.HasValue(), Listing.HasValue() ? "" : Listing.Failure().code_.c_str());
        std::vector<ArchiveHeader> Headers;
        for (;;) { auto Page = Listing.Value()->Next(1, {}); QVERIFY(Page.HasValue()); for (const auto& H : Page.Value().entries_) Headers.push_back(H); if (Page.Value().end_) break; }
        Listing.Value().reset();
        std::vector<uint32_t> Selected; size_t Raw = 0;
        for (uint32_t I = 0; I < Headers.size(); ++I) {
            const auto& H = Headers[I];
            if (H.virtualRoot_) { Raw = I; QCOMPARE(H.name_, "<Browse>"); QVERIFY2(H.virtualError_.empty(), H.virtualError_.c_str()); QVERIFY(H.directory_); }
            else if (!H.directory_ && H.name_.starts_with("<Browse>/")) Selected.push_back(I);
        }
        QVERIFY(Raw > 3); QCOMPARE(Selected.size(), size_t(2));
        QCOMPARE(Headers[Selected[0]].name_, "<Browse>/MyApplication/MyApplication.exe");
        QCOMPARE(Headers[Selected[1]].name_, "<Browse>/MyApplication/plugins/image.dll");
        auto Batch = Backend->ExtractSelected(Path.toStdString(), Output.path().toStdString(), Selected, {});
        QVERIFY2(Batch.HasValue(), Batch.HasValue() ? "" : Batch.Failure().code_.c_str());
        QCOMPARE(Read(Output.filePath(QString::number(Selected[0]) + ".bin")), QByteArray("application\n"));
        QCOMPARE(Read(Output.filePath(QString::number(Selected[1]) + ".bin")), QByteArray("plugin\n"));
        ArchiveSelectionDigest Digest; for (auto I : Selected) Digest.Add(I, Headers[I]); QCOMPARE(Read(Output.filePath("selection.sha256")), Digest.Result());
        auto Extracted = Backend->Extract(Path.toStdString(), Headers[Selected[1]], Output.filePath("single.dll").toStdString(), {});
        QVERIFY2(Extracted.HasValue(), Extracted.HasValue() ? "" : Extracted.Failure().code_.c_str()); QCOMPARE(Read(Output.filePath("single.dll")), QByteArray("plugin\n"));
        // The original Compound stream remains extractable under its original ordinal.
        if (!External && !Loose) {
            auto Cab = std::find_if(Headers.begin(), Headers.begin() + Raw, [](const auto& H) { return H.name_ == "payload.cab"; }); QVERIFY(Cab != Headers.begin() + Raw);
            QVERIFY(Backend->Extract(Path.toStdString(), *Cab, Output.filePath("raw.cab").toStdString(), {}).HasValue()); QCOMPARE(Read(Output.filePath("raw.cab")), msiFixture::Cabinet());
        }
        Locator Root{LocatorKind::Archive, Path.toStdString(), {{"wcx", "/"}}};
        auto Provider = MakeWcxReadProvider({}, Root, Cache.path().toStdString(), Backend);
        auto RootList = Provider->Enumerate(Root, {}).get(); QVERIFY(RootList.HasValue()); auto RootPage = RootList.Value()->Next(128, {}).get(); QVERIFY(RootPage.HasValue());
        auto Browse = std::find_if(RootPage.Value().entries_.begin(), RootPage.Value().entries_.end(), [](const auto& E) { return E.hints_.contains("virtualArchiveRoot"); }); QVERIFY(Browse != RootPage.Value().entries_.end());
        QCOMPARE(Browse->name_, "Browse"); QCOMPARE(Browse->hints_.at("displayName"), "<Browse>");
        QCOMPARE(Browse->locator_.nesting_.back().entry_, "/" + Browse->name_);
        auto Logical = Provider->Enumerate(Browse->locator_, {}).get(); QVERIFY(Logical.HasValue()); auto Page = Logical.Value()->Next(128, {}).get(); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(1)); QCOMPARE(Page.Value().entries_[0].name_, "MyApplication");
        auto At = Root; At.nesting_.back().entry_ = "/Browse/MyApplication/plugins/image.dll";
        auto Entry = Provider->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        auto Stream = Provider->OpenRead(Entry.Value().id_, {}).get(); QVERIFY2(Stream.HasValue(), Stream.HasValue() ? "" : Stream.Failure().code_.c_str());
        auto Bytes = Stream.Value()->Read(128, {}).get(); QVERIFY(Bytes.HasValue()); QCOMPARE(QByteArray(reinterpret_cast<const char*>(Bytes.Value().bytes_.data()), Bytes.Value().bytes_.size()), QByteArray("plugin\n")); Stream.Value().reset();
        // Selecting Browse has the same extraction coordinator semantics as an archive.
        for (bool Separate : {false, true}) {
            QTemporaryDir Destination; hc::operations::ExtractRequest Request; Request.archives_ = {{*Browse, Provider, {}}}; Request.sourceRoot_ = Root;
            Request.destination_ = {LocatorKind::Local, Destination.path().toStdString()}; Request.writer_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
            Request.separateFolders_ = Separate; Request.readers_ = [Provider](const auto&) { return std::vector<std::shared_ptr<IStorageProvider>>{Provider}; };
            auto Prepared = hc::operations::PrepareExtract(std::move(Request)); QVERIFY(Prepared.HasValue());
            hc::operations::JobStepContext Context; hc::operations::JobState State = hc::operations::JobState::Preparing;
            for (int I = 0; I < 10000; ++I) {
                auto Step = Prepared.Value().task_->Advance(Context); State = Step.next_;
                QVERIFY2(State != hc::operations::JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "extract failed");
                QVERIFY(State != hc::operations::JobState::WaitingForUser);
                Context.committing_ = State == hc::operations::JobState::Committing;
                if (State == hc::operations::JobState::Completed) break;
                QTest::qWait(1); // Allow the asynchronous provider worker to finish.
            }
            QCOMPARE(State, hc::operations::JobState::Completed); QVERIFY(Prepared.Value().task_->Finalize(State).empty());
            const auto Prefix = Separate ? "Browse/" : "";
            QCOMPARE(Read(Destination.filePath(QString(Prefix) + "MyApplication/plugins/image.dll")), QByteArray("plugin\n"));
            QVERIFY(QFileInfo(Destination.filePath(QString(Prefix) + "MyApplication/empty")).isDir());
            QVERIFY(!QFileInfo::exists(Destination.filePath("<Browse>")));
        }
        if (External) {
            QVERIFY(QFile::remove(Input.filePath("payload.cab")));
            QVERIFY(Backend->Enumerate(Path.toStdString(), false, {}).HasValue());
            auto Missing = Backend->Extract(Path.toStdString(), Headers[Selected[0]], Output.filePath("missing").toStdString(), {}); QVERIFY(!Missing.HasValue()); QVERIFY(Missing.Failure().code_.starts_with("msi-source-missing:"));
        }
    }
    void msiInvalidLogicalTree() {
        for (bool Cycle : {false, true}) {
            QTemporaryDir Input; const auto Path = Input.filePath("invalid.msi"); QCOMPARE(msiFixture::Create(Path, false, false, !Cycle, Cycle), UINT(ERROR_SUCCESS));
            auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Listing = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(Listing.HasValue());
            bool Marker = false; for (;;) { auto Page = Listing.Value()->Next(128, {}); QVERIFY(Page.HasValue()); for (const auto& H : Page.Value().entries_) if (H.virtualRoot_) { Marker = true; QVERIFY(!H.virtualError_.empty()); } if (Page.Value().end_) break; } QVERIFY(Marker);
            Locator Root{LocatorKind::Archive, Path.toStdString(), {{"wcx", "/"}}}; auto Provider = MakeWcxReadProvider({}, Root, {}, Backend); QVERIFY(Provider->Enumerate(Root, {}).get().HasValue());
            Root.nesting_.back().entry_ = "/Browse"; auto Failed = Provider->Enumerate(Root, {}).get(); QVERIFY(!Failed.HasValue()); QVERIFY(Failed.Failure().code_.starts_with("msi-"));
        }
    }

    void splitVolumesRead_data() {
        QTest::addColumn<QJsonObject>("Case"); QTest::addColumn<QString>("Name"); QTest::addColumn<bool>("Upper"); QTest::addColumn<bool>("Padded");
        const auto Cases = SplitFixtures(); QCOMPARE(Cases.size(), 6);
        for (const auto& Value : Cases) {
            const auto Case = Value.toObject();
            for (bool Upper : {false, true}) for (bool Padded : {false, true}) {
                if (Padded && Case["name"].toString() != "rar5" && Case["name"].toString() != "seven") continue;
                for (const auto& Part : Case["volumes"].toArray()) {
                    const auto Name = SplitName(Part.toObject()["name"].toString(), Upper, Padded);
                    QTest::newRow(qPrintable(Case["name"].toString() + '-' + Name)) << Case << Name << Upper << Padded;
                }
            }
        }
    }
    void splitVolumesRead() {
        QFETCH(QJsonObject, Case); QFETCH(QString, Name); QFETCH(bool, Upper); QFETCH(bool, Padded);
        QTemporaryDir Directory, Individual, Batch; QVERIFY(WriteSplitFixture(Case, Directory, Upper, Padded));
        const auto Path = Upper ? QDir::toNativeSeparators(Directory.filePath(Name)) : Directory.filePath(Name);
        const auto Before = QDir(Directory.path()).entryList(QDir::Files);
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); const auto Context = PasswordContext(Case["password"].toString());
        auto Listed = Backend->Enumerate(Path.toStdString(), true, Context); QVERIFY2(Listed.HasValue(), Listed.HasValue() ? "" : Listed.Failure().code_.c_str());
        std::vector<ArchiveHeader> Headers;
        for (;;) { auto Page = Listed.Value()->Next(2, Context); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            for (const auto& Header : Page.Value().entries_) { QCOMPARE(Header.metadataRename_, Case["first"].toString().endsWith(".zipx", Qt::CaseInsensitive)); Headers.push_back(Header); }
            if (Page.Value().end_) break;
        }
        Listed.Value().reset(); const auto Expected = ZipxFixtures()["files"].toObject(); std::vector<std::uint32_t> Ordinals;
        for (std::uint32_t I = 0; I < Headers.size(); ++I) {
            const auto& Header = Headers[I]; if (Header.directory_) continue; Ordinals.push_back(I);
            const auto Key = QString::fromStdString(Header.name_); QVERIFY2(Expected.contains(Key), qPrintable(Key));
            const auto To = Individual.filePath(QString::number(I)); auto Done = Backend->Extract(Path.toStdString(), Header, To.toStdString(), Context);
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            QCOMPARE(QCryptographicHash::hash(Read(To), QCryptographicHash::Sha256).toHex(), Expected[Key].toObject()["sha256"].toString().toLatin1());
        }
        QCOMPARE(qsizetype(Ordinals.size()), Expected.size());
        auto All = Backend->ExtractAll(Path.toStdString(), Batch.path().toStdString(), Context); QVERIFY2(All.HasValue(), All.HasValue() ? "" : All.Failure().code_.c_str());
        auto Stream = Backend->OpenReadSession(Path.toStdString(), Ordinals, Context); QVERIFY(Stream.HasValue());
        for (const auto I : Ordinals) {
            const auto ExpectedBytes = Read(Individual.filePath(QString::number(I))); QCOMPARE(Read(Batch.filePath(QString::number(I) + ".bin")), ExpectedBytes);
            QByteArray Bytes; bool Eof = false;
            while (!Eof) { auto Chunk = Stream.Value()->Read(I, 513, Context); QVERIFY2(Chunk.HasValue(), Chunk.HasValue() ? "" : Chunk.Failure().code_.c_str());
                QVERIFY(Chunk.Value().eof_ || !Chunk.Value().bytes_.empty());
                Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size())); Eof = Chunk.Value().eof_;
            }
            QCOMPARE(Bytes, ExpectedBytes);
        }
        Stream.Value().reset();
        const auto Zipx = Case["first"].toString().endsWith(".zipx", Qt::CaseInsensitive);
        ArchiveUpdate Remove{Path.toStdString(), Directory.path().toStdString(), {}, {"payload.bin"}};
        auto Limited = Remove;
        if (Zipx) Limited.maxOutputBytes_ = 16;
        auto Change = Backend->Update(Limited, Context);
        QVERIFY(!Change.HasValue());
        if (!Zipx) QCOMPARE(Change.Failure().category_, ErrorCategory::Unsupported);
        QCOMPARE(QDir(Directory.path()).entryList(QDir::Files), Before);
        for (const auto& Part : Case["volumes"].toArray()) {
            const auto Volume = Part.toObject();
            QCOMPARE(QCryptographicHash::hash(Read(Directory.filePath(SplitName(Volume["name"].toString(), Upper, Padded))), QCryptographicHash::Sha256).toHex(), Volume["sha256"].toString().toLatin1());
        }
        if (Zipx) {
            auto Done = Backend->Update(Remove, Context);
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            auto After = Backend->Enumerate(Directory.filePath(Case["first"].toString()).toStdString(), true, Context);
            QVERIFY(After.HasValue());
            auto Page = After.Value()->Next(100, Context);
            QVERIFY(Page.HasValue());
            QCOMPARE(Page.Value().entries_.size() + 1, Headers.size());
            for (const auto& H : Page.Value().entries_) QVERIFY(H.name_ != "payload.bin");
        }
    }
    void splitVolumesMissingAnchor_data() {
        QTest::addColumn<QJsonObject>("Case");
        for (const auto& Value : SplitFixtures()) { const auto Case = Value.toObject(); QTest::newRow(qPrintable(Case["name"].toString())) << Case; }
    }
    void splitVolumesMissingAnchor() {
        QFETCH(QJsonObject, Case); QTemporaryDir Directory; QVERIFY(WriteSplitFixture(Case, Directory));
        const auto Parts = Case["volumes"].toArray(); const auto Name = Parts[Parts.size() / 2].toObject()["name"].toString();
        const auto First = Case["first"].toString(); QVERIFY(Name != First); QVERIFY(QFile::remove(Directory.filePath(First)));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Listed = Backend->Enumerate(Directory.filePath(Name).toStdString(), false, PasswordContext(Case["password"].toString()));
        QVERIFY(!Listed.HasValue()); QCOMPARE(Listed.Failure().category_, ErrorCategory::NotFound);
        QVERIFY2(QString::fromStdString(Listed.Failure().code_).contains(First), Listed.Failure().code_.c_str());
    }
    void splitVolumeUnrelatedAndAmbiguous() {
        QTemporaryDir Directory; auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const auto PlainZip = QByteArray::fromBase64(ZipxFixtures()["cases"].toArray()[0].toObject()["volumes"].toArray()[0].toObject()["data"].toString().toLatin1());
        QVERIFY(Put(Directory.filePath("book.zip"), PlainZip)); QVERIFY(Put(Directory.filePath("book.z03"), "unrelated file"));
        auto Listed = Backend->Enumerate(Directory.filePath("book.z03").toStdString(), false, {});
        QVERIFY(!Listed.HasValue()); QCOMPARE(Listed.Failure().code_, "7zip-volume-not-in-set:book.z03");
        QVERIFY(Put(Directory.filePath("book.rar"), "another candidate"));
        Listed = Backend->Enumerate(Directory.filePath("book.z03").toStdString(), false, {});
        QVERIFY(!Listed.HasValue()); QCOMPARE(Listed.Failure().code_, "7zip-ambiguous-volume-set");
        QVERIFY(Put(Directory.filePath("plain.001"), PlainZip)); QVERIFY(Put(Directory.filePath("plain.002"), "unrelated file"));
        Listed = Backend->Enumerate(Directory.filePath("plain.002").toStdString(), false, {}); QVERIFY(!Listed.HasValue());
    }
    void splitVolumesMissingData_data() { splitVolumesMissingAnchor_data(); }
    void splitVolumesMissingData() {
        QFETCH(QJsonObject, Case); QTemporaryDir Directory; QVERIFY(WriteSplitFixture(Case, Directory));
        const auto Parts = Case["volumes"].toArray(); const auto First = Case["first"].toString();
        const auto Missing = Parts[Parts.size() / 2].toObject()["name"].toString(); QVERIFY(Missing != First);
        QVERIFY(QFile::remove(Directory.filePath(Missing))); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const auto Context = PasswordContext(Case["password"].toString()); auto Listed = Backend->Enumerate(Directory.filePath(First).toStdString(), true, Context);
        if (!Listed.HasValue()) return;
        for (;;) { auto Page = Listed.Value()->Next(16, Context); if (!Page.HasValue()) return; QVERIFY(!Page.Value().end_); }
    }
    void numberedVolumeWidthBoundary() {
        const auto Case = SplitFixtures()[1].toObject(); QByteArray Body;
        for (const auto& Value : Case["volumes"].toArray()) Body += QByteArray::fromBase64(Value.toObject()["data"].toString().toLatin1());
        QVERIFY(Body.size() > 1000); QTemporaryDir Directory;
        for (qsizetype I = 0; I < Body.size(); ++I) QVERIFY(Put(Directory.filePath("wide.7z." + QString::number(I + 1).rightJustified(3, '0')), Body.mid(I, 1)));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); const auto Path = Directory.filePath("wide.7z.1000");
        auto Listed = Backend->Enumerate(Path.toStdString(), true, {}); QVERIFY2(Listed.HasValue(), Listed.HasValue() ? "" : Listed.Failure().code_.c_str());
        auto Page = Listed.Value()->Next(16, {}); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
        QVERIFY(Page.Value().end_); QCOMPARE(Page.Value().entries_.size(), 4u); Listed.Value().reset();
        QVERIFY(Put(Directory.filePath("wide.7z.0001"), Body));
        Listed = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(!Listed.HasValue()); QCOMPARE(Listed.Failure().code_, "7zip-ambiguous-volume-set");
    }
    void zipxRead_data() {
        QTest::addColumn<QJsonObject>("Case"); QTest::addColumn<bool>("Upper");
        const auto Cases = ZipxFixtures()["cases"].toArray(); QCOMPARE(Cases.size(), 4);
        for (const auto& Value : Cases) for (bool Upper : {false, true}) {
            const auto Case = Value.toObject(); const auto Tag = Case["name"].toString() + (Upper ? "-upper" : "");
            QTest::newRow(qPrintable(Tag)) << Case << Upper;
        }
    }
    void zipxRead() {
        QFETCH(QJsonObject, Case); QFETCH(bool, Upper); QTemporaryDir Directory;
        const auto Path = WriteZipxFixture(Case, Directory, Upper); QVERIFY(!Path.isEmpty());
        QMap<QString, QByteArray> Before;
        for (const auto& Name : QDir(Directory.path()).entryList(QDir::Files)) Before[Name] = Read(Directory.filePath(Name));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Context = PasswordContext(Case["password"].toString());
        auto Listing = Backend->Enumerate(Path.toStdString(), false, Context); QVERIFY2(Listing.HasValue(), Listing.HasValue() ? "" : Listing.Failure().code_.c_str());
        std::vector<ArchiveHeader> Headers;
        for (;;) { auto Page = Listing.Value()->Next(2, Context); QVERIFY(Page.HasValue());
            for (const auto& Header : Page.Value().entries_) {
                QVERIFY(Header.metadataRename_);
                Headers.push_back(Header);
            }
            if (Page.Value().end_) break;
        }
        Listing.Value().reset(); const auto Expected = ZipxFixtures()["files"].toObject();
        std::vector<std::uint32_t> Ordinals; QTemporaryDir Individual, Batch;
        for (std::uint32_t I = 0; I < Headers.size(); ++I) {
            const auto& Header = Headers[I]; if (Header.directory_) continue; Ordinals.push_back(I);
            const auto Name = QString::fromStdString(Header.name_); QVERIFY(Expected.contains(Name));
            QCOMPARE(Header.size_, std::uint64_t(Expected[Name].toObject()["size"].toInteger()));
            const auto To = Individual.filePath(QString::number(I)); auto Done = Backend->Extract(Path.toStdString(), Header, To.toStdString(), Context);
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            QCOMPARE(QCryptographicHash::hash(Read(To), QCryptographicHash::Sha256).toHex(), Expected[Name].toObject()["sha256"].toString().toLatin1());
        }
        QCOMPARE(qsizetype(Ordinals.size()), Expected.size());
        auto All = Backend->ExtractAll(Path.toStdString(), Batch.path().toStdString(), Context);
        QVERIFY2(All.HasValue(), All.HasValue() ? "" : All.Failure().code_.c_str());
        for (const auto I : Ordinals) QCOMPARE(Read(Batch.filePath(QString::number(I) + ".bin")), Read(Individual.filePath(QString::number(I))));
        auto Stream = Backend->OpenReadSession(Path.toStdString(), Ordinals, Context); QVERIFY(Stream.HasValue());
        for (const auto I : Ordinals) {
            QByteArray Bytes; bool Eof = false;
            while (!Eof) { auto Chunk = Stream.Value()->Read(I, 257, Context); QVERIFY2(Chunk.HasValue(), Chunk.HasValue() ? "" : Chunk.Failure().code_.c_str());
                QVERIFY(Chunk.Value().eof_ || !Chunk.Value().bytes_.empty());
                Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size())); Eof = Chunk.Value().eof_;
            }
            QCOMPARE(Bytes, Read(Individual.filePath(QString::number(I))));
        }
        Stream.Value().reset(); auto Tested = Backend->Enumerate(Path.toStdString(), true, Context); QVERIFY(Tested.HasValue());
        for (;;) { auto Page = Tested.Value()->Next(2, Context); QVERIFY(Page.HasValue()); if (Page.Value().end_) break; }
        Tested.Value().reset();
        QVERIFY(Put(Directory.filePath("added"), "new data"));
        auto Changed = Backend->Update({Path.toStdString(), Directory.path().toStdString(), {"added"}}, Context);
        QVERIFY2(Changed.HasValue(), Changed.HasValue() ? "" : Changed.Failure().code_.c_str());
        for (auto I = Before.cbegin(); I != Before.cend(); ++I) QVERIFY(Put(Directory.filePath(I.key()), I.value()));
        Changed = Backend->Update({Path.toStdString(), Directory.path().toStdString(), {}, {"payload.bin"}}, Context);
        QVERIFY2(Changed.HasValue(), Changed.HasValue() ? "" : Changed.Failure().code_.c_str());
        for (auto I = Before.cbegin(); I != Before.cend(); ++I) QVERIFY(Put(Directory.filePath(I.key()), I.value()));
        const auto Renamed = std::ranges::find_if(Headers, [](const auto& Header) { return Header.name_ == "payload.bin"; });
        QVERIFY(Renamed != Headers.end());
        ArchiveUpdate NameOnly{Path.toStdString(), Directory.path().toStdString(), {"이름.bin"}, {"payload.bin"}};
        NameOnly.metadataOrigins_ = {"payload.bin"}; NameOnly.reuseData_ = {true};
        auto NameChanged = Backend->Update(NameOnly, Context);
        {
            QVERIFY2(NameChanged.HasValue(), NameChanged.HasValue() ? "" : NameChanged.Failure().code_.c_str());
            auto ExpectedHeader = *Renamed; ExpectedHeader.name_ = "이름.bin";
            const auto Output = Individual.filePath("reused");
            QVERIFY(Backend->Extract(Path.toStdString(), ExpectedHeader, Output.toStdString(), Context).HasValue());
            QCOMPARE(QCryptographicHash::hash(Read(Output), QCryptographicHash::Sha256).toHex(),
                Expected["payload.bin"].toObject()["sha256"].toString().toLatin1());
            for (auto I = Before.cbegin(); I != Before.cend(); ++I) QVERIFY(Put(Directory.filePath(I.key()), I.value()));
        }
        std::stop_source Stop; Stop.request_stop(); OperationContext Cancelled; Cancelled.stopToken_ = Stop.get_token();
        auto Stopped = Backend->Enumerate(Path.toStdString(), false, Cancelled); QVERIFY(!Stopped.HasValue()); QCOMPARE(Stopped.Failure().category_, ErrorCategory::Cancelled);
        if (!Case["password"].toString().isEmpty()) {
            const auto Header = *std::find_if(Headers.begin(), Headers.end(), [](const auto& H) { return H.name_ == "payload.bin"; });
            auto Wrong = Backend->Extract(Path.toStdString(), Header, Individual.filePath("wrong").toStdString(), PasswordContext("wrong"));
            QVERIFY(!Wrong.HasValue()); QCOMPARE(Wrong.Failure().category_, ErrorCategory::AccessDenied);
        }
    }
    void zipxMissingVolumes_data() {
        QTest::addColumn<QString>("Suffix"); QTest::newRow("first") << QString("zx01"); QTest::newRow("middle") << QString("zx03");
    }
    void zipxMissingVolumes() {
        QFETCH(QString, Suffix); QTemporaryDir Directory;
        const auto Path = WriteZipxFixture(ZipxFixtures()["cases"].toArray()[2].toObject(), Directory); QVERIFY(!Path.isEmpty());
        const auto Missing = Directory.filePath("MiX.Ed." + Suffix); const auto Bytes = Read(Missing);
        // A ZIP with the same stem must never supply a missing ZIPX volume.
        QVERIFY(Put(Directory.filePath("MiX.Ed.z" + Suffix.mid(2)), Bytes));
        QVERIFY(QFile::remove(Missing)); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listing = Backend->Enumerate(Path.toStdString(), true, {});
        QVERIFY(!Listing.HasValue()); QCOMPARE(Listing.Failure().category_, ErrorCategory::NotFound);
        QVERIFY(QString::fromStdString(Listing.Failure().code_).contains(Suffix));
    }
    void zipxUnsupportedAndCorrupt() {
        QTemporaryDir Directory; const auto Path = WriteZipxFixture(ZipxFixtures()["cases"].toArray()[0].toObject(), Directory); QVERIFY(!Path.isEmpty());
        const auto Original = Read(Path); auto Bytes = Original; int DataStart = -1;
        // Preserve a real Bandizip layout while substituting an absent JPEG decoder.
        for (const auto& Signature : {QByteArray("PK\x03\x04", 4), QByteArray("PK\x01\x02", 4)}) {
            const bool Central = Signature[2] == '\x01'; const int HeaderSize = Central ? 46 : 30;
            for (qsizetype At = Bytes.indexOf(Signature); At >= 0; At = Bytes.indexOf(Signature, At + HeaderSize)) {
                const auto NameSize = qFromLittleEndian<quint16>(Bytes.constData() + At + (Central ? 28 : 26));
                if (Bytes.mid(At + HeaderSize, NameSize) != "payload.bin") continue;
                qToLittleEndian<quint16>(96, Bytes.data() + At + (Central ? 10 : 8));
                if (!Central) DataStart = int(At) + HeaderSize + NameSize + qFromLittleEndian<quint16>(Bytes.constData() + At + 28);
            }
        }
        QVERIFY(DataStart >= 0); QVERIFY(Put(Path, Bytes)); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listing = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(Listing.HasValue()); auto Page = Listing.Value()->Next(16, {}); QVERIFY(Page.HasValue());
        std::uint32_t Ordinal = 0; bool Found = false;
        for (; Ordinal < Page.Value().entries_.size(); ++Ordinal) if (Page.Value().entries_[Ordinal].name_ == "payload.bin") { Found = true; break; }
        QVERIFY(Found); const auto Header = Page.Value().entries_[Ordinal]; Listing.Value().reset(); QTemporaryDir Output, Batch;
        auto One = Backend->Extract(Path.toStdString(), Header, Output.filePath("one").toStdString(), {});
        QVERIFY(!One.HasValue()); QCOMPARE(One.Failure().category_, ErrorCategory::Unsupported);
        auto All = Backend->ExtractAll(Path.toStdString(), Batch.path().toStdString(), {}); QVERIFY(!All.HasValue()); QCOMPARE(All.Failure().category_, ErrorCategory::Unsupported);
        auto Stream = Backend->OpenReadSession(Path.toStdString(), {Ordinal}, {}); QVERIFY(Stream.HasValue()); auto Chunk = Stream.Value()->Read(Ordinal, 4096, {});
        QVERIFY(!Chunk.HasValue()); QCOMPARE(Chunk.Failure().category_, ErrorCategory::Unsupported); Stream.Value().reset();
        Bytes = Original; Bytes[DataStart + 32] = char(uchar(Bytes[DataStart + 32]) ^ 0x80); QVERIFY(Put(Path, Bytes));
        auto Test = Backend->Enumerate(Path.toStdString(), true, {}); QVERIFY(Test.HasValue()); auto Bad = Test.Value()->Next(16, {}); QVERIFY(!Bad.HasValue()); Test.Value().reset();
        QVERIFY(Put(Path, "This is not a ZIPX")); auto Fake = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(!Fake.HasValue());
        const auto New = Directory.filePath("new.zipx"); QVERIFY(Put(Directory.filePath("added"), "new data"));
        auto Create = Backend->Update({New.toStdString(), Directory.path().toStdString(), {"added"}}, {});
        QVERIFY(Create.HasValue()); QVERIFY(QFileInfo::exists(New));
    }
    void zipxVolumeTransaction_data()
    {
        QTest::addColumn<bool>("Aes");
        QTest::newRow("plain") << false;
        QTest::newRow("aes") << true;
    }
    void zipxVolumeTransaction()
    {
        QFETCH(bool, Aes);
        QTemporaryDir Folder;
        const auto Source = Folder.filePath("source.zipx"), Final = Folder.filePath("volume.zipx");
        const auto First = Folder.filePath("volume.zx01"), Second = Folder.filePath("volume.zx02");
        const QByteArray Data(196608, 'x');
        QVERIFY(Put(Folder.filePath("data.bin"), Data));
        QVERIFY(Put(Folder.filePath("keep"), "other"));
        SevenZipCreateSettings Settings;
        Settings.method_ = SevenZipMethod::Copy; Settings.solid_ = ArchiveSolidMode::Off;
        Settings.encrypt_ = Aes; Settings.encryptHeaders_ = false;
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Context = PasswordContext("secret");
        ArchiveUpdate Update{Source.toStdString(), Folder.path().toStdString(), {"data.bin", "keep"}};
        Update.creation_ = ArchiveCreationOptions{5, false, Settings}; Update.encrypt_ = Aes;
        QVERIFY(Backend->Update(Update, Context).HasValue());
        const Locator Target{LocatorKind::Local, Final.toStdString()};
        auto Attempt = PrepareZipxSet(Source, Target, {}, 65536, Context);
        QVERIFY2(Attempt.HasValue(), Attempt.HasValue() ? "" : Attempt.Failure().code_.c_str());
        QVERIFY(Put(Second, "unrelated"));
        QVERIFY(!Attempt.Value()->Commit(Context).HasValue());
        QVERIFY(Attempt.Value()->Abort().HasValue());
        QCOMPARE(Read(Second), QByteArray("unrelated"));
        QVERIFY(!QFileInfo::exists(First) && !QFileInfo::exists(Final));
        QVERIFY(QFile::remove(Second));
        auto Set = PrepareZipxSet(Source, Target, {}, 65536, Context);
        QVERIFY(Set.HasValue());
        auto Saved = Set.Value()->Commit(Context);
        QVERIFY2(Saved.HasValue(), Saved.HasValue() ? "" : Saved.Failure().code_.c_str());
        QVERIFY(Saved.Value().cleanupErrors_.empty());
        QCOMPARE(Read(First).left(4), QByteArray("PK\x07\x08", 4));
        QCOMPARE(QFileInfo(Second).size(), 65536);
        QTemporaryDir Output;
        auto Extract = Backend->ExtractAll(Second.toStdString(), Output.path().toStdString(), Context);
        QVERIFY2(Extract.HasValue(), Extract.HasValue() ? "" : Extract.Failure().code_.c_str());
        QCOMPARE(Read(Output.filePath("0.bin")), Data);
        const auto Bz = qEnvironmentVariable("HC_BANDIZIP_TEST");
        if (!Bz.isEmpty()) {
            QProcess App;
            App.setWorkingDirectory(Folder.path());
            App.start(Bz, {"x", "-y", "-p:secret", "-o:bandizip", "volume.zipx"});
            QVERIFY(App.waitForFinished(30000)); QCOMPARE(App.exitCode(), 0);
            QCOMPARE(Read(Folder.filePath("bandizip/data.bin")), Data);
        }
        QVERIFY(Put(Folder.filePath("volume.zx99"), "other"));
        auto Smaller = Backend->Update({First.toStdString(), Folder.path().toStdString(), {}, {"data.bin"}}, Context);
        QVERIFY2(Smaller.HasValue(), Smaller.HasValue() ? "" : Smaller.Failure().code_.c_str());
        QVERIFY(!QFileInfo::exists(First) && !QFileInfo::exists(Second));
        QCOMPARE(Read(Folder.filePath("volume.zx99")), QByteArray("other"));
        QTemporaryDir Last;
        QVERIFY(Backend->ExtractAll(Final.toStdString(), Last.path().toStdString(), Context).HasValue());
        QCOMPARE(Read(Last.filePath("0.bin")), QByteArray("other"));
    }
    void zipxShareTransaction_data()
    {
        QTest::addColumn<bool>("LocalStage"); QTest::addColumn<bool>("Replace");
        QTest::newRow("create") << true << false; QTest::newRow("replace") << true << true;
        QTest::newRow("create-without-local-space") << false << false; QTest::newRow("replace-without-local-space") << false << true;
    }
    void zipxShareTransaction()
    {
        const auto Share = qEnvironmentVariable("HC_ADS_SMB_ROOT"); if (Share.isEmpty()) QSKIP("Requires a writable SMB fixture root");
        QFETCH(bool, LocalStage); QFETCH(bool, Replace);
        const auto Restore = qScopeGuard([] { qunsetenv("HC_ARCHIVE_LOCAL_STAGE"); }); if (!LocalStage) qputenv("HC_ARCHIVE_LOCAL_STAGE", "0");
        QTemporaryDir Work, Folder, Remote(QDir(Share).filePath("hc-zipx-XXXXXX")); QVERIFY(Work.isValid() && Folder.isValid() && Remote.isValid());
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); const auto Context = PasswordContext("secret");
        const auto Source = Work.filePath("source.zipx"), Next = Work.filePath("next.zipx");
        for (int I = 0; I < 6; ++I) QVERIFY(Put(Work.filePath(QString("file-%1.bin").arg(I)), RandomBytes(150000 + I * 1000, 40 + I)));
        SevenZipCreateSettings Settings; Settings.method_ = SevenZipMethod::Copy; Settings.solid_ = ArchiveSolidMode::Off;
        for (const auto& [Path, Names] : {std::pair{Source, std::vector<std::string>{"file-0.bin", "file-1.bin", "file-2.bin", "file-3.bin", "file-4.bin"}}, {Next, {"file-5.bin", "file-1.bin", "file-2.bin"}}}) {
            ArchiveUpdate Update{Path.toStdString(), Work.path().toStdString(), Names}; Update.creation_ = ArchiveCreationOptions{5, false, Settings};
            QVERIFY(Backend->Update(Update, Context).HasValue());
        }
        const auto LocalBefore = QDir(QDir::tempPath()).entryList({".hc-volume-*", ".hc-zipx-*"}, QDir::AllEntries | QDir::Hidden);
        const auto Files = [](const QString& Path) {
            QMap<QString, QByteArray> Out; for (const auto& Name : QDir(Path).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) Out[Name] = Read(QDir(Path).filePath(Name)); return Out;
        };
        const auto Publish = [&](const QString& Root, const QString& From, const std::function<void()>& Before = {}) -> QString {
            const auto Final = QDir(Root).filePath("volume.zipx");
            const auto Kind = Root == Folder.path() ? LocatorKind::Local : LocatorKind::Smb;
            DestinationExpectation Expected;
            if (QFileInfo::exists(Final)) Expected = {true, MakeNativeReadProvider(Kind)->Resolve({Kind, QDir::toNativeSeparators(Final).toStdString()}, {}).get().Value().id_.revision_};
            auto Set = PrepareZipxSet(From, {Kind, QDir::toNativeSeparators(Final).toStdString()}, Expected, 200000, Context);
            if (!Set.HasValue()) return QString::fromStdString(Set.Failure().code_);
            if (Before) Before();
            auto Done = Set.Value()->Commit(Context); if (!Done.HasValue()) return QString::fromStdString(Done.Failure().code_);
            return Done.Value().cleanupErrors_.empty() ? QString{} : QString::fromStdString(Done.Value().cleanupErrors_.front().code_);
        };
        for (const auto& Root : {Folder.path(), Remote.path()}) QCOMPARE(Publish(Root, Source), QString{});
        auto First = Files(Folder.path()); QCOMPARE(First.size(), 4); QVERIFY(Files(Remote.path()) == First);
        const auto Names = [&](const QString& Root) {
            QTemporaryDir Output; const auto Path = QDir::toNativeSeparators(QDir(Root).filePath("volume.zipx")).toStdString(); QStringList Out;
            if (!Backend->ExtractAll(Path, Output.path().toStdString(), Context).HasValue()) return QStringList{"damaged"};
            auto Listed = Backend->Enumerate(Path, false, Context); if (!Listed.HasValue()) return QStringList{"unlisted"};
            auto Page = Listed.Value()->Next(100, Context); if (Page.HasValue()) for (const auto& Entry : Page.Value().entries_) Out << QString::fromStdString(Entry.name_); return Out;
        };
        QCOMPARE(Names(Remote.path()), (QStringList{"file-0.bin", "file-1.bin", "file-2.bin", "file-3.bin", "file-4.bin"}));
        if (Replace) {
            // A volume in use stops the exchange; the previous set returns.
            QFile Held(Remote.filePath("volume.zx01"));
            const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Held.fileName()).utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(Handle != INVALID_HANDLE_VALUE);
            const auto Busy = Publish(Remote.path(), Next); CloseHandle(Handle);
            QCOMPARE(Busy, QString("zipx-publish-rolled-back")); QVERIFY(Files(Remote.path()) == First);
            // Contents changed after the preparation are not replaced.
            QByteArray Changed;
            QCOMPARE(Publish(Remote.path(), Next, [&] { QTest::qWait(20); QFile File(Held.fileName()); if (File.open(QIODevice::ReadWrite) && File.seek(100)) File.write("changed"); File.close(); Changed = Read(Held.fileName()); }), QString("zipx-volume-changed"));
            auto Expected = First; Expected["volume.zx01"] = Changed; QVERIFY(Files(Remote.path()) == Expected); QVERIFY(Put(Held.fileName(), First["volume.zx01"]));
            for (const auto& Root : {Folder.path(), Remote.path()}) QCOMPARE(Publish(Root, Next), QString{});
            const auto Second = Files(Folder.path()); QCOMPARE(Second.size(), 3); QVERIFY(Files(Remote.path()) == Second);
        }
        else {
            // Editing keeps the volume size. Both routes use the same work folder.
            for (const auto& Root : {Folder.path(), Remote.path()}) {
                QTemporaryDir Scratch;
                QCOMPARE(RemoteEdit(QDir(Root).filePath("volume.zipx"), Scratch.path(), {{ArchiveChangeKind::Remove, "/file-1.bin"}, {ArchiveChangeKind::Rename, "/file-2.bin", "/other.bin"}}, Context), QString{});
                auto Smaller = Backend->Update({QDir::toNativeSeparators(QDir(Root).filePath("volume.zx01")).toStdString(), Work.path().toStdString(), {}, {"file-3.bin"}}, Context);
                QVERIFY2(Smaller.HasValue(), Smaller.HasValue() ? "" : Smaller.Failure().code_.c_str());
                auto Kept = Names(Root); Kept.sort(); QCOMPARE(Kept, (QStringList{"file-0.bin", "file-4.bin", "other.bin"}));
            }
            QCOMPARE(Files(Remote.path()).keys(), Files(Folder.path()).keys());
            auto Stopped = Context; std::stop_source Stop; Stop.request_stop(); Stopped.stopToken_ = Stop.get_token(); const auto Kept = Files(Remote.path());
            QVERIFY(!PrepareZipxSet(Next, {LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath("new.zipx")).toStdString()}, {}, 200000, Stopped).HasValue());
            QVERIFY(Files(Remote.path()) == Kept);
        }
        QCOMPARE(QDir(QDir::tempPath()).entryList({".hc-volume-*", ".hc-zipx-*"}, QDir::AllEntries | QDir::Hidden), LocalBefore);
    }
    // Times the archive operations on a share. Every implementation of one build:
    // "previous" uses the paths without server-side copies and concurrent files.
    void archiveShareBenchmark()
    {
        using namespace hc::operations;
        const auto Share = qEnvironmentVariable("HC_ARCHIVE_BENCH_ROOT"), Report = qEnvironmentVariable("HC_ARCHIVE_BENCH_REPORT");
        if (Share.isEmpty() || Report.isEmpty()) QSKIP("Explicit owned SMB benchmark paths required");
        const auto Wanted = qEnvironmentVariable("HC_ARCHIVE_BENCH_SCENARIOS", "zip-edit,zip-extract-small,zipx-split").split(',');
        const auto Implementations = qEnvironmentVariable("HC_ARCHIVE_BENCH_IMPLEMENTATIONS", "previous,current").split(',');
        const int Repeats = (std::max)(1, qEnvironmentVariableIntValue("HC_ARCHIVE_BENCH_REPEATS"));
        QTemporaryDir Remote(QDir(Share).filePath("hc-archive-bench-XXXXXX")), Local; QVERIFY(Remote.isValid() && Local.isValid());
        const auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); QJsonArray Results; constexpr int MiB = 1024 * 1024;
        for (const auto& Scenario : Wanted) {
            std::vector<remoteZip::Entry> Entries; std::uint64_t Contents = 0;
            const int Small = qEnvironmentVariableIntValue("HC_ARCHIVE_BENCH_SMALL_FILES");
            const int Count = Scenario == "zip-extract-small" ? (Small > 0 ? Small : 1500) : Scenario == "zip-edit" ? 50 : 32;
            for (int I = 0; I < Count; ++I) {
                remoteZip::Entry E; E.name_ = "folder-" + QByteArray::number(I % 10) + "/file-" + QByteArray::number(I) + ".bin";
                E.payload_ = RandomBytes(Scenario == "zip-extract-small" ? 4096 + (I * 7919) % 61440 : Scenario == "zip-edit" ? 2 * MiB : 4 * MiB, quint32(I)); Contents += E.payload_.size(); Entries.push_back(std::move(E));
            }
            const auto Original = Local.filePath(Scenario + (Scenario == "zipx-split" ? ".zipx" : ".zip")); QVERIFY(Put(Original, remoteZip::Write(Entries))); Entries.clear();
            for (int Repeat = 0; Repeat < Repeats; ++Repeat) for (const auto& Implementation : Implementations) {
                const bool Current = Implementation == "current";
                const auto Folder = Remote.filePath(QString("%1-%2-%3").arg(Scenario, Implementation).arg(Repeat)); QVERIFY(QDir().mkpath(Folder));
                OperationContext Context; Context.serverSideCopy_ = Current; Context.fileCopyWorkers_ = Current ? 0 : 1; Context.flushFileContents_ = false; QString Failure;
                const auto Target = Folder + "/" + QFileInfo(Original).fileName();
                // Copied by another process, so that this client has cached no part of it.
                if (Scenario == "zip-edit") { QProcess Copy; Copy.start("cmd.exe", {"/c", "copy", "/b", QDir::toNativeSeparators(Original), QDir::toNativeSeparators(Target)}); QVERIFY(Copy.waitForFinished(120000) && !Copy.exitCode()); }
                const auto Metrics = qEnvironmentVariable("HC_ARCHIVE_BENCH_METRICS"); if (!Metrics.isEmpty()) OperationMetrics::Instance().Reset(true);
                QTest::qWait(300); WireTraffic Wire(Share); QElapsedTimer Clock; Clock.start();
                if (Scenario == "zip-edit") { QTemporaryDir Scratch; Failure = RemoteEdit(Target, Scratch.path(), {{ArchiveChangeKind::Remove, "/folder-5/file-25.bin"}}, Context); }
                else if (Scenario == "zipx-split") {
                    auto Set = PrepareZipxSet(Original, {LocatorKind::Smb, QDir::toNativeSeparators(Target).toStdString()}, {}, 32 * MiB, Context);
                    if (!Set.HasValue()) Failure = QString::fromStdString(Set.Failure().code_);
                    else if (auto Done = Set.Value()->Commit(Context); !Done.HasValue()) Failure = QString::fromStdString(Done.Failure().code_);
                }
                else {
                    const Locator Root{LocatorKind::Archive, QDir::toNativeSeparators(Original).toStdString(), {{"wcx", "/"}}};
                    auto Reader = MakeWcxReadProvider({}, Root, {}, Backend); auto Listed = Reader->Enumerate(Root, {}).get(); QVERIFY(Listed.HasValue());
                    // A mapped drive is a local path for the panels and their jobs.
                    const auto Kind = Share.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
                    FileOperationRequest Request; Request.destination_ = {Kind, QDir::toNativeSeparators(Folder).toStdString()};
                    Request.destinationWriter_ = MakeNativeWritableStorage(Kind, MakeNativeReadProvider(Kind)); Request.copyOptions_.metadata_ = true;
                    for (bool End = false; !End;) { auto Page = Listed.Value()->Next(256, {}).get(); QVERIFY(Page.HasValue()); End = Page.Value().end_; for (auto& Entry : Page.Value().entries_) Request.sources_.push_back({std::move(Entry), Reader, {}}); }
                    JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); auto Job = SubmitFileOperation(Scheduler, std::move(Request), Context); QVERIFY(Job.HasValue());
                    const auto Done = Job.Value().completion_.get(); if (Done.snapshot_.state_ != JobState::Completed) Failure = Done.snapshot_.error_ ? QString::fromStdString(Done.snapshot_.error_->code_) : "incomplete";
                }
                const auto Elapsed = Clock.elapsed(); QTest::qWait(300); const auto Bytes = Wire.Taken();
                if (!Metrics.isEmpty()) QVERIFY(OperationMetrics::Instance().Save(QDir(Metrics).filePath(Scenario + "-" + Implementation + ".json"), Elapsed));
                QCOMPARE(Failure, QString{});
                if (Scenario == "zip-edit") { const auto Keys = Described(Target).keys(); QCOMPARE(Keys.size(), 49); QCOMPARE(SevenZip({"t", QDir::toNativeSeparators(Target)}), 0); }
                if (Scenario == "zipx-split") { auto Listed = Backend->Enumerate(QDir::toNativeSeparators(Target).toStdString(), false, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(100, {}); QVERIFY(Page.HasValue()); QCOMPARE(int(Page.Value().entries_.size()), Count); }
                if (Scenario == "zip-extract-small") {
                    int Files = 0; std::uint64_t Size = 0; QDirIterator It(Folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
                    while (It.hasNext()) { It.next(); ++Files; Size += It.fileInfo().size(); } QCOMPARE(Files, Count); QCOMPARE(Size, Contents);
                }
                QVERIFY(QDir(Folder).removeRecursively());
                QJsonObject Row{{"scenario", Scenario}, {"implementation", Implementation}, {"repeat", Repeat + 1}, {"milliseconds", Elapsed}, {"files", Count}, {"bytes", qint64(QFileInfo(Original).size())}};
                if (Bytes) { Row["sentMiB"] = double(Bytes->sent_) / MiB; Row["receivedMiB"] = double(Bytes->received_) / MiB; }
                Results.append(Row); qInfo().noquote() << QJsonDocument(Row).toJson(QJsonDocument::Compact);
                QVERIFY(Put(Report, QJsonDocument(QJsonObject{{"results", Results}}).toJson()));
            }
            QFile::remove(Original);
        }
    }
    void zipxMethods_data()
    {
        QTest::addColumn<int>("Method");
        QTest::addColumn<int>("Id");
        QTest::addColumn<bool>("Encrypt");
        for (const auto [Codec, Number] : {std::pair{SevenZipMethod::Copy, 0}, {SevenZipMethod::Deflate, 8},
            {SevenZipMethod::Deflate64, 9}, {SevenZipMethod::Zstandard, 93}, {SevenZipMethod::Xz, 95},
            {SevenZipMethod::PerFile, -1}}) {
            for (bool Aes : {false, true})
                QTest::newRow(qPrintable(QString::number(Number) + (Aes ? "-aes" : "-plain"))) << int(Codec) << Number << Aes;
        }
    }
    void zipxMethods()
    {
        QFETCH(int, Method); QFETCH(int, Id); QFETCH(bool, Encrypt);
        QTemporaryDir Folder;
        const auto Path = Folder.filePath("sample.zipx");
        const QByteArray Text(262144, 'x'), Data(65536, '\x81');
        QVERIFY(Put(Folder.filePath("text.txt"), Text));
        QVERIFY(Put(Folder.filePath("data.bin"), Data));
        QVERIFY(Put(Folder.filePath("short.txt"), "tiny"));
        SevenZipCreateSettings Settings;
        Settings.method_ = SevenZipMethod(Method); Settings.solid_ = ArchiveSolidMode::Off;
        Settings.encrypt_ = Encrypt; Settings.encryptHeaders_ = false; Settings.threads_ = 2;
        ArchiveUpdate Update{Path.toStdString(), Folder.path().toStdString(), {"text.txt", "data.bin", "short.txt"}};
        Update.creation_ = ArchiveCreationOptions{5, false, Settings}; Update.encrypt_ = Encrypt;
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Context = PasswordContext("secret");
        auto Done = Backend->Update(Update, Context);
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        const auto Bytes = Read(Path);
        auto U16 = [&](qsizetype At) { return qFromLittleEndian<quint16>(Bytes.constData() + At); };
        QVERIFY(Bytes.size() > 22);
        qsizetype At = qFromLittleEndian<quint32>(Bytes.constData() + Bytes.size() - 6);
        QSet<int> Seen;
        for (int Index = 0; Index < 3; ++Index) {
            QVERIFY(At >= 0 && At + 46 <= Bytes.size());
            QCOMPARE(Bytes.mid(At, 4), QByteArray("PK\x01\x02", 4));
            const auto Local = qFromLittleEndian<quint32>(Bytes.constData() + At + 42);
            QVERIFY(Local + 30 <= Bytes.size());
            const auto Size = U16(At + 28), Extra = U16(At + 30);
            QVERIFY(At + 46 + Size + Extra <= Bytes.size());
            int Actual = U16(At + 10);
            QCOMPARE(U16(Local + 8), Actual);
            if (Encrypt) {
                QCOMPARE(Actual, 99);
                for (auto P = At + 46 + Size; P + 4 <= At + 46 + Size + Extra; P += 4 + U16(P + 2)) {
                    if (U16(P) != 0x9901) continue;
                    QCOMPARE(U16(P + 2), 7);
                    QCOMPARE(Bytes[P + 8], char(3));
                    Actual = U16(P + 9);
                    break;
                }
            }
            if (Id >= 0 && Bytes.mid(At + 46, Size) != "short.txt") QCOMPARE(Actual, Id);
            Seen.insert(Actual);
            At += 46 + Size + Extra + U16(At + 32);
        }
        if (Id == -1) QCOMPARE(Seen, (QSet<int>{0, 93, 95}));
        auto Verify = [&](const QString& Tool, QStringList Args, const QString& Dir) {
            QProcess App; App.setWorkingDirectory(Folder.path());
            App.start(Tool, Args);
            if (!App.waitForFinished(30000) || App.exitCode()) {
                qWarning() << Tool << App.readAllStandardOutput().right(512) << App.readAllStandardError().right(512);
                return false;
            }
            return Read(Folder.filePath(Dir + "/text.txt")) == Text && Read(Folder.filePath(Dir + "/data.bin")) == Data
                && Read(Folder.filePath(Dir + "/short.txt")) == "tiny";
        };
        const auto Official = QDir(root_).filePath("../sevenzip-tools/official/7z.exe");
        QVERIFY(Verify(Official, {"x", "-tzip", "-psecret", "-oofficial", "sample.zipx"}, "official"));
        const auto Bz = qEnvironmentVariable("HC_BANDIZIP_TEST");
        if (!Bz.isEmpty()) QVERIFY(Verify(Bz, {"x", "-y", "-p:secret", "-o:bandizip", "sample.zipx"}, "bandizip"));
        const QByteArray Replacement(262144, 'r');
        QVERIFY(Put(Folder.filePath("text.txt"), Replacement));
        auto Replace = Backend->Update({Path.toStdString(), Folder.path().toStdString(), {"text.txt"}, {"text.txt"}}, Context);
        QVERIFY2(Replace.HasValue(), Replace.HasValue() ? "" : Replace.Failure().code_.c_str());
        QTemporaryDir Changed;
        auto Unpacked = Backend->ExtractAll(Path.toStdString(), Changed.path().toStdString(), Context);
        QVERIFY2(Unpacked.HasValue(), Unpacked.HasValue() ? "" : Unpacked.Failure().code_.c_str());
        auto Listing = Backend->Enumerate(Path.toStdString(), false, Context);
        QVERIFY(Listing.HasValue());
        QMap<QString, QByteArray> Expected{{"text.txt", Replacement}, {"data.bin", Data}, {"short.txt", "tiny"}};
        int Index = 0;
        for (;;) {
            auto Page = Listing.Value()->Next(16, Context);
            QVERIFY(Page.HasValue());
            for (const auto& Header : Page.Value().entries_) {
                const auto Key = QString::fromStdString(Header.name_);
                QVERIFY(Expected.contains(Key));
                QCOMPARE(Read(Changed.filePath(QString::number(Index++) + ".bin")), Expected.take(Key));
            }
            if (Page.Value().end_) break;
        }
        QVERIFY(Expected.isEmpty());
        Listing.Value().reset();
        if (Encrypt) {
            QTemporaryDir Wrong;
            QVERIFY(!Backend->ExtractAll(Path.toStdString(), Wrong.path().toStdString(), PasswordContext("wrong")).HasValue());
        }
    }
    void advancedCreation_data()
    {
        QTest::addColumn<QString>("Format"); QTest::addColumn<int>("Method"); QTest::addColumn<bool>("V2");
        for (const auto Format : {QString("7z"), QString("zip"), QString("zipx")}) for (int Method = 1; Method <= (Format == "zipx" ? 9 : 7); ++Method) {
            if (Format != "7z" && Method == int(SevenZipMethod::Lzma2)) continue;
            for (bool V2 : {false, true}) QTest::newRow(qPrintable(Format + '-' + QString::number(Method) + (V2 ? "-v2" : "-v1"))) << Format << Method << V2;
        }
    }
    void advancedCreation()
    {
        QFETCH(QString, Format); QFETCH(int, Method); QFETCH(bool, V2);
        QTemporaryDir Dir; const QByteArray Payload(256 * 1024, 'x'); QVERIFY(Put(Dir.filePath("input"), Payload));
        SevenZipCreateSettings Settings; Settings.method_ = SevenZipMethod(Method); Settings.solid_ = ArchiveSolidMode::Off;
        if (Method == int(SevenZipMethod::Lzma) || Method == int(SevenZipMethod::Lzma2)) { Settings.dictionaryBytes_ = 1u << 20; Settings.wordSize_ = 32; }
        if (Method == int(SevenZipMethod::Ppmd)) { Settings.dictionaryBytes_ = 1u << 20; Settings.wordSize_ = 6; }
        if (Method == int(SevenZipMethod::Bzip2)) Settings.dictionaryBytes_ = 100 * 1024;
        if (Method == int(SevenZipMethod::Deflate) || Method == int(SevenZipMethod::Deflate64)) Settings.wordSize_ = 32;
        Settings.threads_ = SevenZipThreadLimit(Format.toStdString(), Settings.method_) > 1 ? 2 : 1;
        ArchiveUpdate Update{Dir.filePath("result." + Format).toStdString(), Dir.path().toStdString(), {"input"}};
        Update.creation_ = ArchiveCreationOptions{5, false, Settings};
        auto Decoded = DecodeArchiveUpdate(EncodeArchiveUpdate(Update)); QVERIFY(Decoded.HasValue()); QCOMPARE(*Decoded.Value().creation_->advanced_, Settings);
        auto Options = BuiltinSevenZipOptions(); Options.limits_.enableSessionV2_ = V2;
        auto Backend = MakeApprovedWcxBackend(Options); auto Written = Backend->Update(Update, {});
        QVERIFY2(Written.HasValue(), Written.HasValue() ? "" : Written.Failure().code_.c_str());
        auto List = Backend->Enumerate(Update.archive_, true, {}); QVERIFY(List.HasValue()); auto Page = List.Value()->Next(4, {}); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), 1u);
        QVERIFY(Backend->Extract(Update.archive_, Page.Value().entries_.front(), Dir.filePath("out").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("out")), Payload);
        QProcess Official; Official.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"), {"l", "-slt", QString::fromStdString(Update.archive_)});
        QVERIFY(Official.waitForFinished(15000)); QCOMPARE(Official.exitCode(), 0);
        const QByteArray Names[]{"", "Copy", "LZMA", "LZMA2", "PPMd", "BZip2", "Deflate", "Deflate64", "XZ", "ZSTD"};
        QVERIFY2(Official.readAllStandardOutput().toLower().contains(Names[Method].toLower()), Names[Method].constData());
    }
    void advancedWireRejectsUnknownOrLossyOptions()
    {
        SevenZipCreateSettings Settings; Settings.dictionaryBytes_ = (15ull << 28); Settings.threads_ = 512;
        auto Encoded = EncodeSevenZipSettings(Settings); auto Decoded = DecodeSevenZipSettings(Encoded); QVERIFY(Decoded.HasValue()); QCOMPARE(Decoded.Value(), Settings);
        Encoded["version"] = 2; QVERIFY(!DecodeSevenZipSettings(Encoded).HasValue());
        Encoded = EncodeSevenZipSettings(Settings); Encoded["dictionary"] = double(1ull << 53); QVERIFY(!DecodeSevenZipSettings(Encoded).HasValue());
        Settings.method_ = SevenZipMethod::Ppmd; Settings.threads_ = 2; QVERIFY(!ValidateSevenZipSettings("7z", Settings).HasValue());
        Settings.method_ = SevenZipMethod::Lzma2; Settings.threads_ = 512; QVERIFY(ValidateSevenZipSettings("7z", Settings).HasValue());
        QVERIFY(!ValidateSevenZipSettings("zip", Settings).HasValue());
    }
    void streamingPasswordContext() {
        QTemporaryDir Input;QVERIFY(Put(Input.filePath("secret.bin"),"streamed secret"));const auto Archive=Input.filePath("encrypted.7z");
        auto Backend=MakeApprovedWcxBackend(BuiltinSevenZipOptions());ArchiveUpdate Create{Archive.toStdString(),Input.path().toStdString(),{"secret.bin"}};Create.encrypt_=true;
        auto Context=PasswordContext("secret");QVERIFY(Backend->Update(Create,Context).HasValue());auto Stream=Backend->OpenReadSession(Archive.toStdString(),{0},Context);QVERIFY(Stream.HasValue());
        auto Chunk=Stream.Value()->Read(0,1024,{});QVERIFY2(Chunk.HasValue(),Chunk.HasValue()?"":Chunk.Failure().code_.c_str());QVERIFY(Chunk.Value().eof_);
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()),Chunk.Value().bytes_.size()),QByteArray("streamed secret"));
    }
    void forwardStreamsSelectionCancellationAndCrc() {
        QTemporaryDir Input; QVERIFY(Input.isValid()); const auto Archive=Input.filePath("streams.7z");
        auto Backend=MakeApprovedWcxBackend(BuiltinSevenZipOptions()); std::vector<std::string> Names;
        for(int I=0;I<12;++I) { auto Name=QString("member-%1.bin").arg(I,2,10,QChar('0')); QVERIFY(Put(Input.filePath(Name),QByteArray(65536,char('a'+I)))); Names.push_back(Name.toStdString()); }
        ArchiveUpdate Create{Archive.toStdString(),Input.path().toStdString(),Names}; Create.creation_=ArchiveCreationOptions{5,true}; QVERIFY(Backend->Update(Create,{}).HasValue());
        auto Listing=Backend->Enumerate(Archive.toStdString(),false,{}); QVERIFY(Listing.HasValue()); std::vector<ArchiveHeader> Headers;
        for(;;) { auto Page=Listing.Value()->Next(32,{}); QVERIFY(Page.HasValue()); for(auto& H:Page.Value().entries_) Headers.push_back(H); if(Page.Value().end_)break; }
        QCOMPARE(Headers.size(),std::size_t(12));
        const auto Before=QDir(Input.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden);
        auto Stream=Backend->OpenReadSession(Archive.toStdString(),{0,5,11},{}); QVERIFY(Stream.HasValue());
        for(auto Ordinal:{0u,5u,11u}) { QByteArray Bytes; bool Eof=false;
            while(!Eof) { auto Chunk=Stream.Value()->Read(Ordinal,1000,{}); QVERIFY2(Chunk.HasValue(),Chunk.HasValue()?"":Chunk.Failure().code_.c_str()); Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()),Chunk.Value().bytes_.size()); Eof=Chunk.Value().eof_; }
            QCOMPARE(Bytes,Read(Input.filePath(QString::fromStdString(Headers[Ordinal].name_))));
        }
        Stream.Value().reset(); QCOMPARE(QDir(Input.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden),Before);
        Stream=Backend->OpenReadSession(Archive.toStdString(),{0,5,11},{}); QVERIFY(Stream.HasValue());
        QByteArray Last;bool Eof=false;while(!Eof) { auto Chunk=Stream.Value()->Read(11,8192,{});QVERIFY(Chunk.HasValue());Last.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()),Chunk.Value().bytes_.size());Eof=Chunk.Value().eof_; }
        QCOMPARE(Last,Read(Input.filePath(QString::fromStdString(Headers[11].name_)))); Stream.Value().reset();
        Stream=Backend->OpenReadSession(Archive.toStdString(),{0,5,11},{});QVERIFY(Stream.HasValue());QVERIFY(Stream.Value()->Read(0,1,{}).HasValue());
        std::stop_source Stop;OperationContext Cancel;Cancel.stopToken_=Stop.get_token();Stop.request_stop();auto Cancelled=Stream.Value()->Read(0,1,Cancel);QVERIFY(!Cancelled.HasValue());QCOMPARE(Cancelled.Failure().category_,ErrorCategory::Cancelled);
        QElapsedTimer Clock;Clock.start();Stream.Value().reset();QVERIFY(Clock.elapsed()<3000);
        Locator Root{LocatorKind::Archive,Archive.toStdString(),{{"wcx","/"}}};auto Provider=MakeWcxReadProvider({},Root,Input.path().toStdString(),Backend);
        auto Location=Root;Location.nesting_.back().entry_="/"+Headers[0].name_;auto Entry=Provider->Resolve(Location,{}).get();QVERIFY(Entry.HasValue());
        for(int Round=0;Round<2;++Round) {
            QVERIFY(Provider->PrepareReadBatch({Entry.Value()},{}).get().HasValue());OperationContext Batch;Batch.orderedBatchRead_=true;
            auto File=Provider->OpenRead(Entry.Value().id_,Batch).get();QVERIFY(File.HasValue());QByteArray Content;bool Finished=false;
            while(!Finished){auto Chunk=File.Value()->Read(8192,Batch).get();QVERIFY(Chunk.HasValue());Content.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()),Chunk.Value().bytes_.size());Finished=Chunk.Value().eof_;}
            QCOMPARE(Content,Read(Input.filePath(QString::fromStdString(Headers[0].name_))));File.Value().reset();QVERIFY(Provider->FinishReadBatch({}).get().HasValue());
        }
        auto Independent=Provider->OpenRead(Entry.Value().id_,{}).get();QVERIFY(Independent.HasValue());auto First=Independent.Value()->Read(1,{}).get();QVERIFY(First.HasValue());QVERIFY(Independent.Value()->CanSeek());QVERIFY(Independent.Value()->Seek(100,{}).get().HasValue());QVERIFY(Independent.Value()->Seek(0,{}).get().HasValue());
        auto Again=Independent.Value()->Read(1,{}).get();QVERIFY(Again.HasValue());QCOMPARE(Again.Value().bytes_,First.Value().bytes_);Independent.Value().reset();
        QCOMPARE(QDir(Input.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden),Before);
        const auto Copy=Input.filePath("crc.7z");QVERIFY(Put(Input.filePath("crc.bin"),"STREAM-CRC-PAYLOAD-DO-NOT-CHANGE"));
        ArchiveUpdate Raw{Copy.toStdString(),Input.path().toStdString(),{"crc.bin"}};Raw.creation_=ArchiveCreationOptions{0,false};QVERIFY(Backend->Update(Raw,{}).HasValue());
        auto Damaged=Read(Copy);const auto At=Damaged.indexOf("STREAM-CRC-PAYLOAD");QVERIFY(At>=0);Damaged[At]^=1;QVERIFY(Put(Copy,Damaged));
        Stream=Backend->OpenReadSession(Copy.toStdString(),{0},{});QVERIFY(Stream.HasValue());auto Broken=Stream.Value()->Read(0,1024,{});QVERIFY(!Broken.HasValue());Stream.Value().reset();
    }
    void streamOutlivesTheTimeLimitOfItsOpening()
    {
        // The reader of a book keeps one stream for many pages. The limit of the request
        // that opened it says nothing about the pages read later.
        QTemporaryDir Input; QVERIFY(Input.isValid());
        const auto Archive = Input.filePath("pages.zip");
        std::vector<std::string> Names;
        for (int I = 0; I < 3; ++I) {
            QByteArray Bytes(2 * 1024 * 1024, Qt::Uninitialized);
            QRandomGenerator Random(I + 1);
            Random.fillRange(reinterpret_cast<quint32*>(Bytes.data()), Bytes.size() / 4);
            const auto Name = QString("page-%1.bin").arg(I);
            QVERIFY(Put(Input.filePath(Name), Bytes)); Names.push_back(Name.toStdString());
        }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Create{Archive.toStdString(), Input.path().toStdString(), Names}; Create.creation_ = ArchiveCreationOptions{0, false};
        QVERIFY(Backend->Update(Create, {}).HasValue());

        constexpr auto Limit = std::chrono::milliseconds(1500);
        OperationContext Opening; Opening.deadline_ = std::chrono::steady_clock::now() + Limit;
        auto Stream = Backend->OpenReadSession(Archive.toStdString(), {0, 1, 2}, Opening);
        QVERIFY2(Stream.HasValue(), Stream.HasValue() ? "" : Stream.Failure().code_.c_str());
        for (std::uint32_t Ordinal = 0; Ordinal < 3; ++Ordinal) {
            QByteArray Bytes;
            for (bool Eof = false; !Eof;) {
                OperationContext Each; Each.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                auto Chunk = Stream.Value()->Read(Ordinal, 1024 * 1024, Each);
                QVERIFY2(Chunk.HasValue(), Chunk.HasValue() ? "" : Chunk.Failure().code_.c_str());
                Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size()));
                Eof = Chunk.Value().eof_;
            }
            QVERIFY(Bytes == Read(Input.filePath(QString::fromStdString(Names[Ordinal]))));
            // Time spent looking at the first page.
            if (!Ordinal) std::this_thread::sleep_until(Opening.deadline_ + std::chrono::milliseconds(200));
        }
    }
    void selectedDirectPause_data()
    {
        QTest::addColumn<bool>("Cancel"); QTest::newRow("resume") << false; QTest::newRow("cancel") << true;
    }
    void selectedDirectPause()
    {
        QFETCH(bool, Cancel); QTemporaryDir Input, Output; QVERIFY(Input.isValid() && Output.isValid());
        auto Options = BuiltinSevenZipOptions(); Options.limits_.noProgressMs_ = 1000; Options.limits_.requestMs_ = 3000;
        auto Backend = MakeApprovedWcxBackend(Options);
        for (int I = 0; I < 3; ++I) QVERIFY(Put(Input.filePath(QString("member-%1").arg(I)), QByteArray(8192, char('a' + I))));
        const auto Archive = Input.filePath("paused.7z");
        ArchiveUpdate Create{Archive.toStdString(), Input.path().toStdString(), {"member-0", "member-1", "member-2"}};
        Create.creation_ = ArchiveCreationOptions{5, true}; QVERIFY(Backend->Update(std::move(Create), {}).HasValue());
        std::atomic<bool> Paused = true; std::stop_source Stop; OperationContext Context;
        Context.pauseRequested_ = [&] { return Paused.load(); }; Context.stopToken_ = Stop.get_token();
        auto Future = std::async(std::launch::async, [&] { return Backend->ExtractSelected(Archive.toStdString(), Output.path().toStdString(), {0, 2}, Context); });
        const auto Unblock = qScopeGuard([&] { Paused = false; Stop.request_stop(); });
        QTest::qWait(1500);
        QVERIFY(Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready);
        QVERIFY(QDir(Output.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty());
        if (Cancel) Stop.request_stop(); else Paused = false;
        QVERIFY(Future.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        auto Done = Future.get();
        if (Cancel) { QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Cancelled); }
        else {
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            QCOMPARE(Read(Output.filePath("0.bin")), QByteArray(8192, 'a'));
            QCOMPARE(Read(Output.filePath("2.bin")), QByteArray(8192, 'c'));
        }
    }
    void archiveCallPause_data()
    {
        QTest::addColumn<QString>("Suffix"); QTest::addColumn<bool>("Write"); QTest::addColumn<bool>("Cancel");
        for (const QString Suffix : {"zip", "7z"}) for (const bool Write : {false, true}) for (const bool Cancel : {false, true})
            QTest::addRow("%s-%s-%s", qPrintable(Suffix), Write ? "write" : "check", Cancel ? "cancel" : "resume") << Suffix << Write << Cancel;
    }
    void archiveCallPause()
    {
        // The rewrite is one ArchiveUpdateApply, the check of its result one ArchiveNext.
        QFETCH(QString, Suffix); QFETCH(bool, Write); QFETCH(bool, Cancel); QTemporaryDir Input; QVERIFY(Input.isValid());
        auto Options = BuiltinSevenZipOptions(); Options.limits_.noProgressMs_ = 1000; Options.limits_.requestMs_ = 3000;
        auto Backend = MakeApprovedWcxBackend(Options);
        std::vector<std::string> Names; QByteArray Data(48 * 1024 * 1024, 'v');
        for (int I = 0; I < 4; ++I) { Names.push_back("member-" + std::to_string(I)); QVERIFY(Put(Input.filePath(QString::fromStdString(Names.back())), Data)); }
        const auto Archive = Input.filePath("verified." + Suffix);
        ArchiveUpdate Create{Archive.toStdString(), Input.path().toStdString(), Names}; Create.creation_ = ArchiveCreationOptions{0, false};
        QVERIFY(Backend->Update(std::move(Create), {}).HasValue());
        std::atomic<bool> Paused = true; std::stop_source Stop; std::mutex Mutex; std::vector<OperationContext::Progress> Reports; OperationContext Context;
        Context.pauseRequested_ = [&] { return Paused.load(); }; Context.stopToken_ = Stop.get_token();
        Context.reportProgress_ = [&](const OperationContext::Progress& Value) { std::lock_guard Lock(Mutex); Reports.push_back(Value); };
        QVERIFY(Put(Input.filePath("renamed"), Data)); std::size_t Seen = 0;
        auto Listed = Backend->Enumerate(Archive.toStdString(), true, Context); QVERIFY(Listed.HasValue()); if (Write) Listed.Value().reset();
        auto Future = std::async(std::launch::async, [&]() -> Result<Unit> {
            if (Write) {
                ArchiveUpdate Change{Archive.toStdString(), Input.path().toStdString(), {"renamed"}, {"member-0"}};
                return Backend->Update(std::move(Change), Context);
            }
            auto Page = Listed.Value()->Next(64, Context); if (!Page.HasValue()) return Page.Failure();
            Seen = Page.Value().entries_.size(); return Unit{};
        });
        const auto Unblock = qScopeGuard([&] { Paused = false; Stop.request_stop(); });
        QTest::qWait(2500);
        QVERIFY(Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready);
        if (Cancel) Stop.request_stop(); else Paused = false;
        QVERIFY(Future.wait_for(std::chrono::seconds(20)) == std::future_status::ready);
        const auto Done = Future.get();
        if (Cancel) { QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Cancelled); return; }
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); if (!Write) QCOMPARE(Seen, Names.size());
        std::lock_guard Lock(Mutex); std::uint64_t Last = 0; bool Partial = false, Verifying = false;
        for (const auto& Report : Reports) if (Report.bytesTotal_) {
            if (std::exchange(Verifying, Report.verifying_) != Report.verifying_) Last = 0;
            QVERIFY(Report.bytesDone_ >= Last && Report.bytesDone_ <= *Report.bytesTotal_); Last = Report.bytesDone_; Partial |= Last > 0 && Last < *Report.bytesTotal_;
        }
        QVERIFY2(Partial, qPrintable(QString::number(Reports.size())));
    }
    void selectedDirectExtraction()
    {
        QTemporaryDir Input, Output; QVERIFY(Input.isValid() && Output.isValid());
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        for (int I = 0; I < 4; ++I) QVERIFY(Put(Input.filePath(QString("member-%1").arg(I)), QByteArray(65536, char('a' + I))));
        const auto Archive = Input.filePath("selected.7z");
        ArchiveUpdate Create{Archive.toStdString(), Input.path().toStdString(), {"member-0", "member-1", "member-2", "member-3"}};
        Create.creation_ = ArchiveCreationOptions{5, true}; QVERIFY(Backend->Update(std::move(Create), {}).HasValue());
        auto Done = Backend->ExtractSelected(Archive.toStdString(), Output.path().toStdString(), {1, 3}, {});
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QCOMPARE(QDir(Output.path()).entryList(QDir::Files), (QStringList{"1.bin", "3.bin", "selection.sha256"}));
        QCOMPARE(Read(Output.filePath("1.bin")), QByteArray(65536, 'b'));
        QCOMPARE(Read(Output.filePath("3.bin")), QByteArray(65536, 'd'));
        QTemporaryDir Invalid;
        QVERIFY(!Backend->ExtractSelected(Archive.toStdString(), Invalid.path().toStdString(), {3, 1}, {}).HasValue());
        QVERIFY(!Backend->ExtractSelected(Archive.toStdString(), Invalid.path().toStdString(), {1, 1}, {}).HasValue());
        QVERIFY(!Backend->ExtractSelected(Archive.toStdString(), Invalid.path().toStdString(), {99}, {}).HasValue());
        QVERIFY(QDir(Invalid.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    }
    void bulkDecodeAndPrivateOutputGuards()
    {
        QTemporaryDir Input, OutputDirectory, AutomaticDirectory;QVERIFY(Input.isValid());QVERIFY(OutputDirectory.isValid());
        auto Backend=MakeApprovedWcxBackend(BuiltinSevenZipOptions());std::vector<std::string> Names;
        for(int I=0;I<12;++I){const auto Name=QString("member-%1").arg(I);QVERIFY(Put(Input.filePath(Name),QByteArray(32768,char('a'+I))));Names.push_back(Name.toStdString());}
        const auto Archive=Input.filePath("solid.7z");ArchiveUpdate Create;Create.archive_=Archive.toStdString();Create.inputDirectory_=Input.path().toStdString();Create.add_=Names;Create.creation_=ArchiveCreationOptions{5,true};
        QVERIFY(Backend->Update(std::move(Create),{}).HasValue());
        auto Automatic=OperationContext{};Automatic.workload_.intent_=WorkloadIntent::Automatic;
        auto Rejected=Backend->ExtractAll(Archive.toStdString(),AutomaticDirectory.path().toStdString(),Automatic);QVERIFY(!Rejected.HasValue());QCOMPARE(Rejected.Failure().code_,"archive-batch-extract-unsupported");QVERIFY(QDir(AutomaticDirectory.path()).entryList(QDir::Files).isEmpty());
        auto Done=Backend->ExtractAll(Archive.toStdString(),OutputDirectory.path().toStdString(),{});QVERIFY2(Done.HasValue(),Done.HasValue()?"":Done.Failure().code_.c_str());
        auto Listing=Backend->Enumerate(Archive.toStdString(),false,{});QVERIFY(Listing.HasValue());std::uint64_t Ordinal=0;int Files=0;
        for(;;){auto Page=Listing.Value()->Next(3,{});QVERIFY(Page.HasValue());for(const auto& Header:Page.Value().entries_){if(!Header.directory_){const auto Number=QString::fromStdString(Header.name_).mid(7).toInt();QCOMPARE(Read(QDir(OutputDirectory.path()).filePath(QString::number(Ordinal)+".bin")),QByteArray(32768,char('a'+Number)));++Files;}++Ordinal;}if(Page.Value().end_)break;}
        QCOMPARE(Files,12);const auto Before=Read(QDir(OutputDirectory.path()).filePath("0.bin"));
        Rejected=Backend->ExtractAll(Archive.toStdString(),OutputDirectory.path().toStdString(),{});QVERIFY(!Rejected.HasValue());QCOMPARE(Rejected.Failure().code_,"7zip-batch-private-directory");QCOMPARE(Read(QDir(OutputDirectory.path()).filePath("0.bin")),Before);
    }
    void specialEntries_data() {
        QTest::addColumn<QString>("Format"); QTest::addColumn<QByteArray>("Fixture");
        QTest::newRow("zip") << QString("zip") << QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlB14mfPEQAAABEAAAAEAAAAa2VlcHByZXNlcnZlZCBwYXlsb2FkUEsDBBQAAAAAAIMYIlALSPDLBAAAAAQAAAAEAAAAbGlua2tlZXBQSwMEFAAAAAAAgxgiUAAAAAAAAAAAAAAAAAQAAABmaWZvUEsBAhQDFAAAAAAAgxgiUHXiZ88RAAAAEQAAAAQAAAAAAAAAAAAAAKSBAAAAAGtlZXBQSwECFAMUAAAAAACDGCJQC0jwywQAAAAEAAAABAAAAAAAAAAAAAAA/6EzAAAAbGlua1BLAQIUAxQAAAAAAIMYIlAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAACkEVkAAABmaWZvUEsFBgAAAAADAAMAlgAAAHsAAAAAAA==");
        QTest::newRow("7z") << QString("7z") << QByteArray::fromBase64("N3q8ryccAATOxlo3FQAAAAAAAAB6AAAAAAAAAKDGtnRwcmVzZXJ2ZWQgcGF5bG9hZGtlZXABBAYAAQkVAAcLAQABAQAMFQAIDQIJEQoBdeJnzwtI8MsAAAUDDgEgDwGAER8AawBlAGUAcAAAAGwAaQBuAGsAAABmAGkAZgBvAAAAFQ4BAACApIEAgP+hAICkERQaAQAAl1xLGcHVAQCXXEsZwdUBAJdcSxnB1QEAAA==");
    }
    void specialEntries() {
        QFETCH(QString, Format); QFETCH(QByteArray, Fixture); QTemporaryDir Dir; const auto Target = Dir.filePath("special." + Format);
        QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("added"), "new data")); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"added"}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(16, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
        for (const auto& H : Page.Value().entries_) if (H.name_ == "link" || H.name_ == "fifo") {
            QVERIFY(H.metadataRename_); QVERIFY(H.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT);
            QVERIFY(!Backend->Extract(Target.toStdString(), H, Dir.filePath("unsafe").toStdString(), {}).HasValue()); QVERIFY(!QFileInfo::exists(Dir.filePath("unsafe")));
        }
        // Renaming links never materializes a native link or a regular file.
        Locator Root{LocatorKind::Archive, Target.toStdString(), {{"wcx", "/"}}}; auto Reader = MakeWcxReadProvider({}, Root, Dir.path().toStdString(), Backend);
        std::vector<ArchiveChange> Changes;
        for (const auto& Pair : {std::pair{"link", "renamed"}, {"fifo", "pipe"}}) {
            auto At = Root; At.nesting_.back().entry_ = std::string("/") + Pair.first; auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
            Changes.push_back({ArchiveChangeKind::Rename, At.nesting_.back().entry_, std::string("/") + Pair.second, {}, Entry.Value().id_});
        }
        auto Session = BeginWcxMutation({}, Root, Reader, Dir.path().toStdString(), {}, {}, {}, Backend); QVERIFY(Session.HasValue());
        Done = Session.Value()->Prepare(Changes, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); QVERIFY(Session.Value()->Commit({}).HasValue());
        const auto Cli = QDir(root_).filePath("../sevenzip-tools/official/7z.exe"); QProcess Process;
        Process.start(Cli, {"l", "-slt", Target}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); const auto Text = Process.readAllStandardOutput(); QVERIFY(Text.contains("lrwxrwxrwx")); QVERIFY(Text.contains("prw-r--r--"));
        Process.start(Cli, {"x", "-so", Target, "renamed"}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); QCOMPARE(Process.readAllStandardOutput(), QByteArray("keep"));
        const auto Before = Read(Target); ArchiveUpdate Invalid{Target.toStdString(), Dir.path().toStdString(), {"sub/link"}, {"renamed"}}; Invalid.metadataOrigins_ = {"renamed"}; Invalid.reuseData_ = {true};
        auto Wire = EncodeArchiveUpdate(Invalid); auto Decoded = DecodeArchiveUpdate(Wire); QVERIFY(Decoded.HasValue()); QCOMPARE(Decoded.Value().reuseData_, Invalid.reuseData_);
        Done = Backend->Update(Invalid, {}); QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().code_, std::string("7zip-special-parent-change")); QCOMPARE(Read(Target), Before);
        Invalid.reuseData_.clear(); Invalid.add_ = {"added"}; Done = Backend->Update(Invalid, {}); QVERIFY(!Done.HasValue()); QCOMPARE(Read(Target), Before);
        Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {}, {"renamed", "pipe"}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue()); Page = Listed.Value()->Next(16, {}); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(2));
    }
    void archiveEnvelopes_data() {
        QTest::addColumn<QString>("Format"); QTest::addColumn<bool>("Sfx");
        QTest::newRow("7z-trailer") << QString("7z") << false; QTest::newRow("7z-sfx") << QString("7z") << true;
        QTest::newRow("zip-trailer") << QString("zip") << false; QTest::newRow("zip-prefix") << QString("zip") << true;
    }
    void archiveEnvelopes() {
        QFETCH(QString, Format); QFETCH(bool, Sfx); QTemporaryDir Dir;
        const auto Bare = Dir.filePath("bare." + Format), Target = Dir.filePath("wrapped.exe");
        const auto Cli = QDir(root_).filePath("../sevenzip-tools/official/7z.exe");
        QVERIFY(Put(Dir.filePath("keep"), "keep payload")); QVERIFY(Put(Dir.filePath("added"), "new payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); QVERIFY(Backend->Update({Bare.toStdString(), Dir.path().toStdString(), {"keep"}}, {}).HasValue());
        const auto Prefix = !Sfx ? QByteArray{} : Format == "7z" ? Read(QDir(root_).filePath("../sevenzip-tools/official/7z.sfx")) : QByteArray(512, 'x');
        if (Sfx) QVERIFY(!Prefix.isEmpty()); const QByteArray Trailer("opaque trailer\0bytes", 20);
        const auto Before = Prefix + Read(Bare) + Trailer; QVERIFY(Put(Target, Before));
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {"added"}};
        auto Small = Change; Small.maxOutputBytes_ = Prefix.size() + Trailer.size(); QVERIFY(!Backend->Update(Small, {}).HasValue()); QCOMPARE(Read(Target), Before);
        auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        const auto Bytes = Read(Target); QVERIFY(Bytes.startsWith(Prefix)); QVERIFY(Bytes.endsWith(Trailer));
        QProcess Process; Process.start(Cli, {"t", Target}); QVERIFY(Process.waitForFinished(30000)); QVERIFY2(Process.exitCode() <= 1, Process.readAllStandardOutput().constData());
        Locator Root{LocatorKind::Archive, Target.toStdString(), {{"wcx", "/"}}}; auto Reader = MakeWcxReadProvider({}, Root, Dir.path().toStdString(), Backend);
        auto At = Root; At.nesting_.back().entry_ = "/added"; auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        auto Session = BeginWcxMutation({}, Root, Reader, Dir.path().toStdString(), {}, {}, {}, Backend); QVERIFY(Session.HasValue());
        Done = Session.Value()->Prepare({{ArchiveChangeKind::Rename, "/added", "/renamed", {}, Entry.Value().id_}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); QVERIFY(Session.Value()->Commit({}).HasValue());
        QVERIFY(Read(Target).startsWith(Prefix)); QVERIFY(Read(Target).endsWith(Trailer));
        if (Sfx && Format == "7z") {
            auto Signed = Prefix; const auto Pe = qFromLittleEndian<quint32>(Signed.constData() + 60); const auto Optional = Pe + 24;
            const auto Directories = qFromLittleEndian<quint16>(Signed.constData() + Optional) == 0x20b ? 112 : 96;
            qToLittleEndian<quint32>(5, Signed.data() + Optional + Directories - 4); qToLittleEndian<quint32>(Before.size(), Signed.data() + Optional + Directories + 32); qToLittleEndian<quint32>(8, Signed.data() + Optional + Directories + 36);
            const auto Fixture = Signed + Read(Bare) + Trailer; QVERIFY(Put(Target, Fixture)); Done = Backend->Update(Change, {}); QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().code_, std::string("7zip-sfx-signature-update")); QCOMPARE(Read(Target), Fixture);
        }
    }
    void mixedZipEncryption() {
        QTemporaryDir Dir; const auto Target = Dir.filePath("mixed.zip"), Cli = QDir(root_).filePath("../sevenzip-tools/official/7z.exe");
        QProcess Process; Process.setWorkingDirectory(Dir.path());
        const QStringList Modes{"plain", "AES128", "AES192", "AES256", "ZipCrypto"};
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString()};
        for (const auto& Mode : Modes) {
            QVERIFY(Put(Dir.filePath(Mode), "original " + Mode.toUtf8())); QVERIFY(Put(Dir.filePath("new-" + Mode), "replacement " + Mode.toUtf8()));
            QStringList Args{"a", "-tzip", Target, Mode}; if (Mode != "plain") Args << "-psecret" << "-mem=" + Mode;
            Process.start(Cli, Args); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0);
            Change.add_.push_back(("new-" + Mode).toStdString()); Change.remove_.push_back(Mode.toStdString()); Change.metadataOrigins_.push_back(Mode.toStdString());
        }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); const auto Before = Read(Target);
        auto Done = Backend->Update(Change, PasswordContext("wrong")); QVERIFY(!Done.HasValue()); QCOMPARE(Read(Target), Before);
        auto Limited = Change; Limited.maxOutputBytes_ = 20; Done = Backend->Update(Limited, PasswordContext("secret")); QVERIFY(!Done.HasValue()); QCOMPARE(Read(Target), Before);
        Done = Backend->Update(Change, PasswordContext("secret")); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto Listed = Backend->Enumerate(Change.archive_, true, PasswordContext("secret")); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(16, {}); QVERIFY(Page.HasValue()); Listed.Value().reset(); QCOMPARE(Page.Value().entries_.size(), size_t(5));
        Process.start(Cli, {"l", "-slt", Target, "-psecret"}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); const auto Listing = QString::fromUtf8(Process.readAllStandardOutput());
        for (const auto& H : Page.Value().entries_) {
            const auto Name = QString::fromStdString(H.name_), Mode = Name.mid(4); QCOMPARE(H.encrypted_, Mode != "plain");
            const auto At = Listing.indexOf("Path = " + Name + "\r\n"); QVERIFY2(At >= 0, qPrintable(Listing)); const auto Block = Listing.mid(At).section("\r\n\r\n", 0, 0);
            if (Mode != "plain") { auto Expected = Mode; if (Mode.startsWith("AES")) Expected.insert(3, '-'); QVERIFY2(Block.contains("Method = " + Expected), qPrintable(Block)); }
            Process.start(Cli, {"x", "-so", Target, Name, "-psecret"}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); QCOMPARE(Process.readAllStandardOutput(), "replacement " + Mode.toUtf8());
        }
        const auto Context = PasswordContext("secret"); Locator Root{LocatorKind::Archive, Target.toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, Dir.path().toStdString(), Backend); auto At = Root; At.nesting_.back().entry_ = "/new-plain";
        auto Entry = Reader->Resolve(At, Context).get(); QVERIFY(Entry.HasValue()); auto Batch = BeginWcxMutation({}, Root, Reader, Dir.path().toStdString(), {}, Context, {}, Backend); QVERIFY(Batch.HasValue());
        auto Prepared = Batch.Value()->Prepare({{ArchiveChangeKind::Rename, "/new-plain", "/common-plain", {}, Entry.Value().id_}}, Context); QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str()); QVERIFY(Batch.Value()->Commit(Context).HasValue());
        Listed = Backend->Enumerate(Change.archive_, true, Context); QVERIFY(Listed.HasValue()); Page = Listed.Value()->Next(16, Context); QVERIFY(Page.HasValue()); bool Plain = false;
        for (const auto& H : Page.Value().entries_) if (H.name_ == "common-plain") { Plain = true; QVERIFY(!H.encrypted_); } QVERIFY(Plain);
    }
    void unknownSevenZipSecurityIsNotDiscarded() {
        // Draft ACL/unknown FilesInfo record 0x1a. The upstream decoder reports
        // UnsupportedFeatureWarning while still exposing the readable payload.
        const auto Fixture = QByteArray::fromBase64("N3q8ryccAATYnjGTEQAAAAAAAABqAAAAAAAAAP88NRtwcmVzZXJ2ZWQgcGF5bG9hZAEEBgABCREABwsBAAEBAAwRAAgKAXXiZ88AAAUBERMAawBlAGUAcAAuAHQAeAB0AAAAGQAUCgEA1B4a5zdT3QEVBgEAIIDpgRoeAAEAAAAUAAAAAQAEgAAAAAAAAAAAAAAAAAAAAAAAAAA=");
        QTemporaryDir Dir; const auto Target = Dir.filePath("security.7z"); QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("new"), "new"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(4, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
        QCOMPARE(Page.Value().entries_.size(), size_t(1)); QVERIFY(Backend->Extract(Target.toStdString(), Page.Value().entries_[0], Dir.filePath("out").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("out")), QByteArray("preserved payload"));
        for (const auto& Change : {ArchiveUpdate{Target.toStdString(), Dir.path().toStdString(), {"new"}}, ArchiveUpdate{Target.toStdString(), Dir.path().toStdString(), {}, {"keep.txt"}}}) {
            auto Done = Backend->Update(Change, {}); QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Unsupported);
            QCOMPARE(Done.Failure().code_, std::string("7zip-unrepresented-metadata-update")); QCOMPARE(Read(Target), Fixture);
        }
    }
    void legacyZipMetadata() {
        const auto Fixture = QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlAVaixCBwAAAAcAAAAIACoAa2VlcC50eHRVWAwApV0NXqZdDV7oA+kDTlUWAE5VQ1gIAGsAZQBlAHAALgB0AHgAdABwYXlsb2FkUEsBAhQAFAAAAAAAgxgiUBVqLEIHAAAABwAAAAgARAAAAAAAAAAgAAAAAAAAAGtlZXAudHh0VVgIAKVdDV6mXQ1eTlU0AE5VQ1gIAA4AawBlAGUAcAAuAHQAeAB0AGwAZQBnAGEAYwB5ACAAYwBvAG0AbQBlAG4AdABQSwUGAAAAAAEAAQB6AAAAVwAAAAAA");
        QTemporaryDir Dir; const auto Target = Dir.filePath("legacy.zip"), Name = QString::fromUtf8("새 이름.txt"); QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath(Name), "payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {Name.toStdString()}, {"keep.txt"}}; Change.metadataOrigins_ = {"keep.txt"};
        for (int Step = 0; Step < 2; ++Step) {
            auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            const auto Bytes = Read(Target); const auto Local = Bytes.indexOf(QByteArray::fromHex("55580c00")); const auto Central = Bytes.indexOf(QByteArray::fromHex("55580800")); QVERIFY(Local >= 0 && Central >= 0);
            QCOMPARE(qFromLittleEndian<quint32>(Bytes.constData() + Local + 4), 1577934245u); QCOMPARE(qFromLittleEndian<quint32>(Bytes.constData() + Central + 4), 1577934245u);
            const auto MTime = qFromLittleEndian<quint32>(Bytes.constData() + Local + 8); if (Step) QVERIFY(MTime > 1577934246u); else QCOMPARE(MTime, 1577934246u);
            QCOMPARE(qFromLittleEndian<quint32>(Bytes.constData() + Central + 8), MTime); QCOMPARE(Bytes.mid(Local + 12, 4), QByteArray::fromHex("e803e903"));
            QByteArray Unicode(Name.size() * 2, 0); for (qsizetype I = 0; I < Name.size(); ++I) qToLittleEndian<quint16>(Name[I].unicode(), Unicode.data() + I * 2);
            QCOMPARE(Bytes.count(Unicode), 2); QVERIFY(Bytes.contains(QByteArray::fromHex("6c0065006700610063007900200063006f006d006d0065006e007400")));
            auto Listed = Backend->Enumerate(Change.archive_, true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(4, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
            QCOMPARE(Page.Value().entries_.front().name_, Name.toStdString()); QVERIFY(Backend->Extract(Change.archive_, Page.Value().entries_.front(), Dir.filePath("out").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("out")), Step ? QByteArray("replacement") : QByteArray("payload"));
            Change.remove_ = {Name.toStdString()}; Change.metadataOrigins_.clear(); QVERIFY(Put(Dir.filePath(Name), "replacement"));
        }
        auto Bad = Fixture; Bad.replace("NUCX", "BAD!"); QVERIFY(Put(Target, Bad)); Change.remove_ = {"keep.txt"}; Change.metadataOrigins_ = {"keep.txt"};
        QVERIFY(!Backend->Update(Change, {}).HasValue()); QCOMPARE(Read(Target), Bad);
    }
    void zipContentHashesAndSignatures() {
        const auto Fixture = QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlAVaixCBwAAAAcAAAAIABcAa2VlcC50eHRGSxMATUQ1Mhw89IbtUJFk7eweGYH+yHBheWxvYWRQSwECFAAUAAAAAACDGCJQFWosQgcAAAAHAAAACAAXAAAAAAAAACAAAAAAAAAAa2VlcC50eHRGSxMATUQ1Mhw89IbtUJFk7eweGYH+yFBLBQYAAAAAAQABAE0AAABEAAAAAAA=");
        QTemporaryDir Dir; const auto Target = Dir.filePath("hash.zip"); QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("renamed"), "payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {"renamed"}, {"keep.txt"}}; Change.metadataOrigins_ = {"keep.txt"};
        for (const auto Data : {QByteArray("payload"), QByteArray("replacement")}) {
            QVERIFY(Put(Dir.filePath("renamed"), Data)); auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            QCOMPARE(Read(Target).count(QByteArray::fromHex("464b1300") + "MD5" + QCryptographicHash::hash(Data, QCryptographicHash::Md5)), 2);
            Change.remove_ = {"renamed"}; Change.metadataOrigins_.clear();
        }
        auto Signed = Fixture; Signed.replace(QByteArray::fromHex("464b1300"), QByteArray::fromHex("16001300")); QVERIFY(Put(Target, Signed));
        ArchiveUpdate Append{Target.toStdString(), Dir.path().toStdString(), {"renamed"}}; auto Failed = Backend->Update(Append, {}); QVERIFY(!Failed.HasValue()); QCOMPARE(Failed.Failure().category_, ErrorCategory::Unsupported); QCOMPARE(Read(Target), Signed);
        // A central-directory signature and an APK signing-block marker are
        // archive-wide contracts, independent of metadata-origin mappings.
        for (bool Apk : {false, true}) {
            auto Bytes = Fixture; auto End = Bytes.indexOf(QByteArray::fromHex("504b0506")); const auto Central = qFromLittleEndian<quint32>(Bytes.constData() + End + 16);
            if (Apk) {
                QByteArray Block(32, 0); qToLittleEndian<quint64>(24, Block.data()); qToLittleEndian<quint64>(24, Block.data() + 8); Block.replace(16, 16, "APK Sig Block 42"); Bytes.insert(Central, Block); End += Block.size(); qToLittleEndian<quint32>(Central + Block.size(), Bytes.data() + End + 16);
            } else {
                const auto Block = QByteArray::fromHex("504b05050400") + "sign"; Bytes.insert(End, Block); End += Block.size(); const auto Size = qFromLittleEndian<quint32>(Bytes.constData() + End + 12); qToLittleEndian<quint32>(Size + Block.size(), Bytes.data() + End + 12);
            }
            QVERIFY(Put(Target, Bytes)); Failed = Backend->Update(Append, {}); QVERIFY(!Failed.HasValue()); QCOMPARE(Read(Target), Bytes);
        }
        const auto Jar = Dir.filePath("signed.jar.zip"); QVERIFY(QDir().mkpath(Dir.filePath("META-INF"))); QVERIFY(Put(Dir.filePath("META-INF/TEST.SF"), "signed manifest"));
        QVERIFY(Backend->Update({Jar.toStdString(), Dir.path().toStdString(), {"META-INF/TEST.SF"}}, {}).HasValue()); const auto Before = Read(Jar); Append.archive_ = Jar.toStdString(); Failed = Backend->Update(Append, {}); QVERIFY(!Failed.HasValue()); QCOMPARE(Failed.Failure().code_, std::string("zip-jar-signature-update")); QCOMPARE(Read(Jar), Before);
    }
    void zipAlignment_data() {
        QTest::addColumn<QByteArray>("Fixture");
        QTest::newRow("apache") << qUncompress(QByteArray::fromBase64("AAAgknic7doxCsIwFIDhZ4x2EdqhglMprnoKV5dcIWAHtWAGF8HNk/QkHsJBcPAsJm0VK3iAwv+FkAfJS+Y8nlkPdSrBZTY3091yFfk4TC3PeF8ULqsesSQCAAAAAAB6y9lTebAb0ykDLK7mPPFxmFru8dFuy6y6UQYAAAAAAKCfwtc+/xQBBiqVf90A4zYjb9emN0CJJL953fLBd16UNC++80b1pvLDhfP11S9kWCOS"));
        QTest::newRow("android") << qUncompress(QByteArray::fromBase64("AAAghnic7dq9CsIwEMDxs0a7COlQwbG46toXcO2SVyi0g1qwQxfBzQfzIRykDj6LOb+wgg9Q+P9CyBFyyZzjXDY0sajjbO6mm+Uq9LFOIze7Lcs6ba9WIgEAAAAAAL1V5/tqlxeuUwZYnNxh4mOdRi62yddV2p4pAwAAAAAA0E/6tU8+RYBBEMu/boC35LVqb8BvRrdw8J0RRs+3XDYa617gR6EnH9fdAaxoInY="));
    }
    void zipAlignment() {
        QFETCH(QByteArray, Fixture); QTemporaryDir Dir; const auto Target = Dir.filePath("aligned.zip"); QVERIFY(Put(Target, Fixture));
        const auto Name = QString(180, 'n'); QVERIFY(Put(Dir.filePath(Name), QByteArray(8193, 'r'))); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {Name.toStdString()}, {"keep"}}; Change.metadataOrigins_ = {"keep"};
        auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        for (int Step = 0; Step < 2; ++Step) {
            const auto Bytes = Read(Target); const auto End = Bytes.lastIndexOf(QByteArray::fromHex("504b0506")); QVERIFY(End >= 0); auto At = qsizetype(qFromLittleEndian<quint32>(Bytes.constData() + End + 16));
            for (int I = 0; I < 2; ++I) {
                QCOMPARE(Bytes.mid(At, 4), QByteArray::fromHex("504b0102")); const auto Local = qFromLittleEndian<quint32>(Bytes.constData() + At + 42);
                const auto DataAt = Local + 30 + qFromLittleEndian<quint16>(Bytes.constData() + Local + 26) + qFromLittleEndian<quint16>(Bytes.constData() + Local + 28); QCOMPARE(DataAt % 4096, 0u);
                QCOMPARE(qFromLittleEndian<quint16>(Bytes.constData() + Local + 8), quint16(0));
                At += 46 + qFromLittleEndian<quint16>(Bytes.constData() + At + 28) + qFromLittleEndian<quint16>(Bytes.constData() + At + 30) + qFromLittleEndian<quint16>(Bytes.constData() + At + 32);
            }
            auto Listed = Backend->Enumerate(Change.archive_, true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(4, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
            for (const auto& H : Page.Value().entries_) { QVERIFY(Backend->Extract(Change.archive_, H, Dir.filePath("out").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("out")), H.name_ == "tail" ? QByteArray("tail payload") : H.name_ == "new" ? QByteArray("new") : QByteArray(8193, 'r')); }
            if (!Step) { QVERIFY(Put(Dir.filePath("new"), "new")); Done = Backend->Update({Change.archive_, Dir.path().toStdString(), {"new"}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); }
        }
    }
    void codecChains_data() {
        QTest::addColumn<QStringList>("Options"); QTest::addColumn<QString>("Method");
        QTest::newRow("lzma") << QStringList{"-m0=LZMA:d1m:lc2:lp1:pb1"} << QString("LZMA:");
        QTest::newRow("ppmd") << QStringList{"-m0=PPMd:mem1m:o6"} << QString("PPMD:o6:");
        QTest::newRow("bzip2") << QStringList{"-m0=BZip2"} << QString("BZip2");
        QTest::newRow("deflate") << QStringList{"-m0=Deflate"} << QString("Deflate");
        QTest::newRow("bcj") << QStringList{"-m0=BCJ", "-m1=LZMA2:d1m"} << QString("BCJ LZMA2:");
        QTest::newRow("delta") << QStringList{"-m0=Delta:4", "-m1=LZMA2:d1m"} << QString("Delta:4 LZMA2:");
        QTest::newRow("arm64") << QStringList{"-m0=ARM64", "-m1=LZMA2:d1m"} << QString("ARM64 LZMA2:");
    }
    void codecChains() {
        QFETCH(QStringList, Options); QFETCH(QString, Method); QTemporaryDir Dir; const auto Target = Dir.filePath("codecs.7z");
        const auto Cli = QDir(root_).filePath("../sevenzip-tools/official/7z.exe"); QVERIFY(Put(Dir.filePath("keep"), QByteArray(256 * 1024, 'k'))); QVERIFY(Put(Dir.filePath("remove"), QByteArray(4096, 'r')));
        QProcess Process; Process.setWorkingDirectory(Dir.path()); Process.start(Cli, QStringList{"a", Target, "keep", "remove", "-ms=on"} + Options); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0);
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {}, {"remove"}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QVERIFY(Put(Dir.filePath("renamed"), Read(Dir.filePath("keep")))); ArchiveUpdate Rename{Target.toStdString(), Dir.path().toStdString(), {"renamed"}, {"keep"}}; Rename.metadataOrigins_ = {"keep"};
        Done = Backend->Update(Rename, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        Process.start(Cli, {"l", "-slt", Target}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); const auto Listing = Process.readAllStandardOutput(); QVERIFY2(Listing.contains(Method.toUtf8()), Listing.constData());
        if (Method == "LZMA:") QVERIFY(Listing.contains(":lc2:lp1:pb1"));
        Process.start(Cli, {"x", "-so", Target, "renamed"}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0); QCOMPARE(Process.readAllStandardOutput(), Read(Dir.filePath("keep")));
    }
    void storedArchiveSignature() {
        QTemporaryDir Dir; const auto Name = QString("test_read_format_rar5_compressed.rar");
        QVERIFY(QFile::copy(QDir(root_).filePath(Name), Dir.filePath(Name)));
        ArchiveUpdate Create{Dir.filePath("outer.zip").toStdString(), Dir.path().toStdString(), {Name.toStdString()}};
        Create.creation_ = ArchiveCreationOptions{0, false}; auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Done = Backend->Update(Create, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto Listed = Backend->Enumerate(Create.archive_, true, {}); QVERIFY(Listed.HasValue());
        auto Page = Listed.Value()->Next(16, {}); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(1));
        QCOMPARE(Page.Value().entries_.front().name_, Name.toStdString());
    }
    void compareCreationBackends() {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_BENCH")) QSKIP("Opt-in archive backend comparison");
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const QByteArray Payload(8 * 1024 * 1024, 'z');
        QVERIFY(Put(Dir.filePath("input.bin"), Payload));
        const auto Options = BuiltinSevenZipOptions();
        auto Hosted = MakeApprovedWcxBackend(Options);
        HMODULE Module = nullptr;
        auto Unload = qScopeGuard([&] { if (Module) FreeLibrary(Module); });
        std::shared_ptr<IArchiveBackend> Direct;
        for (const auto& Mode : {QString("host-cold"), QString("host-warm"), QString("direct"), QString("cli")}) {
            const auto Target = Dir.filePath(Mode + ".7z");
            ArchiveUpdate Request{Target.toStdString(), Dir.path().toStdString(), {"input.bin"}};
            Request.creation_ = ArchiveCreationOptions{1, false};
            QElapsedTimer Timer;
            Timer.start();
            if (Mode == "cli") {
                QProcess Cli;
                Cli.setWorkingDirectory(Dir.path());
                Cli.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"),
                    {"a", "-t7z", "-mx=1", "-m0=LZMA2", "-ms=off", "-mf=off", Target, "input.bin"});
                QVERIFY(Cli.waitForFinished(60000));
                QCOMPARE(Cli.exitCode(), 0);
            } else {
                if (Mode == "direct") {
                    Module = LoadLibraryExW(reinterpret_cast<const wchar_t*>(Options.binaryPath_.utf16()), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                    QVERIFY(Module);
                    Direct = MakeSevenZipBackend(Module);
                }
                const auto Result = (Mode == "direct" ? Direct : Hosted)->Update(std::move(Request), {});
                QVERIFY2(Result.HasValue(), Result.HasValue() ? "" : Result.Failure().code_.c_str());
            }
            const auto Milliseconds = Timer.elapsed();
            QProcess Verify;
            Verify.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"), {"x", "-so", Target, "input.bin"});
            QVERIFY(Verify.waitForFinished(60000));
            QCOMPARE(Verify.exitCode(), 0);
            QCOMPARE(Verify.readAllStandardOutput(), Payload);
            qInfo() << Mode << "create-ms" << Milliseconds << "archive-bytes" << QFileInfo(Target).size();
        }
    }
    void compareExtractionBackends_data() {
        QTest::addColumn<QString>("Format");
        QTest::newRow("7z") << QStringLiteral("7z");
        QTest::newRow("zip") << QStringLiteral("zip");
    }
    void compareExtractionBackends() {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_BENCH")) QSKIP("Opt-in archive extraction comparison");
        QFETCH(QString, Format);
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const QByteArray Payload(8 * 1024 * 1024, 'z');
        QVERIFY(Put(Dir.filePath("input.bin"), Payload));
        const auto Archive = Dir.filePath("fixture." + Format);
        const auto Tool = QDir(root_).filePath("../sevenzip-tools/official/7z.exe");
        QProcess Cli;
        Cli.setWorkingDirectory(Dir.path());
        Cli.start(Tool, {"a", "-mx=1", Archive, "input.bin"});
        QVERIFY(Cli.waitForFinished(60000));
        QCOMPARE(Cli.exitCode(), 0);
        std::shared_ptr<IArchiveBackend> Backend;
        for (const auto Mode : {QStringLiteral("cold"), QStringLiteral("warm"), QStringLiteral("cli")}) {
            const bool External = Mode == "cli";
            const auto Folder = Dir.filePath(Mode);
            QVERIFY(QDir().mkpath(Folder));
            const auto Restored = QDir(Folder).filePath("input.bin");
            QElapsedTimer Timer;
            Timer.start();
            if (External) {
                Cli.start(Tool, {"x", "-y", "-o" + Folder, Archive});
                QVERIFY(Cli.waitForFinished(60000));
                QCOMPARE(Cli.exitCode(), 0);
            } else {
                if (!Backend) Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
                auto Listed = Backend->Enumerate(Archive.toStdString(), true, {});
                QVERIFY(Listed.HasValue());
                auto Page = Listed.Value()->Next(2, {});
                QVERIFY(Page.HasValue());
                QCOMPARE(Page.Value().entries_.size(), size_t(1));
                Listed.Value().reset();
                const auto Result = Backend->Extract(Archive.toStdString(), Page.Value().entries_.front(), Restored.toStdString(), {});
                QVERIFY(Result.HasValue());
            }
            const auto Elapsed = Timer.elapsed();
            QCOMPARE(Read(Restored), Payload);
            qInfo() << Format << Mode << "extract-ms" << Elapsed;
        }
    }
    void largeFile64Bit() {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_STRESS")) QSKIP("Enable HC_ARCHIVE_STRESS for the 4 GiB acceptance test");
        QTemporaryDir Dir; const auto Source = Dir.filePath("large.bin");
        constexpr qint64 Size = (qint64(1) << 32) + 4096;
        const auto Handle = CreateFileW(reinterpret_cast<const wchar_t*>(Source.utf16()), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(Handle != INVALID_HANDLE_VALUE);
        DWORD Returned = 0; const bool Sparse = DeviceIoControl(Handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Returned, nullptr);
        LARGE_INTEGER End; End.QuadPart = Size;
        const bool Sized = Sparse && SetFilePointerEx(Handle, End, nullptr, FILE_BEGIN) && SetEndOfFile(Handle); CloseHandle(Handle); QVERIFY(Sized);
        { QFile File(Source); QVERIFY(File.open(QIODevice::ReadWrite)); QCOMPARE(File.write("head"), 4); QVERIFY(File.seek(Size - 4)); QCOMPARE(File.write("tail"), 4); }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        for (const auto* Format : {"7z", "zip"}) {
            QElapsedTimer Timer; Timer.start(); const auto Target = Dir.filePath(QString("large.") + Format);
            ArchiveUpdate Create{Target.toStdString(), Dir.path().toStdString(), {"large.bin"}}; Create.creation_ = ArchiveCreationOptions{1, false};
            auto Made = Backend->Update(Create, {}); QVERIFY2(Made.HasValue(), Made.HasValue() ? "" : Made.Failure().code_.c_str());
            const auto CreateMs = Timer.restart(); auto Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue());
            auto Page = Listed.Value()->Next(2, {}); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(1));
            const auto Header = Page.Value().entries_.front(); QCOMPARE(Header.size_, uint64_t(Size)); Listed.Value().reset();
            const auto Restored = Dir.filePath("restored"); auto Extracted = Backend->Extract(Target.toStdString(), Header, Restored.toStdString(), {});
            QVERIFY2(Extracted.HasValue(), Extracted.HasValue() ? "" : Extracted.Failure().code_.c_str()); QCOMPARE(QFileInfo(Restored).size(), Size);
            QCryptographicHash Expected(QCryptographicHash::Sha256), Actual(QCryptographicHash::Sha256);
            QFile Input(Source), Output(Restored); QVERIFY(Input.open(QIODevice::ReadOnly)); QVERIFY(Output.open(QIODevice::ReadOnly));
            QVERIFY(Expected.addData(&Input)); QVERIFY(Actual.addData(&Output)); QCOMPARE(Actual.result(), Expected.result()); Output.close();
            qInfo() << "64-bit round trip" << Format << "bytes" << Size << "create-ms" << CreateMs << "read-verify-ms" << Timer.elapsed();
            QVERIFY(QFile::remove(Restored));
        }
    }
    void zip64EntryCount_data() {
        QTest::addColumn<QString>("Format");
        QTest::newRow("zip") << QStringLiteral("zip");
        QTest::newRow("7z") << QStringLiteral("7z");
    }
    void zip64EntryCount() {
        QFETCH(QString, Format);
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_STRESS")) QSKIP("Enable HC_ARCHIVE_STRESS for the ZIP64 entry-count acceptance test");
        QTemporaryDir Dir; constexpr int Count = 100001; QElapsedTimer Timer; Timer.start();
        ArchiveUpdate Create{Dir.filePath("many." + Format).toStdString(), Dir.path().toStdString()}; Create.creation_ = ArchiveCreationOptions{0, false};
        for (int I = 0; I < Count; ++I) { const auto Name = QString("entry-%1").arg(I, 6, 10, QChar('0')); QVERIFY(QDir(Dir.path()).mkdir(Name)); Create.add_.push_back(Name.toStdString() + '/'); }
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Made = Backend->Update(Create, {});
        QVERIFY2(Made.HasValue(), Made.HasValue() ? "" : Made.Failure().code_.c_str()); const auto CreateMs = Timer.restart();
        auto Listed = Backend->Enumerate(Create.archive_, true, {}); QVERIFY(Listed.HasValue()); std::set<std::string> Names;
        for (;;) { auto Page = Listed.Value()->Next(257, {}); QVERIFY(Page.HasValue()); for (const auto& Header : Page.Value().entries_) { QVERIFY(Header.directory_); QVERIFY(Names.insert(Header.name_).second); } if (Page.Value().end_) break; }
        QCOMPARE(Names.size(), size_t(Count));
        for (int I = 0; I < Count; ++I) QVERIFY(Names.contains(QString("entry-%1").arg(I, 6, 10, QChar('0')).toStdString()));
        qInfo() << Format << "entries" << Count << "input-and-create-ms" << CreateMs << "paged-read-ms" << Timer.elapsed();
        Listed.Value().reset(); QVERIFY(QDir(Dir.path()).mkdir("renamed"));
        ArchiveUpdate Rename{Create.archive_, Dir.path().toStdString(), {"renamed/"}, {"entry-000000"}}; Rename.metadataOrigins_ = {"entry-000000"};
        auto Changed = Backend->Update(Rename, {}); QVERIFY2(Changed.HasValue(), Changed.HasValue() ? "" : Changed.Failure().code_.c_str());
        Listed = Backend->Enumerate(Create.archive_, true, {}); QVERIFY(Listed.HasValue()); Names.clear();
        for (;;) { auto Page = Listed.Value()->Next(257, {}); QVERIFY(Page.HasValue()); for (const auto& H : Page.Value().entries_) QVERIFY(Names.insert(H.name_).second); if (Page.Value().end_) break; }
        QCOMPARE(Names.size(), size_t(Count)); QVERIFY(Names.contains("renamed")); QVERIFY(!Names.contains("entry-000000"));
    }
    void zip64OffsetMetadata() {
        if (!qEnvironmentVariableIsSet("HC_ARCHIVE_STRESS")) QSKIP("Enable HC_ARCHIVE_STRESS for ZIP64 metadata offsets beyond 4 GiB");
        QTemporaryDir Dir; const auto Source = Dir.filePath("large"); constexpr qint64 Size = (qint64(1) << 32) + 4096;
        const auto Handle = CreateFileW(reinterpret_cast<const wchar_t*>(Source.utf16()), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr); QVERIFY(Handle != INVALID_HANDLE_VALUE);
        DWORD Returned = 0; LARGE_INTEGER End; End.QuadPart = Size;
        const bool Sized = DeviceIoControl(Handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Returned, nullptr) && SetFilePointerEx(Handle, End, nullptr, FILE_BEGIN) && SetEndOfFile(Handle); CloseHandle(Handle); QVERIFY(Sized);
        QVERIFY(Put(Dir.filePath("meta"), "metadata payload")); QVERIFY(Put(Dir.filePath("renamed-meta"), "metadata payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); const auto Target = Dir.filePath("offsets.zip"); QElapsedTimer Timer; Timer.start();
        ArchiveUpdate Create{Target.toStdString(), Dir.path().toStdString(), {"large", "meta"}}; Create.creation_ = ArchiveCreationOptions{0, false};
        auto Done = Backend->Update(Create, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); QVERIFY(QFileInfo(Target).size() > Size);
        ArchiveUpdate Rename{Create.archive_, Dir.path().toStdString(), {"renamed-meta"}, {"meta"}}; Rename.metadataOrigins_ = {"meta"};
        Done = Backend->Update(Rename, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QFile File(Target); QVERIFY(File.open(QIODevice::ReadOnly)); QVERIFY(File.seek(File.size() - 4096)); const auto Tail = File.readAll(); File.close();
        const auto Last = Tail.lastIndexOf(QByteArray::fromHex("504b0102")); QVERIFY(Last >= 0); QCOMPARE(qFromLittleEndian<quint32>(Tail.constData() + Last + 42), UINT32_MAX);
        QVERIFY(Tail.contains(QByteArray::fromHex("504b0606"))); QVERIFY(Tail.contains("renamed-meta"));
        // The official tool reads all stored bytes and checks CRCs independently.
        QProcess Check; Check.start(QDir(root_).filePath("../sevenzip-tools/official/7z.exe"), {"t", Target, "-y"}); QVERIFY(Check.waitForFinished(120000)); QCOMPARE(Check.exitCode(), 0);
        qInfo() << "ZIP64 metadata offset round trip bytes" << Size << "elapsed-ms" << Timer.elapsed();
    }
    void creation_data() {
        QTest::addColumn<QString>("Format"); QTest::addColumn<bool>("Solid"); QTest::addColumn<bool>("Encrypt"); QTest::addColumn<unsigned>("Level");
        for (const auto Format : {QString("7z"), QString("zip")}) for (const auto Level : {0u, 5u, 9u})
            QTest::newRow(qPrintable(Format + QString::number(Level))) << Format << false << false << Level;
        QTest::newRow("solid") << QString("7z") << true << false << 5u;
        QTest::newRow("7z-aes") << QString("7z") << true << true << 5u;
        QTest::newRow("zip-aes") << QString("zip") << false << true << 5u;
    }
    void creation() {
        QFETCH(QString, Format); QFETCH(bool, Solid); QFETCH(bool, Encrypt); QFETCH(unsigned, Level);
        QTemporaryDir Dir; QVERIFY(QDir().mkdir(Dir.filePath("input"))); QVERIFY(QDir().mkdir(Dir.filePath("input/empty")));
        const auto Data = QByteArray(2 * 1024 * 1024, 'z'); QVERIFY(Put(Dir.filePath("input/한글.txt"), Data)); QVERIFY(Put(Dir.filePath("input/zero"), {})); QVERIFY(Put(Dir.filePath("input/second"), "second payload"));
        const auto Target = Dir.filePath("result." + Format);
        ArchiveUpdate Update{Target.toStdString(), Dir.filePath("input").toStdString(), {"한글.txt", "zero", "empty/", "second"}};
        Update.encrypt_ = Encrypt; Update.creation_ = ArchiveCreationOptions{Level, Solid};
        const auto Wire = EncodeArchiveUpdate(Update); auto Decoded = DecodeArchiveUpdate(Wire); QVERIFY(Decoded.HasValue()); QCOMPARE(Decoded.Value().creation_->level_, Level);
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Context = PasswordContext("secret");
        auto Done = Backend->Update(Update, Context); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto Listed = Backend->Enumerate(Target.toStdString(), true, Context); QVERIFY2(Listed.HasValue(), Listed.HasValue() ? "" : Listed.Failure().code_.c_str());
        auto Page = Listed.Value()->Next(16, Context); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str()); QCOMPARE(Page.Value().entries_.size(), size_t(4));
        Listed.Value().reset(); bool Found = false;
        for (const auto& H : Page.Value().entries_) if (H.name_ == "한글.txt") {
            Found = true; QCOMPARE(H.encrypted_, Encrypt); QVERIFY(Backend->Extract(Target.toStdString(), H, Dir.filePath("restored").toStdString(), Context).HasValue()); QCOMPARE(Read(Dir.filePath("restored")), Data);
        }
        QVERIFY(Found); QVERIFY(!GetModuleHandleW(L"7z.dll"));
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS");
        if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath(QString::fromLatin1(QTest::currentDataTag()) + "." + Format), Read(Target))); }
    }
    void updateAndFailureAtomicity_data() { QTest::addColumn<QString>("Format"); QTest::newRow("7z") << QString("7z"); QTest::newRow("zip") << QString("zip"); QTest::newRow("zipx") << QString("zipx"); }
    void updateAndFailureAtomicity() {
        QFETCH(QString, Format); QTemporaryDir Dir; QVERIFY(QDir().mkdir(Dir.filePath("input")));
        QVERIFY(Put(Dir.filePath("input/keep"), QByteArray(1024 * 1024, 'k'))); QVERIFY(Put(Dir.filePath("input/remove"), "remove"));
        const auto Target = Dir.filePath("result." + Format); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Create{Target.toStdString(), Dir.filePath("input").toStdString(), {"keep", "remove"}}; Create.creation_ = ArchiveCreationOptions{5, false};
        auto Made = Backend->Update(Create, {}); QVERIFY2(Made.HasValue(), Made.HasValue() ? "" : Made.Failure().code_.c_str());
        const auto Before = Read(Target); QVERIFY(Put(Dir.filePath("input/new"), "new payload"));
        ArchiveUpdate Change{Target.toStdString(), Dir.filePath("input").toStdString(), {"new"}, {"remove"}};
        auto Limited = Change; Limited.maxOutputBytes_ = 10; auto Failed = Backend->Update(Limited, {}); QVERIFY(!Failed.HasValue()); QCOMPARE(Read(Target), Before);
        std::stop_source Stop; Stop.request_stop(); OperationContext Cancel; Cancel.stopToken_ = Stop.get_token(); QVERIFY(!Backend->Update(Change, Cancel).HasValue()); QCOMPARE(Read(Target), Before);
        auto Bad = Change; Bad.add_ = {"../escape"}; QVERIFY(!Backend->Update(Bad, {}).HasValue()); QCOMPARE(Read(Target), Before);
        Bad = Change; Bad.add_ = {"KEEP"}; QVERIFY(!Backend->Update(Bad, {}).HasValue()); QCOMPARE(Read(Target), Before);
        auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto List = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(List.HasValue()); auto Page = List.Value()->Next(16, {}); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(2)); List.Value().reset();
        for (const auto& H : Page.Value().entries_) { QVERIFY(H.name_ != "remove"); QVERIFY(Backend->Extract(Target.toStdString(), H, Dir.filePath("restored").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("restored")), Read(Dir.filePath("input/" + QString::fromStdString(H.name_)))); }
        ArchiveUpdate Empty{Target.toStdString(), Dir.filePath("input").toStdString(), {}, {"new", "keep"}};
        Done = Backend->Update(Empty, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        List = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(List.HasValue()); Page = List.Value()->Next(16, {}); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().entries_.empty());
    }
    void unsupportedUpdatesPreserveOriginal() {
        QTemporaryDir Dir; auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        QVERIFY(Put(Dir.filePath("new"), "new"));
        for (const auto* Name : {"test_read_format_rar5_compressed.rar", "split.7z.001"}) {
            const auto Source = QDir(root_).filePath(Name); if (!QFileInfo::exists(Source)) continue;
            const auto Target = Dir.filePath(Name); QVERIFY(QFile::copy(Source, Target)); const auto Before = Read(Target);
            auto Result = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"new"}}, PasswordContext("secret"));
            QVERIFY(!Result.HasValue()); QCOMPARE(Read(Target), Before);
        }
    }
    void encryptedUpdate_data() {
        QTest::addColumn<QString>("Name");
        for (const auto* Name : {"encrypted.7z", "content-encrypted.7z", "aes.zip", "aes128.zip", "aes192.zip", "zipcrypto.zip"}) QTest::newRow(Name) << QString(Name);
    }
    void encryptedUpdate() {
        QFETCH(QString, Name); QTemporaryDir Dir; const auto Target = Dir.filePath(Name);
        if (Name == "content-encrypted.7z" || Name == "aes128.zip" || Name == "aes192.zip") {
            const auto Cli = qEnvironmentVariable("HC_SEVENZIP_CLI", QDir(root_).filePath("../sevenzip-tools/official/7z.exe")); QVERIFY(QFileInfo::exists(Cli));
            QStringList Args{"a", Target, "-psecret", "-mx=1", "-y"};
            if (Name.endsWith(".7z")) Args << "-t7z" << "-mhe=off";
            else Args << "-tzip" << (Name == "aes128.zip" ? "-mem=AES128" : "-mem=AES192");
            Args << "*"; QProcess Process; Process.setWorkingDirectory(QDir(root_).filePath("input")); Process.start(Cli, Args);
            QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0);
        } else QVERIFY(QFile::copy(QDir(root_).filePath(Name), Target));
        const auto Before = Read(Target); QVERIFY(Put(Dir.filePath("new"), "new encrypted payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {"new"}, {"payload.bin"}};
        auto Done = Backend->Update(Change, PasswordContext("wrong")); QVERIFY(!Done.HasValue()); QCOMPARE(Read(Target), Before);
        OperationContext Cancel; Cancel.passwordPrompt_ = [](const std::string&, unsigned, const OperationContext&) -> Result<hc::storage::Password> { return Error{ErrorCategory::Cancelled, "cancel-password"}; };
        Done = Backend->Update(Change, Cancel); QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Cancelled); QCOMPARE(Read(Target), Before);
        const auto Context = PasswordContext("secret"); Done = Backend->Update(Change, Context); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto UnprotectedHeaders = Backend->Enumerate(Target.toStdString(), false, {});
        QCOMPARE(UnprotectedHeaders.HasValue(), Name != "encrypted.7z"); if (UnprotectedHeaders.HasValue()) UnprotectedHeaders.Value().reset();
        auto Listed = Backend->Enumerate(Target.toStdString(), true, Context); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(64, Context); QVERIFY(Page.HasValue()); Listed.Value().reset();
        bool Found = false;
        for (const auto& H : Page.Value().entries_) {
            QVERIFY(H.name_ != "payload.bin"); if (H.directory_) continue; if (H.size_ || Name.endsWith(".zip")) QVERIFY(H.encrypted_);
            Done = Backend->Extract(Target.toStdString(), H, Dir.filePath("restored").toStdString(), Context); QVERIFY(Done.HasValue());
            if (H.name_ == "new") { Found = true; QCOMPARE(Read(Dir.filePath("restored")), QByteArray("new encrypted payload")); }
            else QCOMPARE(Read(Dir.filePath("restored")), Read(QDir(root_).filePath("input/" + QString::fromStdString(H.name_))));
        }
        QVERIFY(Found);
        for (const auto& Names : {std::pair{"new", "renamed-new"}, std::pair{"renamed-new", "new"}}) {
            Locator Root{LocatorKind::Archive, Target.toStdString(), {{"wcx", "/"}}};
            auto Reader = MakeWcxReadProvider({}, Root, Dir.path().toStdString(), Backend); auto At = Root; At.nesting_.back().entry_ = std::string("/") + Names.first;
            auto Entry = Reader->Resolve(At, Context).get(); QVERIFY(Entry.HasValue());
            auto Batch = BeginWcxMutation({}, Root, Reader, Dir.path().toStdString(), {}, Context, {}, Backend); QVERIFY(Batch.HasValue());
            auto Prepared = Batch.Value()->Prepare({{ArchiveChangeKind::Rename, At.nesting_.back().entry_, std::string("/") + Names.second, {}, Entry.Value().id_}}, Context);
            QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str()); QVERIFY(Batch.Value()->Commit(Context).HasValue());
        }
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS");
        if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath("updated-" + Name), Read(Target))); }
    }
    void solidUpdatePreservation() {
        QTemporaryDir Dir; QVERIFY(Put(Dir.filePath("keep"), QByteArray(1024 * 1024, 'k'))); QVERIFY(Put(Dir.filePath("remove"), "remove")); QVERIFY(Put(Dir.filePath("new"), "new"));
        const auto Target = Dir.filePath("solid.7z"); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Create{Target.toStdString(), Dir.path().toStdString(), {"keep", "remove"}}; Create.creation_ = ArchiveCreationOptions{5, true};
        auto Done = Backend->Update(Create, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        // Appending preserves the original block and its stored dictionary.
        Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"new"}}, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {}, {"remove"}}, {});
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        auto List = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(List.HasValue()); auto Page = List.Value()->Next(16, {}); QVERIFY(Page.HasValue()); List.Value().reset();
        QCOMPARE(Page.Value().entries_.size(), size_t(2));
        for (const auto& H : Page.Value().entries_) { QVERIFY(H.name_ != "remove"); QVERIFY(Backend->Extract(Target.toStdString(), H, Dir.filePath("restored").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("restored")), Read(Dir.filePath(QString::fromStdString(H.name_)))); }
    }
    void zipCommentsAndExtraFields() {
        QTemporaryDir Dir; const auto Target = Dir.filePath("comments.zip");
        // Stored ZIP with archive/file comments and an opaque 0xCAFE extra field
        // in both headers. This fixture is independent of the SDK writer.
        const auto Fixture = QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlB14mfPEQAAABEAAAAIAAgAa2VlcC50eHT+ygQAQUJDRHByZXNlcnZlZCBwYXlsb2FkUEsBAhQAFAAAAAAAgxgiUHXiZ88RAAAAEQAAAAgACAANAAAAAAAgAAAAAAAAAGtlZXAudHh0/soEAEFCQ0RlbnRyeSBjb21tZW50UEsFBgAAAAABAAEASwAAAD8AAAAPAGFyY2hpdmUgY29tbWVudA==");
        QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("new"), "new")); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"new"}}, {});
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        const auto After = Read(Target); QVERIFY(After.endsWith("archive comment")); QVERIFY(After.contains("entry comment"));
        QCOMPARE(After.count(QByteArray::fromHex("feca040041424344")), 2); QVERIFY(After.contains("preserved payload"));
        // Unmapped metadata and opaque extra fields must not be silently lost.
        Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"new"}, {"keep.txt", "new"}}, {});
        QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Unsupported); QCOMPARE(Read(Target), After);
        ArchiveUpdate Mapped{Target.toStdString(), Dir.path().toStdString(), {"new"}, {"keep.txt", "new"}}; Mapped.metadataOrigins_ = {"keep.txt"};
        Done = Backend->Update(Mapped, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QCOMPARE(Read(Target).count(QByteArray::fromHex("feca040041424344")), 2);
        QVERIFY(Read(Target).contains("entry comment")); QVERIFY(Read(Target).endsWith("archive comment"));
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS"); if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath("comments.zip"), Read(Target))); }
    }
    void remoteFileServesItsLocalCopy() {
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.zip");
        const auto Bytes = RandomBytes(5 * 1024 * 1024 + 123, 1); QVERIFY(Put(Path, Bytes));
        {
            auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(File->Size(), quint64(Bytes.size()));
            QCOMPARE(RemoteArchiveFile::Open(Path, CachePolicy(Cache)), File);
            QCOMPARE(ReadRemote(*File, 0, 100), Bytes.first(100));
            QCOMPARE(ReadRemote(*File, 3 * 1024 * 1024 + 7, 200000), Bytes.mid(3 * 1024 * 1024 + 7, 200000));
            QCOMPARE(ReadRemote(*File, quint64(Bytes.size()) - 10, 100), Bytes.last(10));
            QCOMPARE(ReadRemote(*File, quint64(Bytes.size()), 100), QByteArray());
            QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes);
            QVERIFY(File->Count().serverBytes_ <= quint64(Bytes.size()) + 1024 * 1024);
            // The archive cannot change while it is read, as with every archive reader.
            QFile Writer(Path); QVERIFY(!Writer.open(QIODevice::ReadWrite));
        }
        QCOMPARE(CacheFiles(Cache).size(), 1);
        {
            auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File);
            QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes);
            QCOMPARE(File->Count().serverReads_, 0u);
        }
        // Released: the archive can be deleted at once.
        QVERIFY(QFile::remove(Path));
    }
    void remoteFileIgnoresDamagedAndOldCopies() {
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.rar");
        auto Bytes = RandomBytes(2 * 1024 * 1024, 2); QVERIFY(Put(Path, Bytes));
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); }
        QCOMPARE(CacheFiles(Cache).size(), 1);
        const auto Copy = Cache.filePath(CacheFiles(Cache).first());
        {
            QFile File(Copy); QVERIFY(File.open(QIODevice::ReadWrite)); const auto Middle = File.size() - Bytes.size() / 2;
            QVERIFY(File.seek(Middle)); QByteArray One = File.read(1); One[0] = char(One[0] ^ 1); QVERIFY(File.seek(Middle)); QCOMPARE(File.write(One), 1);
        }
        {
            auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes);
            const auto Server = File->Count().serverBytes_; QVERIFY2(Server > 0 && Server <= 1024 * 1024, qPrintable(QString::number(Server)));
        }
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); QCOMPARE(File->Count().serverReads_, 0u); }
        // Another content under the same name and size, and even with the old time.
        const auto Time = QFileInfo(Path).lastModified(); Bytes = RandomBytes(Bytes.size(), 3); QVERIFY(Put(Path, Bytes));
        { QFile File(Path); QVERIFY(File.open(QIODevice::ReadWrite)); QVERIFY(File.setFileTime(Time, QFileDevice::FileModificationTime)); }
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); }
        // A copy that is only a stump, or no copy at all.
        for (const auto& Name : CacheFiles(Cache)) { QFile File(Cache.filePath(Name)); QVERIFY(File.resize(5000)); }
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); }
        for (const auto& Name : CacheFiles(Cache)) QVERIFY(Put(Cache.filePath(Name), "nonsense"));
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); }
    }
    void remoteFileLeavesNoTracesWhenPrivate() {
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.zip");
        const auto Bytes = RandomBytes(3 * 1024 * 1024, 4); QVERIFY(Put(Path, Bytes));
        ContentCachePolicy Private; Private.keepOpen_ = true;
        { auto File = RemoteArchiveFile::Open(Path, Private); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes);
          const auto Reads = File->Count().serverReads_; QCOMPARE(ReadRemote(*File, 1000, 50000), Bytes.mid(1000, 50000)); QCOMPARE(File->Count().serverReads_, Reads); }
        QVERIFY(CacheFiles(Cache).isEmpty());
        // Private reading that begins while the book is open takes the copy away.
        {
            auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, 2000000), Bytes.first(2000000)); QCOMPARE(CacheFiles(Cache).size(), 1);
            QCOMPARE(RemoteArchiveFile::Open(Path, Private), File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes);
        }
        QVERIFY(CacheFiles(Cache).isEmpty());
        // No room at all is the same as no cache.
        { auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache, 0)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); }
        QVERIFY(CacheFiles(Cache).isEmpty());
    }
    void remoteFileCacheStaysWithinItsLimit() {
        QTemporaryDir Root, Cache; constexpr quint64 Limit = 16 * 1024 * 1024; QByteArray First;
        QVERIFY(Put(Cache.filePath("other.txt"), "kept"));
        for (int Index = 0; Index < 8; ++Index) {
            const auto Path = Root.filePath(QString("%1.rar").arg(Index)); const auto Bytes = RandomBytes(4 * 1024 * 1024, 10 + Index); QVERIFY(Put(Path, Bytes));
            auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache, Limit)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); File.reset();
            // The size of a sparse file is only exact when its blocks are written out.
            for (const auto& Name : CacheFiles(Cache)) {
                const auto Copy = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Cache.filePath(Name)).utf16()), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                QVERIFY(Copy != INVALID_HANDLE_VALUE); FlushFileBuffers(Copy); CloseHandle(Copy);
            }
            const auto Used = native::ContentCacheBytes(QDir::toNativeSeparators(Cache.path()).toStdWString());
            QVERIFY2(Used && Used <= Limit + 512 * 1024, qPrintable(QString::number(Used))); QTest::qWait(20);
        }
        // The last book is still here, the first is not.
        for (const int Index : {7, 0}) {
            auto File = RemoteArchiveFile::Open(Root.filePath(QString("%1.rar").arg(Index)), CachePolicy(Cache, Limit)); QVERIFY(File);
            QCOMPARE(ReadRemote(*File, 0, 4 * 1024 * 1024), RandomBytes(4 * 1024 * 1024, 10 + Index)); QCOMPARE(File->Count().serverReads_ == 0, Index == 7);
        }
        // A book larger than the whole limit is read correctly and leaves the limit alone.
        const auto Path = Root.filePath("large.rar"); const auto Bytes = RandomBytes(24 * 1024 * 1024, 99); QVERIFY(Put(Path, Bytes));
        auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache, Limit)); QVERIFY(File);
        QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); QCOMPARE(ReadRemote(*File, 5, 100000), Bytes.mid(5, 100000));
        const auto Folder = QDir::toNativeSeparators(Cache.path()).toStdWString(); QVERIFY(native::ContentCacheBytes(Folder) <= Limit + 512 * 1024);
        // Emptying leaves the copy that is being read and every other file.
        native::TrimContentCache(Folder, 0); QCOMPARE(CacheFiles(Cache).size(), 1); File.reset();
        QCOMPARE(native::TrimContentCache(Folder, 0), 0u); QVERIFY(CacheFiles(Cache).isEmpty()); QVERIFY(QFile::exists(Cache.filePath("other.txt")));
    }
    void remoteFileReadsAhead() {
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.zip");
        const auto Bytes = RandomBytes(40 * 1024 * 1024, 5); QVERIFY(Put(Path, Bytes));
        auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File);
        // Before a page is asked for only the start and the directory are fetched.
        QTRY_VERIFY(File->Count().serverBytes_ >= 1024 * 1024); QTest::qWait(300); QVERIFY(File->Count().serverBytes_ <= 2 * 1024 * 1024);
        File->ReadsEntries(); QCOMPARE(ReadRemote(*File, 20 * 1024 * 1024, 1000), Bytes.mid(20 * 1024 * 1024, 1000));
        QTRY_VERIFY(File->Count().serverBytes_ >= 16 * 1024 * 1024); QTest::qWait(200); QVERIFY(File->Count().serverBytes_ <= 24 * 1024 * 1024);
        // Whoever stays gets the whole book, also the part in front of the reader.
        QTRY_VERIFY_WITH_TIMEOUT(File->Count().serverBytes_ >= quint64(Bytes.size()), 15000); QTest::qWait(100);
        const auto Reads = File->Count().serverReads_; QCOMPARE(ReadRemote(*File, 0, quint32(Bytes.size())), Bytes); QCOMPARE(File->Count().serverReads_, Reads);
    }
    void remoteFileLetsGoWhenUnused() {
        // The viewer went on to another file. The book it has left can be renamed, changed and opened again.
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.zip");
        const auto Free = [&] {
            const auto Alone = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Path).utf16()), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (Alone != INVALID_HANDLE_VALUE) CloseHandle(Alone);
            return Alone != INVALID_HANDLE_VALUE;
        };
        const auto Bytes = RandomBytes(6 * 1024 * 1024 + 5, 21); QVERIFY(Put(Path, Bytes));
        auto File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); File->ReadsEntries();
        const auto* First = File.get(); RemoteArchiveFile::Keeper Kept(File);
        QCOMPARE(ReadRemote(*File, 0, 1000), Bytes.first(1000));
        QTest::qWait(1600); QVERIFY(!Free()); // A reader that pauses keeps its book.
        File.reset(); QTRY_VERIFY_WITH_TIMEOUT(Free(), 3000);
        File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(File.get() == First, true);
        QCOMPARE(ReadRemote(*File, 3 * 1024 * 1024, 70000), Bytes.mid(3 * 1024 * 1024, 70000)); QVERIFY(!Free());
        File.reset(); const auto Other = RandomBytes(Bytes.size(), 22); QTRY_VERIFY_WITH_TIMEOUT(Put(Path, Other), 3000);
        File = RemoteArchiveFile::Open(Path, CachePolicy(Cache)); QVERIFY(File); QCOMPARE(ReadRemote(*File, 0, quint32(Other.size())), Other);
    }
    void remoteFileServesSeveralReaders() {
        QTemporaryDir Root, Cache; const auto Path = Root.filePath("book.zip");
        const auto Bytes = RandomBytes(12 * 1024 * 1024 + 77, 6); QVERIFY(Put(Path, Bytes)); std::atomic_int Wrong = 0;
        for (const bool Disk : {true, false}) {
            auto File = RemoteArchiveFile::Open(Path, Disk ? CachePolicy(Cache) : ContentCachePolicy{}); QVERIFY(File); File->ReadsEntries();
            std::vector<std::jthread> Readers;
            for (int Index = 0; Index < 6; ++Index) Readers.emplace_back([&, Index] {
                std::mt19937 Next(quint32(100 + Index));
                for (int Step = 0; Step < 300; ++Step) {
                    const auto At = Next() % quint32(Bytes.size()); const auto Size = quint32(1 + Next() % 300000);
                    if (ReadRemote(*File, At, Size) != Bytes.mid(At, Size)) ++Wrong;
                }
            });
            Readers.clear(); QCOMPARE(Wrong.load(), 0);
        }
        // A cancelled request ends, and the next one works again.
        auto File = RemoteArchiveFile::Open(Path, ContentCachePolicy{}); QVERIFY(File);
        char Data[16]{}; std::uint32_t Done = 0;
        if (!File->Read(9 * 1024 * 1024, Data, sizeof(Data), Done, [] { return true; })) QCOMPARE(GetLastError(), DWORD(ERROR_CANCELLED));
        QCOMPARE(ReadRemote(*File, 9 * 1024 * 1024, 16), Bytes.mid(9 * 1024 * 1024, 16));
    }
    void remoteArchiveKinds_data() {
        QTest::addColumn<QString>("Suffix"); QTest::addColumn<bool>("Solid"); QTest::addColumn<bool>("Encrypt");
        QTest::newRow("zip") << "zip" << false << false; QTest::newRow("zip-password") << "zip" << false << true;
        QTest::newRow("7z") << "7z" << false << false; QTest::newRow("7z-solid") << "7z" << true << false; QTest::newRow("7z-solid-password") << "7z" << true << true;
    }
    void remoteArchiveKinds() {
        // Two programs read one archive on a server at the same time and share its local copy.
        QFETCH(QString, Suffix); QFETCH(bool, Solid); QFETCH(bool, Encrypt);
        QTemporaryDir Input, Cache; const auto Local = QDir::cleanPath(Input.filePath("book." + Suffix));
        std::vector<QByteArray> Data; ArchiveUpdate Create{Local.toStdString(), Input.path().toStdString(), {}};
        for (int Index = 0; Index < 12; ++Index) {
            const auto Name = QString("page-%1.bin").arg(Index, 2, 10, QChar('0'));
            Data.push_back(RandomBytes(300000 + Index * 1111, quint32(40 + Index))); QVERIFY(Put(Input.filePath(Name), Data.back())); Create.add_.push_back(Name.toStdString());
        }
        Create.encrypt_ = Encrypt; Create.creation_ = ArchiveCreationOptions{1, Solid}; const auto Context = Encrypt ? PasswordContext("secret") : OperationContext{};
        { auto Done = MakeApprovedWcxBackend(BuiltinSevenZipOptions())->Update(Create, Context); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); }
        const auto Shared = "//localhost/" + Local.left(1) + "$" + Local.mid(2);
        if (!QFileInfo::exists(Shared)) QSKIP("The administrative share of this computer is not available.");
        const auto ReadAll = [&]() -> std::string {
            auto Options = BuiltinSevenZipOptions(); Options.contentCache_ = CachePolicy(Cache); auto Backend = MakeApprovedWcxBackend(Options);
            const auto Close = qScopeGuard([&] { CloseApprovedWcxBackend(Backend); });
            auto Listed = Backend->Enumerate(Shared.toStdString(), false, Context); if (!Listed.HasValue()) return Listed.Failure().code_;
            auto Page = Listed.Value()->Next(64, Context); if (!Page.HasValue()) return Page.Failure().code_; Listed.Value().reset();
            if (Page.Value().entries_.size() != Data.size()) return "entries";
            for (const std::vector<std::uint32_t>& Ordinals : {std::vector<std::uint32_t>{0, 1, 2, 3}, {9, 10, 11}, {4, 5}}) {
                auto Stream = Backend->OpenReadSession(Shared.toStdString(), Ordinals, Context); if (!Stream.HasValue()) return Stream.Failure().code_;
                for (const auto Ordinal : Ordinals) {
                    QByteArray Got;
                    for (;;) {
                        auto Chunk = Stream.Value()->Read(Ordinal, 128 * 1024, Context); if (!Chunk.HasValue()) return Chunk.Failure().code_;
                        Got.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size())); if (Chunk.Value().eof_) break;
                    }
                    const auto Name = QString::fromStdString(Page.Value().entries_[Ordinal].name_); if (Got != Data[size_t(Name.mid(5, 2).toInt())]) return "content of " + Name.toStdString();
                }
            }
            return {};
        };
        for (int Round = 0; Round < 2; ++Round) {
            auto Other = std::async(std::launch::async, ReadAll); const auto Mine = ReadAll();
            QCOMPARE(QString::fromStdString(Mine), QString()); QCOMPARE(QString::fromStdString(Other.get()), QString());
        }
        QCOMPARE(CacheFiles(Cache).size(), 1);
        // Closing the last reader leaves the archive free for the user.
        QTRY_VERIFY_WITH_TIMEOUT(QFile::remove(Local) || !QFileInfo::exists(Local), 3000);
    }
    void sevenZipPosixMetadata() {
        // Copy archive with an uncompressed header carrying UNIX mode 0100751;
        // both header CRCs were rebuilt independently and checked by official 7z.
        const auto Fixture = QByteArray::fromBase64("N3q8ryccAARTh/QQEQAAAAAAAABKAAAAAAAAAPc9pPBwcmVzZXJ2ZWQgcGF5bG9hZAEEBgABCREABwsBAAEBAAwRAAgKAXXiZ88AAAUBERMAawBlAGUAcAAuAHQAeAB0AAAAGQAUCgEA1B4a5zdT3QEVBgEAIIDpgQAA");
        QTemporaryDir Dir; const auto Target = Dir.filePath("posix.7z"); QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("renamed.txt"), "preserved payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {"renamed.txt"}, {"keep.txt"}}; Change.metadataOrigins_ = {"keep.txt"};
        for (int Step = 0; Step < 2; ++Step) {
            auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            auto Listed = Backend->Enumerate(Change.archive_, true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(2, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
            QCOMPARE(Page.Value().entries_.size(), size_t(1)); const auto& Header = Page.Value().entries_[0]; QCOMPARE(Header.attributes_ >> 16, 0100751u);
            QVERIFY(Backend->Extract(Change.archive_, Header, Dir.filePath("restored").toStdString(), {}).HasValue()); QCOMPARE(Read(Dir.filePath("restored")), Step ? QByteArray("replacement payload") : QByteArray("preserved payload"));
            Change.remove_ = {"renamed.txt"}; Change.metadataOrigins_.clear(); QVERIFY(Put(Dir.filePath("renamed.txt"), "replacement payload"));
        }
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS"); if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath("posix.7z"), Read(Target))); }
    }
    void zipSecurityAndPosixMetadata_data() {
        QTest::addColumn<QByteArray>("Fixture");
        // Independent Python zipfile fixtures: UNIX 0100751, UID 1000/GID 1001,
        // a stored NT security descriptor and distinct local/central extensions.
        QTest::newRow("dos-times") << QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlB14mfPEQAAABEAAAAIAD8Aa2VlcC50eHRTRB8AFAAAAAAAACW8ltsBAASAAAAAAAAAAAAAAAAAAAAAAHV4CwABBOgDAAAE6QMAAO++CQBsb2NhbC10YWdwcmVzZXJ2ZWQgcGF5bG9hZFBLAQIUAxQAAAAAAIMYIlB14mfPEQAAABEAAAAIAD8ADQAAAAAAIADpgQAAAABrZWVwLnR4dFNEHwAUAAAAAAAAJbyW2wEABIAAAAAAAAAAAAAAAAAAAAAAdXgLAAEE6AMAAATpAwAA774JAGNlbnRyLXRhZ2VudHJ5IGNvbW1lbnRQSwUGAAAAAAEAAQCCAAAAdgAAAA8AYXJjaGl2ZSBjb21tZW50");
        QTest::newRow("unix-times") << QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlB14mfPEQAAABEAAAAIAFAAa2VlcC50eHRTRB8AFAAAAAAAACW8ltsBAASAAAAAAAAAAAAAAAAAAAAAAHV4CwABBOgDAAAE6QMAAO++CQBsb2NhbC10YWdVVA0AB6ZdDV6lXQ1epF0NXnByZXNlcnZlZCBwYXlsb2FkUEsBAhQDFAAAAAAAgxgiUHXiZ88RAAAAEQAAAAgAUAANAAAAAAAgAOmBAAAAAGtlZXAudHh0U0QfABQAAAAAAAAlvJbbAQAEgAAAAAAAAAAAAAAAAAAAAAB1eAsAAQToAwAABOkDAADvvgkAY2VudHItdGFnVVQNAAemXQ1epV0NXqRdDV5lbnRyeSBjb21tZW50UEsFBgAAAAABAAEAkwAAAIcAAAAPAGFyY2hpdmUgY29tbWVudA==");
    }
    void zipSecurityAndPosixMetadata() {
        QFETCH(QByteArray, Fixture);
        QTemporaryDir Dir; const auto Target = Dir.filePath(QString("security-") + QTest::currentDataTag() + ".zip"); QVERIFY(Put(Target, Fixture));
        QVERIFY(Put(Dir.filePath("renamed.txt"), "preserved payload")); auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Change{Target.toStdString(), Dir.path().toStdString(), {"renamed.txt"}, {"keep.txt"}}; Change.metadataOrigins_ = {"keep.txt"};
        for (int Step = 0; Step < 2; ++Step) {
            auto Done = Backend->Update(Change, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            const auto Bytes = Read(Target); QCOMPARE(Bytes.count(QByteArray::fromHex("53441f001400000000000025bc96db0100048000000000000000000000000000000000")), 2);
            QCOMPARE(Bytes.count(QByteArray::fromHex("75780b000104e803000004e9030000")), 2);
            QCOMPARE(Bytes.count("local-tag"), 1); QCOMPARE(Bytes.count("centr-tag"), 1);
            const auto Central = Bytes.indexOf(QByteArray::fromHex("504b0102")); QVERIFY(Central >= 0);
            QCOMPARE(quint8(Bytes[Central + 5]), quint8(3)); QCOMPARE(qFromLittleEndian<quint32>(Bytes.constData() + Central + 38), quint32((0100751u << 16) | 0x20));
            auto Listed = Backend->Enumerate(Change.archive_, true, {}); QVERIFY(Listed.HasValue()); auto Page = Listed.Value()->Next(2, {}); QVERIFY(Page.HasValue()); Listed.Value().reset();
            QCOMPARE(Page.Value().entries_.size(), size_t(1)); auto Extracted = Backend->Extract(Change.archive_, Page.Value().entries_[0], Dir.filePath("restored").toStdString(), {}); QVERIFY(Extracted.HasValue());
            QCOMPARE(Read(Dir.filePath("restored")), Step ? QByteArray("replacement payload") : QByteArray("preserved payload"));
            Change.remove_ = {"renamed.txt"}; Change.metadataOrigins_.clear(); QVERIFY(Put(Dir.filePath("renamed.txt"), "replacement payload"));
        }
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS"); if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath(QString("security-") + QTest::currentDataTag() + ".zip"), Read(Target))); }
        Change.remove_ = {"keep.txt"}; Change.metadataOrigins_ = {"keep.txt"};
        // Payload hashes, alignment and malformed extension lengths cannot be
        // carried over as opaque metadata. Failure must leave the input intact.
        for (const auto& Id : {QByteArray::fromHex("464b0900"), QByteArray::fromHex("1ea10900"), QByteArray::fromHex("55580900"), QByteArray::fromHex("efbeffff")}) {
            auto Bad = Fixture; Bad.replace(QByteArray::fromHex("efbe0900"), Id); QVERIFY(Put(Target, Bad));
            auto Failed = Backend->Update(Change, {}); QVERIFY(!Failed.HasValue()); QCOMPARE(Read(Target), Bad);
        }
        auto Special = Fixture; const auto Central = Special.indexOf(QByteArray::fromHex("504b0102")); QVERIFY(Central >= 0);
        qToLittleEndian<quint32>((0010644u << 16) | 0x20, Special.data() + Central + 38); QVERIFY(Put(Target, Special));
        auto Unsupported = Backend->Update(Change, {}); QVERIFY(!Unsupported.HasValue()); QCOMPARE(Unsupported.Failure().category_, ErrorCategory::Unsupported); QCOMPARE(Read(Target), Special);
        QVERIFY(Put(Target, Fixture)); Change.maxOutputBytes_ = 250;
        auto Limited = Backend->Update(Change, {}); QVERIFY(!Limited.HasValue()); QCOMPARE(Limited.Failure().category_, ErrorCategory::BudgetExceeded); QCOMPARE(Read(Target), Fixture);
    }
    void archiveBatchRename_data() {
        QTest::addColumn<QString>("Suffix");
        QTest::newRow("zip") << QString("zip");
        QTest::newRow("7z") << QString("7z");
        QTest::newRow("zipx") << QString("zipx");
    }
    void archiveBatchRename() {
        using namespace hc::operations;
        QFETCH(QString, Suffix);
        QTemporaryDir Directory;
        const auto Target = Directory.filePath("batch." + Suffix);
        QVERIFY(QDir().mkpath(Directory.filePath("사진")));
        QVERIFY(QDir().mkpath(Directory.filePath("empty")));
        QVERIFY(Put(Directory.filePath("a.txt"), "alpha"));
        QVERIFY(Put(Directory.filePath("b.txt"), "bravo"));
        QVERIFY(Put(Directory.filePath("사진/001.jpg"), "picture"));
        const auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Created = Backend->Update({Target.toStdString(), Directory.path().toStdString(),
            {"a.txt", "b.txt", "사진/001.jpg", "empty/"}}, {});
        QVERIFY2(Created.HasValue(), Created.HasValue() ? "" : Created.Failure().code_.c_str());
        const auto Original = Read(Target);
        Locator Root{LocatorKind::Archive, Target.toStdString(), {{"wcx", "/"}}};
        const auto Reader = MakeWcxReadProvider({}, Root, Directory.path().toStdString(), Backend);
        ArchiveOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::Rename; Request.archive_ = Request.destination_ = Root; Request.reader_ = Reader;
        Request.begin_ = [Root, Reader, Backend, Temporary = Directory.path().toStdString()](OperationContext Context) {
            return BeginWcxMutation({}, Root, Reader, Temporary, {}, Context, {}, Backend);
        };
        for (const auto* Name : {"/a.txt", "/b.txt", "/사진", "/empty"}) {
            auto At = Root; At.nesting_.back().entry_ = Name;
            const auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
            Request.sources_.push_back({Entry.Value(), Reader, {}});
        }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Conflict = Request;
        Conflict.sources_.resize(1); Conflict.renameNames_ = {"b.txt"};
        auto Started = SubmitArchiveOperation(Scheduler, std::move(Conflict)); QVERIFY(Started.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Started.Value().completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 30000);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Failed);
        QCOMPARE(Read(Target), Original);

        Request.renameNames_ = {"b.txt", "a.txt", "그림", "EMPTY"};
        Started = SubmitArchiveOperation(Scheduler, std::move(Request)); QVERIFY(Started.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Started.Value().completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 30000);
        const auto Result = Started.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "");
        QCOMPARE(Result.items_.size(), std::size_t(4));
        auto Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue());
        auto Page = Listed.Value()->Next(32, {}); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().end_);
        Listed.Value().reset();
        const std::map<std::string, QByteArray> Expected{{"a.txt", "bravo"}, {"b.txt", "alpha"}, {"그림/001.jpg", "picture"}};
        std::size_t Checked = 0;
        for (const auto& Header : Page.Value().entries_) {
            if (Header.directory_) {
                QVERIFY(Header.name_ == "EMPTY" || Header.name_ == "EMPTY/");
                continue;
            }
            QVERIFY(Expected.contains(Header.name_));
            const auto Output = Directory.filePath("checked-" + QString::number(Checked++));
            QVERIFY(Backend->Extract(Target.toStdString(), Header, Output.toStdString(), {}).HasValue());
            QCOMPARE(Read(Output), Expected.at(Header.name_));
        }
        QCOMPARE(Checked, Expected.size());
    }
    void archiveChangeProgress_data() {
        QTest::addColumn<QString>("Suffix"); QTest::addColumn<bool>("Server"); QTest::addColumn<QString>("Change"); QTest::addColumn<QString>("Control");
        for (const QString Suffix : {"zip", "7z"}) for (const QString Change : {"rename", "delete", "add"})
            QTest::addRow("%s-%s", qPrintable(Suffix), qPrintable(Change)) << Suffix << false << Change << QString();
        QTest::newRow("server-zip-rename") << QString("zip") << true << QString("rename") << QString();
        QTest::newRow("server-zip-add") << QString("zip") << true << QString("add") << QString();
        for (const QString Suffix : {"zip", "7z"}) for (const QString Control : {"pause", "cancel"})
            QTest::addRow("%s-%s", qPrintable(Suffix), qPrintable(Control)) << Suffix << false << QString("rename") << Control;
    }
    void archiveChangeProgress() {
        using namespace hc::operations;
        QFETCH(QString, Suffix); QFETCH(bool, Server); QFETCH(QString, Change); QFETCH(QString, Control);
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Work = Directory.filePath("work"), Store = Directory.filePath("store"); QVERIFY(QDir().mkpath(Work) && QDir().mkpath(Store));
        constexpr int Count = 6, Size = 12 * 1024 * 1024;
        QByteArray Data(Size, Qt::Uninitialized);
        QRandomGenerator Random(7); for (int I = 0; I + 4 <= Size; I += 4) { const auto Value = Random.generate(); std::memcpy(Data.data() + I, &Value, 4); }
        std::vector<std::string> Names;
        for (int I = 0; I < Count; ++I) { Data[0] = char('a' + I); Names.push_back("part-" + std::to_string(I)); QVERIFY(Put(Work + "/" + QString::fromStdString(Names.back()), Data)); }
        const auto Local = Store + "/change." + Suffix;
        auto Options = BuiltinSevenZipOptions();
        // Longer than a pause below: only the pause itself keeps the watchdog away.
        Options.limits_.noProgressMs_ = 1500;
        const auto Backend = MakeApprovedWcxBackend(Options);
        ArchiveUpdate Create{Local.toStdString(), Work.toStdString(), Names}; Create.creation_ = ArchiveCreationOptions{0, false};
        QVERIFY(Backend->Update(std::move(Create), {}).HasValue());
        const auto Original = Read(Local);
        auto Path = QDir::toNativeSeparators(Local);
        if (Server) {
            Path = "\\\\localhost\\" + Path.left(1) + "$" + Path.mid(2);
            if (!QFileInfo::exists(Path)) QSKIP("The administrative share is unavailable");
        }
        Locator Root{LocatorKind::Archive, Path.toStdString(), {{"wcx", "/"}}};
        const auto Reader = MakeWcxReadProvider({}, Root, Work.toStdString(), Backend);
        ArchiveOperationRequest Request; Request.archive_ = Request.destination_ = Root; Request.reader_ = Reader;
        Request.begin_ = [Root, Reader, Backend, Work](OperationContext Context) { return BeginWcxMutation({}, Root, Reader, Work.toStdString(), {}, Context, {}, Backend); };
        if (Change == "add") {
            Request.operation_ = hc::operations::FileOperation::Copy;
            QVERIFY(Put(Directory.filePath("new.bin"), Data));
            const auto Native = MakeNativeReadProvider(LocatorKind::Local);
            const auto Entry = Native->Resolve({LocatorKind::Local, Directory.filePath("new.bin").toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
            Request.sources_.push_back({Entry.Value(), Native, {}});
        }
        else {
            Request.operation_ = Change == "delete" ? hc::operations::FileOperation::Delete : hc::operations::FileOperation::Rename; Request.confirmDelete_ = false;
            for (int I = 0; I < 2; ++I) {
                auto At = Root; At.nesting_.back().entry_ = "/" + Names[I];
                const auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue()); Request.sources_.push_back({Entry.Value(), Reader, {}});
                if (Change == "rename") Request.renameNames_.push_back("renamed-" + std::to_string(I));
            }
        }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        // As the job window submits it: the task runs on its own thread and publishes meanwhile.
        OperationContext Interactive; Interactive.providerInteractions_ = true;
        const auto Started = SubmitArchiveOperation(Scheduler, std::move(Request), Interactive); QVERIFY(Started.HasValue());
        const auto Id = Started.Value().id_; const auto& Completion = Started.Value().completion_;
        const auto Finished = [&] { return Completion.wait_for(std::chrono::milliseconds(1)) == std::future_status::ready; };
        const auto Share = [](const JobProgress& Progress) { return Progress.workTotal_ ? double(Progress.workDone_.value_or(0)) / double(*Progress.workTotal_) : 0; };
        QStringList Trace; std::vector<JobPhase> Phases; double Last = 0, Largest = 0; bool Partial = false, Controlled = false; JobPhase Counted = JobPhase::None; std::uint64_t Bytes = 0;
        QElapsedTimer Clock; Clock.start();
        while (!Finished() && Clock.elapsed() < 90000) {
            const auto Snapshot = Scheduler.Snapshot(Id).Value(); const auto& Progress = Snapshot.progress_;
            if (IsTerminal(Snapshot.state_)) continue;
            if (Phases.empty() || Phases.back() != Progress.phase_) { Phases.push_back(Progress.phase_); Trace.append(QString("%1@%2%").arg(int(Progress.phase_)).arg(int(100 * Share(Progress)))); }
            QVERIFY2(Share(Progress) >= Last, qPrintable(QString("%1 after %2").arg(Share(Progress)).arg(Last)));
            QVERIFY2(Share(Progress) < 0.9901, qPrintable(QString::number(Share(Progress))));
            Last = Share(Progress); Largest = std::max(Largest, Last);
            if (Progress.bytesTotal_) {
                QVERIFY2(Progress.bytesDone_ <= *Progress.bytesTotal_, qPrintable(QString("%1 of %2 in %3").arg(Progress.bytesDone_).arg(*Progress.bytesTotal_).arg(int(Progress.phase_))));
                // New members are checked by the writer and then with the whole archive.
                if (Counted == Progress.phase_ && Counted != JobPhase::Verifying) QVERIFY(Progress.bytesDone_ >= Bytes);
                Counted = Progress.phase_; Bytes = Progress.bytesDone_;
                Partial |= Progress.bytesDone_ > 0 && Progress.bytesDone_ < *Progress.bytesTotal_;
            }
            // The copy of the original is always seen; the stages after it can be shorter than a report.
            const auto Stage = Progress.phase_;
            if (!Control.isEmpty() && !Controlled && (Stage == JobPhase::ReadingArchive || Stage == JobPhase::RewritingArchive)) {
                Controlled = true;
                if (Control == "cancel") { QVERIFY(Scheduler.Cancel(Id).HasValue()); continue; }
                QVERIFY(Scheduler.Pause(Id, true).HasValue());
                QTest::qWait(700); const auto Before = Scheduler.Snapshot(Id).Value().progress_;
                QTest::qWait(2500); const auto After = Scheduler.Snapshot(Id).Value().progress_;
                QVERIFY(!Finished());
                QCOMPARE(After.phase_, Stage); QCOMPARE(After.bytesDone_, Before.bytesDone_); QCOMPARE(After.workDone_, Before.workDone_);
                QVERIFY(Scheduler.Pause(Id, false).HasValue());
            }
        }
        QVERIFY(Finished()); const auto Result = Completion.get(); qInfo().noquote() << Trace.join(' ') << "largest" << Largest;
        QCOMPARE(Controlled, !Control.isEmpty());
        QCOMPARE(QDir(Store).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{QFileInfo(Local).fileName()});
        if (Control == "cancel") { QCOMPARE(Result.snapshot_.state_, JobState::Cancelled); QVERIFY(Read(Local) == Original); return; }
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "");
        QVERIFY(Partial); QVERIFY2(Largest > 0.98, qPrintable(QString::number(Largest)));
        // Every stage appears once, in the order of the work.
        const std::vector<JobPhase> Order{JobPhase::None, JobPhase::Preparing, JobPhase::PreparingArchiveInputs, JobPhase::ReadingArchive,
            JobPhase::RewritingArchive, JobPhase::Verifying, JobPhase::SavingOutput, JobPhase::Committing};
        auto At = Order.begin();
        for (const auto Phase : Phases) {
            const auto Found = std::find(At, Order.end(), Phase);
            QVERIFY2(Found != Order.end(), qPrintable(QString("phase %1").arg(int(Phase)))); At = Found;
        }
        QVERIFY(Read(Local) != Original);
    }
    void metadataRenameAndReplacement() {
        // Independently generated ZIP: file/archive comments and three NTFS times.
        const auto Fixture = QByteArray::fromBase64("UEsDBBQAAAAAAIMYIlB14mfPEQAAABEAAAAIACQAa2VlcC50eHQKACAAAAAAAAEAGAAAAAVpNsDVAYBpbGg2wNUBANPTZzbA1QFwcmVzZXJ2ZWQgcGF5bG9hZFBLAQIUABQAAAAAAIMYIlB14mfPEQAAABEAAAAIACQADQAAAAAAIAAAAAAAAABrZWVwLnR4dAoAIAAAAAAAAQAYAAAABWk2wNUBgGlsaDbA1QEA09NnNsDVAWVudHJ5IGNvbW1lbnRQSwUGAAAAAAEAAQBnAAAAWwAAAA8AYXJjaGl2ZSBjb21tZW50");
        QTemporaryDir Dir; const auto Target = Dir.filePath("metadata.zip"); QVERIFY(Put(Target, Fixture)); QVERIFY(Put(Dir.filePath("renamed.txt"), "preserved payload"));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        ArchiveUpdate Rename{Target.toStdString(), Dir.path().toStdString(), {"renamed.txt"}, {"keep.txt"}}; Rename.metadataOrigins_ = {"keep.txt"};
        auto Wire = EncodeArchiveUpdate(Rename); auto Decoded = DecodeArchiveUpdate(Wire); QVERIFY(Decoded.HasValue()); QCOMPARE(Decoded.Value().metadataOrigins_, Rename.metadataOrigins_);
        Wire["metadataOrigins"] = QJsonArray{}; QVERIFY(!DecodeArchiveUpdate(Wire).HasValue());
        auto Invalid = Rename; Invalid.metadataOrigins_ = {"missing"}; QVERIFY(!Backend->Update(Invalid, {}).HasValue()); QCOMPARE(Read(Target), Fixture);
        auto Unknown = Fixture; Unknown.replace(QByteArray::fromHex("0a0020000000000001001800"), QByteArray::fromHex("0a0020000000000002001800"));
        const auto UnknownTarget = Dir.filePath("unknown-ntfs.zip"); QVERIFY(Put(UnknownTarget, Unknown));
        auto Preserve = Rename; Preserve.archive_ = UnknownTarget.toStdString(); auto Preserved = Backend->Update(Preserve, {});
        QVERIFY2(Preserved.HasValue(), Preserved.HasValue() ? "" : Preserved.Failure().code_.c_str());
        QCOMPARE(Read(UnknownTarget).count(QByteArray::fromHex("020018000000056936c0d50180696c6836c0d50100d3d36736c0d501")), 2);
        auto Done = Backend->Update(Rename, {}); QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QVERIFY(Read(Target).contains("entry comment")); QVERIFY(Read(Target).endsWith("archive comment"));
        QVERIFY(Put(Dir.filePath("renamed.txt"), "replacement payload"));
        Done = Backend->Update({Target.toStdString(), Dir.path().toStdString(), {"renamed.txt"}, {"renamed.txt"}}, {});
        QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QVERIFY(Read(Target).contains("entry comment")); QVERIFY(Read(Target).endsWith("archive comment"));
        // Exercise provenance through the common mutation coordinator and host.
        const auto Common = Dir.filePath("common.zip"); QVERIFY(Put(Common, Fixture)); Locator Root{LocatorKind::Archive, Common.toStdString(), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, Dir.path().toStdString(), Backend); auto At = Root; At.nesting_.back().entry_ = "/keep.txt";
        auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        auto Batch = BeginWcxMutation({}, Root, Reader, Dir.path().toStdString(), {}, {}, {}, Backend); QVERIFY(Batch.HasValue());
        auto Prepared = Batch.Value()->Prepare({{ArchiveChangeKind::Rename, "/keep.txt", "/common-name.txt", {}, Entry.Value().id_}}, {});
        QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str()); QCOMPARE(Read(Common), Fixture); QVERIFY(Batch.Value()->Commit({}).HasValue());
        QVERIFY(Read(Common).contains("entry comment")); QVERIFY(Read(Common).endsWith("archive comment"));
        const auto Artifacts = qEnvironmentVariable("HC_SEVENZIP_WRITE_ARTIFACTS");
        if (!Artifacts.isEmpty()) { QVERIFY(QDir().mkpath(Artifacts)); QVERIFY(Put(QDir(Artifacts).filePath("metadata.zip"), Read(Target))); QVERIFY(Put(QDir(Artifacts).filePath("metadata-common.zip"), Read(Common))); }
    }
    void schedulerPublication() {
        using namespace hc::operations;
        QTemporaryDir Dir; const auto Source = Dir.filePath("source"), Target = Dir.filePath("result.zip"); QVERIFY(Put(Source, QByteArray(1024, 'a')));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Entry = Reader->Resolve({LocatorKind::Local, Source.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        hc::sevenzip::CreateRequest Request; Request.sources_.push_back({Entry.Value(), Reader, {}}); Request.destination_ = {LocatorKind::Local, Target.toStdString()}; Request.format_ = "zip";
        const auto Folder = Dir.filePath("folder"); QVERIFY(QDir().mkdir(Folder)); QVERIFY(Put(Folder + "/child", "child"));
        const auto Handle = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(Folder).utf16()), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr); QVERIFY(Handle != INVALID_HANDLE_VALUE);
        const auto Ticks = (uint64_t(1577934246000LL) + 11644473600000ULL) * 10000; FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)};
        const bool Saved = SetFileTime(Handle, nullptr, nullptr, &Time); CloseHandle(Handle); QVERIFY(Saved);
        auto FolderEntry = Reader->Resolve({LocatorKind::Local, Folder.toStdString()}, {}).get(); QVERIFY(FolderEntry.HasValue()); Request.sources_.push_back({FolderEntry.Value(), Reader, {}});
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Prepared = hc::sevenzip::PrepareCreate(Request); QVERIFY(Prepared.HasValue());
        auto Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Job.Value().completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 30000);
        auto Result = Job.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "job state"); QVERIFY(Result.cleanupErrors_.empty());
        const auto Before = Read(Target); QVERIFY(!Before.isEmpty());
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); auto Listed = Backend->Enumerate(Target.toStdString(), true, {}); QVERIFY(Listed.HasValue());
        auto Page = Listed.Value()->Next(16, {}); QVERIFY(Page.HasValue()); bool DirectorySeen = false;
        for (const auto& Header : Page.Value().entries_) if (Header.directory_) { QCOMPARE(Header.modifiedUtcMs_, FolderEntry.Value().modifiedUtcMs_); DirectorySeen = true; }
        QVERIFY(DirectorySeen); Listed.Value().reset();
        Prepared = hc::sevenzip::PrepareCreate(Request); QVERIFY(Prepared.HasValue()); Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Scheduler.Snapshot(Job.Value().id_).Value().state_ == JobState::WaitingForUser, 5000);
        QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Job.Value().completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 5000); QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Cancelled); QCOMPARE(Read(Target), Before);
        Prepared = hc::sevenzip::PrepareCreate(Request); QVERIFY(Prepared.HasValue()); Job = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Job.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Scheduler.Snapshot(Job.Value().id_).Value().state_ == JobState::WaitingForUser, 5000);
        const auto Waiting = Scheduler.Snapshot(Job.Value().id_).Value(); QVERIFY(Put(Target, "external change"));
        QVERIFY(Scheduler.Reply(Job.Value().id_, {Waiting.interaction_->id_, InteractionChoice::Replace, {}}).HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Job.Value().completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 30000);
        Result = Job.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Read(Target), QByteArray("external change"));
    }
    void initTestCase() {
        const auto Path = qEnvironmentVariable("HC_SEVENZIP_CORPUS");
        QVERIFY2(QFileInfo::exists(Path), "Build hc_sevenzip_corpus or set HC_SEVENZIP_CORPUS to the generated corpus.json");
        cases_ = QJsonDocument::fromJson(Read(Path))["cases"].toArray(); QVERIFY(cases_.size() >= 17); root_ = QFileInfo(Path).absolutePath();
    }
    void corpus_data() {
        QTest::addColumn<int>("Row"); QTest::addColumn<bool>("Server");
        for (int Index = 0; Index < cases_.size(); ++Index) {
            const auto Name = QFileInfo(cases_[Index].toObject()["archive"].toString()).fileName();
            QTest::newRow(Name.toUtf8()) << Index << false; QTest::newRow(("server-" + Name).toUtf8()) << Index << true;
        }
    }
    void corpus() {
        QFETCH(int, Row); QFETCH(bool, Server); const auto Case = cases_[Row].toObject(); auto Path = Case["archive"].toString();
        QTemporaryDir Output, Cache; auto Options = BuiltinSevenZipOptions();
        if (Server) {
            // Volumes, solid blocks and passwords give the same files through the local copy.
            Path = "//localhost/" + Path.left(1) + "$" + QDir::fromNativeSeparators(Path.mid(2)); Options.contentCache_ = CachePolicy(Cache);
            if (!QFileInfo::exists(Path)) QSKIP("The administrative share of this computer is not available.");
        }
        auto Context = PasswordContext(Case["password"].toString());
        auto Backend = MakeApprovedWcxBackend(Options); const auto Close = qScopeGuard([&] { CloseApprovedWcxBackend(Backend); });
        auto Listed = Backend->Enumerate(Path.toStdString(), false, Context);
        QVERIFY2(Listed.HasValue(), Listed.HasValue() ? "" : Listed.Failure().code_.c_str());
        std::vector<ArchiveHeader> Headers;
        for (;;) { auto Page = Listed.Value()->Next(2, Context); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            for (const auto& Header : Page.Value().entries_) Headers.push_back(Header); if (Page.Value().end_) break; }
        Listed.Value().reset(); QVERIFY(!Headers.empty());
        size_t Files = 0;
        for (const auto& Header : Headers) {
            if (Header.directory_) continue;
            const auto PathTo = Output.filePath("selected.bin"); auto Done = Backend->Extract(Path.toStdString(), Header, PathTo.toStdString(), Context);
            if (Header.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) { QVERIFY(!Done.HasValue()); QCOMPARE(Done.Failure().category_, ErrorCategory::Unsupported); continue; }
            QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str());
            const auto Expected = QDir(Case["expected"].toString()).filePath(QString::fromStdString(Header.name_));
            QVERIFY2(QFileInfo::exists(Expected), qPrintable(Expected)); QCOMPARE(Read(PathTo), Read(Expected)); ++Files;
        }
        QVERIFY(Files > 0);
        auto Tested = Backend->Enumerate(Path.toStdString(), true, Context); QVERIFY(Tested.HasValue());
        for (;;) { auto Page = Tested.Value()->Next(64, Context); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str()); if (Page.Value().end_) break; }
        QVERIFY(!Backend->Update({Path.toStdString(), Output.path().toStdString()}, Context).HasValue());
        QVERIFY(!GetModuleHandleW(L"7z.dll")); // The application never loads archive engine code.
    }
    void errorsCancellationAndPolicy() {
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        const auto Plain = QDir(root_).filePath("plain.7z").toStdString(); const auto Encrypted = QDir(root_).filePath("encrypted.7z").toStdString();
        auto Required = Backend->Enumerate(Encrypted, false, {}); QVERIFY(!Required.HasValue()); QCOMPARE(Required.Failure().category_, ErrorCategory::AccessDenied);
        auto Wrong = Backend->Enumerate(Encrypted, false, PasswordContext("wrong")); QVERIFY(!Wrong.HasValue());
        auto Declined = PasswordContext(""); Declined.passwordPrompt_ = [](const std::string&, unsigned, const OperationContext&) -> Result<hc::storage::Password> { return Error{ErrorCategory::Cancelled, "test-cancel-password"}; };
        auto Cancelled = Backend->Enumerate(Encrypted, false, Declined); QVERIFY(!Cancelled.HasValue()); QCOMPARE(Cancelled.Failure().category_, ErrorCategory::Cancelled);
        auto Correct = Backend->Enumerate(Encrypted, false, PasswordContext("secret")); QVERIFY(Correct.HasValue()); Correct.Value().reset();
        std::stop_source Stop; Stop.request_stop(); OperationContext Stopped; Stopped.stopToken_ = Stop.get_token();
        auto Early = Backend->Enumerate(Plain, false, Stopped); QVERIFY(!Early.HasValue()); QCOMPARE(Early.Failure().category_, ErrorCategory::Cancelled);
        OperationContext Limited; Limited.maxEnumerationEntries_ = 1; QVERIFY(!Backend->Enumerate(Plain, false, Limited).HasValue());
        QTemporaryDir Directory; const auto Broken = Directory.filePath("broken.7z"); QVERIFY(Put(Broken, Read(QString::fromStdString(Plain)).left(48)));
        auto Bad = Backend->Enumerate(Broken.toStdString(), true, {});
        if (Bad.HasValue()) QVERIFY(!Bad.Value()->Next(256, {}).HasValue());
        auto Listed = Backend->Enumerate(Plain, false, {}); QVERIFY(Listed.HasValue()); std::optional<ArchiveHeader> Chosen;
        for (;;) { auto Page = Listed.Value()->Next(128, {}); QVERIFY(Page.HasValue()); for (const auto& Item : Page.Value().entries_) if (Item.name_ == "sub/zeros.bin") Chosen = Item; if (Page.Value().end_) break; }
        QVERIFY(Chosen.has_value()); Listed.Value().reset();
        OperationContext Automatic; Automatic.workload_.intent_ = WorkloadIntent::Automatic; Automatic.workload_.automaticFileBytes_ = 1024;
        auto Blocked = Backend->Extract(Plain, *Chosen, Directory.filePath("auto").toStdString(), Automatic); QVERIFY(!Blocked.HasValue()); QCOMPARE(Blocked.Failure().category_, ErrorCategory::BudgetExceeded);
        std::stop_source During; OperationContext Active; Active.stopToken_ = During.get_token(); Active.progress_ = [&](uint64_t Done) { if (Done > 1024 * 1024) During.request_stop(); };
        // Drive the native callback synchronously: the 8 MiB fixture can finish
        // before the host's 50 ms progress notification interval on fast disks.
        const auto Module = LoadLibraryExW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(BuiltinSevenZipOptions().binaryPath_).utf16()), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        QVERIFY(Module); auto Unload = qScopeGuard([&] { FreeLibrary(Module); }); auto Native = MakeSevenZipBackend(Module);
        auto Interrupted = Native->Extract(Plain, *Chosen, Directory.filePath("cancelled").toStdString(), Active); QVERIFY(!Interrupted.HasValue());
        QCOMPARE(Interrupted.Failure().category_, ErrorCategory::Cancelled);
        QVERIFY(!QFileInfo::exists(Directory.filePath("cancelled")));
    }
    void redirectedZipOutputFailureCleanup() {
        const auto Root = qEnvironmentVariable("HC_TEST_REDIRECTED_OUTPUT");
        const auto Reference = qEnvironmentVariable("HC_TEST_SINGLE_ZIP");
        if (Root.isEmpty() || Reference.isEmpty()) QSKIP("Set a redirected output folder and a single-entry ZIP fixture");
        native::TemporaryDirectory Output(Root, "hc-zip-cleanup-");
        QVERIFY(Output.IsValid());
        QTemporaryDir Scratch;
        QVERIFY(Scratch.isValid());
        const auto Module = LoadLibraryExW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(BuiltinSevenZipOptions().binaryPath_).utf16()),
                                           nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        QVERIFY(Module);
        auto Unload = qScopeGuard([&] { FreeLibrary(Module); });
        auto Native = MakeSevenZipBackend(Module);
        auto Bytes = Read(Reference);
        const auto Central = Bytes.lastIndexOf(QByteArrayLiteral("PK\x01\x02"));
        QVERIFY(Bytes.startsWith(QByteArrayLiteral("PK\x03\x04")) && Central >= 30 && Central + 46 <= Bytes.size());
        for (bool Corrupt : {false, true}) {
            if (Corrupt) {
                Bytes[14] ^= 1;
                Bytes[Central + 16] ^= 1;
            }
            const auto Input = Scratch.filePath(Corrupt ? "corrupt.zip" : "valid.zip");
            QVERIFY(Put(Input, Bytes));
            auto Listing = Native->Enumerate(Input.toStdString(), false, {});
            QVERIFY(Listing.HasValue());
            auto Page = Listing.Value()->Next(2, {});
            QVERIFY(Page.HasValue());
            QCOMPARE(Page.Value().entries_.size(), size_t(1));
            const auto Header = Page.Value().entries_.front();
            QVERIFY(Header.size_ > 2 * 1024 * 1024);
            Listing.Value().reset();
            std::stop_source Stop;
            OperationContext Context;
            Context.stopToken_ = Stop.get_token();
            if (!Corrupt) Context.progress_ = [&](uint64_t Done) { if (Done > 1024 * 1024) Stop.request_stop(); };
            const auto Target = Output.FilePath("result.bin");
            const auto Result = Native->Extract(Input.toStdString(), Header, Target.toStdString(), Context);
            QVERIFY(!Result.HasValue());
            if (!Corrupt) QCOMPARE(Result.Failure().category_, ErrorCategory::Cancelled);
            else QVERIFY(Result.Failure().code_.starts_with("7zip-extract-result:"));
            QVERIFY(!QFileInfo::exists(Target));
        }
    }
    void corruptedPayload() {
        QTemporaryDir Directory; auto Bytes = Read(QDir(root_).filePath("plain.7z")); QVERIFY(Bytes.size() > 128);
        // Damage the packed payload while preserving the start and next headers.
        Bytes[64] = char(static_cast<unsigned char>(Bytes[64]) ^ 0x80);
        const auto Path = Directory.filePath("corrupt.7z"); QVERIFY(Put(Path, Bytes));
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
        auto Listed = Backend->Enumerate(Path.toStdString(), false, {}); QVERIFY(Listed.HasValue());
        std::vector<ArchiveHeader> Headers;
        for (;;) { auto Page = Listed.Value()->Next(128, {}); QVERIFY(Page.HasValue());
            for (const auto& Header : Page.Value().entries_) if (!Header.directory_) Headers.push_back(Header);
            if (Page.Value().end_) break; }
        Listed.Value().reset(); bool Failed = false;
        for (const auto& Header : Headers) {
            const auto Output = Directory.filePath("output.bin");
            auto Done = Backend->Extract(Path.toStdString(), Header, Output.toStdString(), {});
            if (!Done.HasValue()) { Failed = true; QVERIFY(!QFileInfo::exists(Output)); }
        }
        QVERIFY(Failed);
        auto Tested = Backend->Enumerate(Path.toStdString(), true, {}); QVERIFY(Tested.HasValue());
        QVERIFY(!Tested.Value()->Next(128, {}).HasValue());
    }
    void commonProviderAndSplitMissing() {
        auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions()); QTemporaryDir Cache;
        const auto Path = QDir(root_).filePath("solid.7z"); Locator Root{LocatorKind::Archive, Path.toStdString(), {{"wcx", "/"}}};
        auto Provider = MakeWcxReadProvider({}, Root, Cache.path().toStdString(), Backend);
        auto At = Root; At.nesting_.back().entry_ = "/payload.bin"; auto Entry = Provider->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        auto Stream = Provider->OpenRead(Entry.Value().id_, {}).get(); QVERIFY2(Stream.HasValue(), Stream.HasValue() ? "" : Stream.Failure().code_.c_str());
        QVERIFY(Stream.Value()->CanSeek()); QVERIFY(Stream.Value()->Seek(100, {}).get().HasValue()); auto Chunk = Stream.Value()->Read(100, {}).get(); QVERIFY(Chunk.HasValue());
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), Chunk.Value().bytes_.size()), Read(QDir(root_).filePath("input/payload.bin")).mid(100, 100));
        QTemporaryDir Missing;
        for (const auto* Name : {"split.7z.001", "test_read_format_rar5_multiarchive.part01.rar"}) {
            QVERIFY(QFile::copy(QDir(root_).filePath(Name), Missing.filePath(Name)));
            auto Bad = Backend->Enumerate(Missing.filePath(Name).toStdString(), true, {});
            if (Bad.HasValue()) { bool Failed = false; for (;;) { auto Page = Bad.Value()->Next(128, {}); if (!Page.HasValue()) { Failed = true; break; } if (Page.Value().end_) break; } QVERIFY(Failed); }
        }
    }
};
QTEST_GUILESS_MAIN(SevenZipTests)
#include "tstSevenZip.moc"
