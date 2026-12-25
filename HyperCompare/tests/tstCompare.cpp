#include "stdafx.h"
#include "core/compare.hpp"
#include "core/linearDiff.hpp"
#include "core/overviewMap.hpp"
#include "runtime/session.hpp"
#include "runtime/largeText.hpp"
#include "runtime/nativeArchive.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "runtime/inputEditing.hpp"
#include "runtime/saveRecovery.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include <QStandardPaths>
#include <QScopeGuard>
#include <QProcessEnvironment>
#include "runtime/directoryPlan.hpp"
#include "runtime/directoryApply.hpp"
#include "runtime/decisionPlan.hpp"
#include "runtime/mergeWork.hpp"
#include "runtime/semantic.hpp"
#include "runtime/compareLanguage.hpp"
#include "runtime/sourceTree.hpp"
#include "runtime/sourceWorkerHost.hpp"
#include "runtime/workerFrames.hpp"
#include "runtime/engineRegistry.hpp"
#include "runtime/workerHost.hpp"
#include "runtime/controllerMemory.hpp"
#include "runtime/requestFile.hpp"
#include "runtime/batch.hpp"
#include "runtime/gitTool.hpp"
#include "zipFixture.hpp"
#include "docxFixture.hpp"
#include <QCryptographicHash>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QtEndian>
#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QProcess>
#include <random>
#include <numeric>
#include <future>
#include <thread>
#include <latch>
#include <QElapsedTimer>
#include <QUuid>
#include <Windows.h>
#include <psapi.h>
#include <sddl.h>
#include <winioctl.h>

using namespace hc::compare;
class CompareTests final : public QObject
{
    Q_OBJECT
private:
    static void junction(const QString& Path, const QString& Target)
    {
        const auto native = QDir::toNativeSeparators(Path); if (!CreateDirectoryW(reinterpret_cast<const wchar_t*>(native.utf16()), nullptr)) qFatal("Junction directory failed: %lu", GetLastError());
        const auto handle = CreateFileW(reinterpret_cast<const wchar_t*>(native.utf16()), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (handle == INVALID_HANDLE_VALUE) qFatal("Junction handle failed: %lu", GetLastError());
        const auto close = qScopeGuard([&] { CloseHandle(handle); }); const auto target = QString("\\??\\") + QDir::toNativeSeparators(QFileInfo(Target).absoluteFilePath());
        const auto print = QDir::toNativeSeparators(Target); QByteArray bytes(16 + (target.size() + print.size() + 2) * 2, '\0');
        qToLittleEndian<quint32>(IO_REPARSE_TAG_MOUNT_POINT, bytes.data()); qToLittleEndian<quint16>(quint16(bytes.size() - 8), bytes.data() + 4); qToLittleEndian<quint16>(quint16(target.size() * 2), bytes.data() + 10); qToLittleEndian<quint16>(quint16((target.size() + 1) * 2), bytes.data() + 12); qToLittleEndian<quint16>(quint16(print.size() * 2), bytes.data() + 14);
        std::memcpy(bytes.data() + 16, target.utf16(), target.size() * 2); std::memcpy(bytes.data() + 16 + (target.size() + 1) * 2, print.utf16(), print.size() * 2); DWORD count = 0;
        if (!DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, bytes.data(), DWORD(bytes.size()), nullptr, 0, &count, nullptr)) qFatal("Junction create failed: %lu", GetLastError());
    }
    static QByteArray png(const QImage& Image)
    { QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly); if (!Image.save(&buffer, "PNG")) qFatal("PNG fixture failed"); return bytes; }
    static void write(const QString& Path, const QByteArray& Data)
    { QFile file(Path); if (!file.open(QIODevice::WriteOnly) || file.write(Data) != Data.size()) qFatal("Fixture write failed"); }
    static QByteArray read(const QString& Path)
    { QFile file(Path); if (!file.open(QIODevice::ReadOnly)) return {}; return file.readAll(); }
    static void requestFile(const QString& Path, const QString& Left, const QString& Right, const QString& Output = {})
    {
        QJsonObject json{{"schemaVersion", 1}, {"mode", Output.isEmpty() ? "compare" : "merge"},
            {"inputs", QJsonObject{{"left", QJsonObject{{"path", Left}}}, {"right", QJsonObject{{"path", Right}}}}}};
        if (!Output.isEmpty()) { json["output"] = QJsonObject{{"path", Output}}; json["options"] = QJsonObject{{"takeall", "left"}}; }
        write(Path, QJsonDocument(json).toJson());
    }
    static void manifest(const QString& Path, const QStringList& Requests)
    { QJsonArray jobs; for (int i = 0; i < Requests.size(); ++i) jobs.append(QJsonObject{{"jobId", "job" + QString::number(i)}, {"request", Requests[i]}}); write(Path, QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"jobs", jobs}}).toJson()); }
    static std::size_t lcs(const Lines& A, const Lines& B)
    {
        std::vector<std::size_t> row(B.size() + 1);
        for (const auto line : A)
        {
            auto previous = row;
            for (std::size_t j = 1; j <= B.size(); ++j) row[j] = line == B[j - 1] ? previous[j - 1] + 1 : std::max(row[j - 1], previous[j]);
        }
        return row.back();
    }
private slots:
    void remoteRequestLocations()
    {
        const QString Server = "sftp://12345678-1234-4567-89ab-123456789abc/srv/a%20b.zip!/Makefile";
        const QString Pc = "hc://12345678-1234-4567-89ab-123456789abc/D:/file";
        const auto Three = Parse({"HyperCompare", "-file1", Server, "-file2", Pc, "-file3", "local"}, false);
        QVERIFY2(Three.error_.isEmpty(), qPrintable(Three.error_));
        QCOMPARE(Three.request_.file1_, Server);
        QCOMPARE(Three.request_.file2_, Pc);
        QCOMPARE(Three.request_.file3_, QFileInfo("local").absoluteFilePath());
        QTemporaryDir Dir;
        const auto File = Dir.filePath("compare.json");
        requestFile(File, Server, "local");
        const auto Two = ParseRequestFile(File, {}, false, {});
        QVERIFY2(Two.error_.isEmpty(), qPrintable(Two.error_));
        QCOMPARE(Two.request_.file1_, Server);
        QCOMPARE(Two.request_.file2_, Dir.filePath("local"));
        const auto Bad = Parse({"HyperCompare", "-file1", "sftp://secret@bad/name", "-file2", Pc}, false);
        QVERIFY(!Bad.error_.isEmpty());
        QVERIFY(!Bad.error_.contains("secret"));
        QVERIFY(!DirectoryPathsOverlap(Server, Pc));
        QVERIFY(!DirectoryPathsOverlap(Server, Server.toLower()));
        QVERIFY(DirectoryPathsOverlap(Pc, Pc + "/child"));
    }
    void gitToolConfigurationAndShellQuoting()
    {
        QTemporaryDir dir; const auto script = dir.filePath(QString::fromUtf8("도구 ' $ & [x].sh"));
        write(script, "#!/bin/sh\nprintf '%s\\0' \"$@\"\nexit 3\n");
        const auto config = dir.filePath("gitconfig"); write(config, GitToolConfig(script).toUtf8());
        const auto git = QStandardPaths::findExecutable("git"); QVERIFY(!git.isEmpty());
        QProcess process; process.start(git, {"config", "--file", config, "--get", "difftool.hypercompare.cmd"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        const auto command = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        const auto shell = QDir(QFileInfo(git).absolutePath()).absoluteFilePath("../bin/sh.exe"); QVERIFY(QFileInfo::exists(shell));
        auto env = QProcessEnvironment::systemEnvironment(); const auto local = QString::fromUtf8("공백 ' $() & [a].txt");
        env.insert("LOCAL", local); env.insert("REMOTE", "remote `literal`.txt"); process.setProcessEnvironment(env);
        process.start(shell, {"-c", command}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 3);
        const auto fields = process.readAllStandardOutput().split('\0'); QCOMPARE(fields.size(), 7);
        QCOMPARE(fields[0], QByteArray("-git-tool")); QCOMPARE(fields[1], QByteArray("diff")); QCOMPARE(fields[3], local.toUtf8()); QCOMPARE(fields[5], QByteArray("remote `literal`.txt"));
        QVERIFY_EXCEPTION_THROWN(GitToolConfig("bad\npath"), Failure);
        process.setProcessEnvironment(QProcessEnvironment::systemEnvironment()); process.setWorkingDirectory(dir.path());
        process.start(git, {"init", "-q"}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        const auto fileName = QString::fromUtf8("추가 ' $ [a].txt"); write(dir.filePath(fileName), "new\n");
        process.start(git, {"add", "--", fileName}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        process.start(git, {"-c", "include.path=" + config, "difftool", "--no-prompt", "--trust-exit-code", "--tool=hypercompare", "--cached", "--", fileName});
        QVERIFY(process.waitForFinished(10000)); QVERIFY(process.exitCode() != 0); // Git for Windows may wrap the tool code as 128.
        const auto gitArgs = process.readAllStandardOutput().split('\0'); QCOMPARE(gitArgs.size(), 7);
        QCOMPARE(gitArgs[1], QByteArray("diff")); QCOMPARE(gitArgs[3], QByteArray("/dev/null")); QVERIFY(gitArgs[5].endsWith(fileName.toUtf8()));
        process.start(git, {"hash-object", "-w", "--", fileName}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        const auto hash = process.readAllStandardOutput().trimmed(); QByteArray index = "0 " + QByteArray(40, '0') + '\t' + fileName.toUtf8() + '\0';
        for (int stage : {1, 2, 3}) index += "100644 " + hash + ' ' + QByteArray::number(stage) + '\t' + fileName.toUtf8() + '\0';
        process.start(git, {"update-index", "-z", "--index-info"}); QVERIFY(process.waitForStarted()); process.write(index); process.closeWriteChannel();
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        process.start(git, {"ls-files", "-u", "-z"}); QVERIFY(process.waitForFinished(10000)); const auto before = process.readAllStandardOutput(); QVERIFY(!before.isEmpty());
        process.start(git, {"-c", "include.path=" + config, "mergetool", "--no-prompt", "--tool=hypercompare", "--", fileName});
        QVERIFY(process.waitForFinished(10000)); QVERIFY(process.exitCode() != 0);
        QVERIFY(process.readAllStandardOutput().contains(QByteArray("-git-tool\0merge\0", 16)));
        process.start(git, {"ls-files", "-u", "-z"}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.readAllStandardOutput(), before);
        process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
        process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-git-tool", "config"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0); QVERIFY(process.readAllStandardOutput().contains("hideResolved = false"));
        process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-git-tool", "merge", "-takeall", "left"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 2);
    }
    void gitToolRolesStatesAndExitCodes()
    {
        QTemporaryDir dir; const auto git = QStandardPaths::findExecutable("git"); QVERIFY(!git.isEmpty());
        const auto invoke = [&](const QStringList& Args, const QByteArray& Input = QByteArray{}) {
            QProcess process; process.setWorkingDirectory(dir.path()); process.start(git, Args);
            if (!process.waitForStarted(5000)) return QPair<int, QByteArray>{-1, {}};
            process.write(Input); process.closeWriteChannel();
            if (!process.waitForFinished(10000)) return QPair<int, QByteArray>{-1, {}};
            return QPair<int, QByteArray>{process.exitCode(), process.readAllStandardOutput()};
        };
        QCOMPARE(invoke({"init", "-q"}).first, 0);
        const auto targetName = QString::fromUtf8("충돌 ' $ [1].txt"), target = dir.filePath(targetName);
        const auto left = dir.filePath("local"), right = dir.filePath("remote"), base = dir.filePath("base");
        write(left, "left\n"); write(right, "right\n"); write(base, "base\n"); write(target, "unresolved\n");
        const auto blob = invoke({"hash-object", "-w", "--stdin"}, "base\n"); QCOMPARE(blob.first, 0); const auto hash = blob.second.trimmed();
        const auto setStages = [&](const QList<int>& Stages, const QByteArray& Mode = QByteArray("100644")) {
            QByteArray data = "0 " + QByteArray(40, '0') + '\t' + targetName.toUtf8() + '\0';
            for (int stage : Stages) data += Mode + ' ' + hash + ' ' + QByteArray::number(stage) + '\t' + targetName.toUtf8() + '\0';
            return invoke({"update-index", "-z", "--index-info"}, data).first;
        };
        const auto cancel = std::make_shared<std::atomic_bool>(false); QByteArray output; QString error; Request captured; QStringList received; int calls = 0, status = 0;
        const GitGuiSubmit submit = [&](const QStringList& Args, const Request& Input, const auto&, QString&) { received = Args; captured = Input; ++calls; return status; };
        const QStringList args{"app", "-git-tool", "merge", "-file1", left, "-file2", right, "-base", base, "-output", target};
        QCOMPARE(setStages({1, 2, 3}), 0);
        const auto originalIndex = read(dir.filePath(".git/index"));
        for (int code : {0, 1, 2, 3})
        {
            status = code; QCOMPARE(RunGitTool(args, cancel, output, error, submit), code); QVERIFY2(error.isEmpty(), qPrintable(error));
            QVERIFY(captured.gui_); QVERIFY(captured.wait_); QVERIFY(captured.overwrite_); QCOMPARE(captured.mode_, QString("merge"));
            QCOMPARE(captured.base_, base); QCOMPARE(read(target), QByteArray("unresolved\n"));
        }
        QCOMPARE(read(dir.filePath(".git/index")), originalIndex); QCOMPARE(calls, 4);
        QCOMPARE(setStages({2, 3}), 0); status = 0;
        QCOMPARE(RunGitTool(args, cancel, output, error, submit), 2); QCOMPARE(error, QString("InvalidGitEmptyBase"));
        write(base, {}); QCOMPARE(RunGitTool(args, cancel, output, error, submit), 0); QCOMPARE(calls, 5);
        for (const auto& stages : {QList<int>{1, 2}, QList<int>{1, 3}, QList<int>{2}, QList<int>{1}, QList<int>{}})
        { QCOMPARE(setStages(stages), 0); QCOMPARE(RunGitTool(args, cancel, output, error, submit), 2); QCOMPARE(error, QString("UnsupportedVcsState")); }
        QCOMPARE(setStages({1, 2, 3}, "120000"), 0); QCOMPARE(RunGitTool(args, cancel, output, error, submit), 2); QCOMPARE(calls, 5);
        QCOMPARE(setStages({1, 2, 3}), 0);
        const GitGuiSubmit changeIndex = [&](const auto&, const auto&, const auto&, QString&) { setStages({2, 3}); return 0; };
        QCOMPARE(RunGitTool(args, cancel, output, error, changeIndex), 2); QCOMPARE(error, QString("GitIndexChangedDuringMerge"));
        QStringList diff{"app", "-git-tool", "diff", "-file1", left, "-file2", right};
        for (int code : {0, 1, 2, 3}) { status = code; QCOMPARE(RunGitTool(diff, cancel, output, error, submit), code == 1 ? 0 : code); }
        diff[4] = "/dev/null"; bool emptySeen = false;
        const GitGuiSubmit emptySubmit = [&](const auto&, const Request& Input, const auto&, QString&) { emptySeen = QFileInfo(Input.file1_).isFile() && read(Input.file1_).isEmpty(); return 1; };
        for (const auto& nullPath : {QString("/dev/null"), QString("nul"), QString("\\\\.\\NUL")})
        { diff[4] = nullPath; emptySeen = false; QCOMPARE(RunGitTool(diff, cancel, output, error, emptySubmit), 0); QVERIFY(emptySeen); }
        cancel->store(true); QCOMPARE(RunGitTool(args, cancel, output, error, submit), 3);
        QCOMPARE(GitToolExitCode(true, -1), 2); QCOMPARE(GitToolExitCode(false, 4), 2);
    }
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void saveRecoveryUsesProductNamespace()
    {
        const auto Organization = QCoreApplication::organizationName(), Application = QCoreApplication::applicationName();
        const auto Restore = qScopeGuard([Organization, Application] {
            QCoreApplication::setOrganizationName(Organization); QCoreApplication::setApplicationName(Application);
        });
        QCoreApplication::setOrganizationName("HyperCommander"); QCoreApplication::setApplicationName("HyperCompare");
        QCOMPARE(SaveRecoveryDirectory(), QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/HyperCommander/HyperCompare/recovery");
    }
    void boundedLineScanning()
    {
        const auto failure = [](auto Operation) {
            try { Operation(); return std::string{}; } catch (const Failure& error) { return error.code_; }
        };
        QCOMPARE(CountLines(""), std::size_t(0));
        const std::string mixed = "a\r\nb\rc\nend";
        const auto lines = SplitLines(mixed, {}, 4, 3); QCOMPARE(lines.size(), std::size_t(4));
        QCOMPARE(lines[0], std::string_view("a\r\n")); QCOMPARE(lines[1], std::string_view("b\r"));
        QCOMPARE(lines[2], std::string_view("c\n")); QCOMPARE(lines[3], std::string_view("end"));
        QCOMPARE(failure([&] { CountLines(mixed, {}, 3, 3); }), std::string("LineLimit"));
        QCOMPARE(failure([&] { SplitLines("a\r\n", {}, 1, 2); }), std::string("LongLineLimit"));
        QCOMPARE(failure([&] { CountLines("x", {}, 0); }), std::string("LineLimit"));
        QCOMPARE(CountLines("", {}, 0, 0), std::size_t(0));
        const std::string many(16 * 1024 * 1024, '\n'); QElapsedTimer timer; timer.start();
        QCOMPARE(failure([&] { CountLines(many, {}, 300000, 256 * 1024); }), std::string("LineLimit"));
        qInfo("16 MiB newline input rejected without line-index allocation in %lld ms", timer.elapsed());
        QCOMPARE(failure([&] { Diff(many, ""); }), std::string("LineLimit"));
        const std::string hugeLine(16 * 1024 * 1024, 'x');
        QCOMPARE(failure([&] { SplitLines(hugeLine, {}, 300000, 256 * 1024); }), std::string("LongLineLimit"));
        std::atomic_bool canceled{true}; Budget budget; budget.canceled_ = &canceled;
        QCOMPARE(failure([&] { CountLines(hugeLine, budget); }), std::string("Canceled"));
        QCOMPARE(failure([&] { SplitLines(many, budget); }), std::string("Canceled"));
        budget.canceled_ = nullptr; budget.deadline_ = std::chrono::steady_clock::now();
        QCOMPARE(failure([&] { CountLines(many, budget); }), std::string("Timeout"));
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        write(request.file1_, QByteArray(many.data(), qsizetype(many.size()))); write(request.file2_, "right");
        auto cancel = std::make_shared<std::atomic_bool>(false);
        QCOMPARE(Execute(request, cancel, false).error_, QString("LineLimit"));
        write(request.file1_, "left"); const auto session = Execute(request, cancel, false);
        QCOMPARE(CompareOpenBuffers(request, session, {QByteArray(many.data(), qsizetype(many.size())), "right"}, {}).error_, QString("LineLimit"));
    }
    void recoveryCrashChild()
    {
        const auto root = qEnvironmentVariable("HC_SAVE_CRASH_ROOT"); if (root.isEmpty()) return;
        const auto phase = qEnvironmentVariableIntValue("HC_SAVE_CRASH_PHASE");
        const auto path = QDir(root).filePath("destination.txt");
        const hc::storage::Locator destination{path.startsWith("//") || path.startsWith("\\\\") ? hc::storage::LocatorKind::Smb : hc::storage::LocatorKind::Local, path.toStdString()};
        auto writer = hc::storage::MakeNativeWritableStorage(destination.kind_, hc::storage::MakeNativeReadProvider(destination.kind_));
        const auto inspected = writer->Inspect(destination, {}); QVERIFY(inspected.HasValue()); QVERIFY(inspected.Value());
        SaveRecoveryJournal journal(qEnvironmentVariable("HC_SAVE_CRASH_JOURNALS")); auto checkpoint = journal.Checkpoint();
        hc::storage::OperationContext context; context.writeCheckpoint_ = [checkpoint, phase](const auto& Record, auto Previous) {
            auto saved = checkpoint(Record, Previous);
            if (saved.HasValue() && int(Record.phase_) == phase) TerminateProcess(GetCurrentProcess(), 73);
            return saved;
        };
        const QByteArray payload("new result\n");
        const auto saved = hc::document::SaveDocumentBytes(*writer, destination, {true, inspected.Value()->id_.revision_},
            {reinterpret_cast<const std::byte*>(payload.constData()), std::size_t(payload.size())}, context);
        QFAIL(saved.HasValue() ? "Crash checkpoint did not fire" : saved.Failure().code_.c_str());
    }
    void saveRecoveryAtCommitBoundaries()
    {
        for (int phase = 0; phase <= 3; ++phase)
        {
            QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path = dir.filePath("destination.txt"); write(path, "original\n");
            auto env = QProcessEnvironment::systemEnvironment(); env.insert("HC_SAVE_CRASH_ROOT", dir.path()); env.insert("HC_SAVE_CRASH_PHASE", QString::number(phase)); env.insert("HC_SAVE_CRASH_JOURNALS", dir.filePath("journals"));
            QProcess child; child.setProcessEnvironment(env); child.start(QCoreApplication::applicationFilePath(), {"recoveryCrashChild", "-o", dir.filePath("child.txt") + ",txt"});
            QVERIFY(child.waitForStarted()); QVERIFY(child.waitForFinished(15000)); QCOMPARE(child.exitCode(), 73);
            const auto files = QDir(dir.filePath("journals")).entryList({"*.hcsave"}, QDir::Files); QCOMPARE(files.size(), 1);
            Request request; request.mode_ = "recover"; request.journal_ = QDir(dir.filePath("journals")).filePath(files[0]); request.dryRun_ = true;
            auto result = Execute(request, std::make_shared<std::atomic_bool>(false), true); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.outcome_, QString("RecoveryPreview")); QVERIFY(!result.saveRecovery_["identitiesVerified"].toBool());
            QCOMPARE(QFileInfo::exists(path), phase != 2);
            const auto reviewedHash = result.saveRecovery_["journalSha256"].toString().toLatin1(); QCOMPARE(reviewedHash.size(), 64);
            if (phase == 2)
            {
                { QFile journal(request.journal_); QVERIFY(journal.open(QIODevice::Append)); journal.write("{torn"); }
                auto apply = request; apply.dryRun_ = false; Result bound; bool refused = false;
                try { RecoverSavedFile(apply, bound, {}, reviewedHash); }
                catch (const Failure& error) { refused = error.code_ == "SaveRecoveryPreviewChanged"; }
                QVERIFY(refused); QVERIFY(!QFileInfo::exists(path));
            }
            request.dryRun_ = false; result = Execute(request, std::make_shared<std::atomic_bool>(false), true);
            QVERIFY2(result.exitCode_ == 0, qPrintable(result.error_)); QVERIFY(result.saveRecovery_["identitiesVerified"].toBool());
            QCOMPARE(read(path), phase == 3 ? QByteArray("new result\n") : QByteArray("original\n"));
            if (phase == 2) QVERIFY(result.warnings_.contains("SaveRecoveryIgnoredTornTail"));
            QVERIFY(QFileInfo::exists(request.journal_)); QVERIFY(result.recovery_.size() >= 2);
            const auto again = Execute(request, std::make_shared<std::atomic_bool>(false), true); QCOMPARE(again.exitCode_, 0);
            QCOMPARE(read(path), phase == 3 ? QByteArray("new result\n") : QByteArray("original\n"));
        }
    }
    void saveRecoveryRejectsForeignDestinationAndCorruptJournal()
    {
        QTemporaryDir dir; const auto path = dir.filePath("destination.txt"); write(path, "original\n");
        auto env = QProcessEnvironment::systemEnvironment(); env.insert("HC_SAVE_CRASH_ROOT", dir.path()); env.insert("HC_SAVE_CRASH_PHASE", "2"); env.insert("HC_SAVE_CRASH_JOURNALS", dir.filePath("journals"));
        QProcess child; child.setProcessEnvironment(env); child.start(QCoreApplication::applicationFilePath(), {"recoveryCrashChild", "-o", dir.filePath("child.txt") + ",txt"}); QVERIFY(child.waitForStarted()); QVERIFY(child.waitForFinished(15000)); QCOMPARE(child.exitCode(), 73);
        const auto files = QDir(dir.filePath("journals")).entryList({"*.hcsave"}, QDir::Files); QCOMPARE(files.size(), 1);
        Request r; r.mode_ = "recover"; r.journal_ = QDir(dir.filePath("journals")).filePath(files[0]);
        write(path, "external change\n"); auto result = Execute(r, std::make_shared<std::atomic_bool>(false), true);
        QCOMPARE(result.exitCode_, 2); QCOMPARE(result.error_, QString("write-recovery-destination-changed")); QCOMPARE(read(path), QByteArray("external change\n"));
        const auto journal = read(r.journal_); write(r.journal_, journal + "bad complete record\n"); result = Execute(r, std::make_shared<std::atomic_bool>(false), true);
        QCOMPARE(result.error_, QString("SaveRecoveryCorrupt")); QCOMPARE(read(path), QByteArray("external change\n"));
        write(r.journal_, journal); auto mutated = journal; mutated.replace("backedUp", "finished"); write(r.journal_, mutated);
        result = Execute(r, std::make_shared<std::atomic_bool>(false), true); QCOMPARE(result.error_, QString("SaveRecoveryInconsistent"));
        QCOMPARE(read(path), QByteArray("external change\n"));
    }
    void saveRecoveryCleanupAndJournalFailure()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out"); r.takeAll_ = "right";
        write(r.file1_, "left\n"); write(r.file2_, "right\n");
        const QDir journals(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/recovery");
        const auto before = journals.entryList({"*.hcsave"}, QDir::Files);
        auto saved = Execute(r, std::make_shared<std::atomic_bool>(false), true); QCOMPARE(saved.exitCode_, 0); QVERIFY(saved.recovery_.isEmpty()); QCOMPARE(read(r.output_), QByteArray("right\n"));
        QCOMPARE(journals.entryList({"*.hcsave"}, QDir::Files), before);
        r.overwrite_ = true; r.takeAll_ = "left"; saved = Execute(r, std::make_shared<std::atomic_bool>(false), true); QCOMPARE(saved.exitCode_, 0); QVERIFY(saved.recovery_.isEmpty()); QCOMPARE(read(r.output_), QByteArray("left\n"));
        QCOMPARE(journals.entryList({"*.hcsave"}, QDir::Files), before);
        // Losing access to the journal must stop the write before moving the original.
        const auto unavailable = dir.filePath("journal-folder"); SaveRecoveryJournal journal(unavailable); QVERIFY(QDir{}.rmdir(unavailable));
        hc::storage::Locator destination{hc::storage::LocatorKind::Local, r.output_.toStdString()};
        auto writer = hc::storage::MakeNativeWritableStorage(destination.kind_, hc::storage::MakeNativeReadProvider(destination.kind_));
        const auto expected = writer->Inspect(destination, {}); QVERIFY(expected.HasValue()); QVERIFY(expected.Value());
        hc::storage::OperationContext ctx; ctx.writeCheckpoint_ = journal.Checkpoint(); const QByteArray payload("should not publish");
        const auto failed = hc::document::SaveDocumentBytes(*writer, destination, {true, expected.Value()->id_.revision_},
            {reinterpret_cast<const std::byte*>(payload.constData()), std::size_t(payload.size())}, ctx);
        QVERIFY(!failed.HasValue()); QCOMPARE(failed.Failure().code_, std::string("save-journal-open")); QCOMPARE(read(r.output_), QByteArray("left\n"));
        QVERIFY(QDir(dir.path()).entryList({".hc-*"}, QDir::Files | QDir::Hidden).isEmpty());
    }
    void saveRecoveryCannotRunInBatch()
    {
        QTemporaryDir dir; write(dir.filePath("recover.json"), QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"mode", "recover"}, {"options", QJsonObject{{"journal", "unused.hcsave"}}}}).toJson());
        manifest(dir.filePath("batch.json"), {"recover.json"}); Request request; request.mode_ = "batch"; request.manifest_ = dir.filePath("batch.json");
        bool rejected = false;
        try { RunBatch(request, std::make_shared<std::atomic_bool>(false), [](const auto&) { return true; }); }
        catch (const Failure& failure) { rejected = failure.code_ == "BatchModeUnsupported"; }
        QVERIFY(rejected);
    }
    void recoveryJournalFailureProtectsWorkAndDirectoryOutput()
    {
        QTemporaryDir dir; Request merge; merge.mode_ = "merge"; merge.file1_ = dir.filePath("left"); merge.file2_ = dir.filePath("right"); merge.output_ = dir.filePath("result");
        write(merge.file1_, "left\n"); write(merge.file2_, "right\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto session = Execute(merge, cancel, false); const MergeWork work{session.inputs_[0].utf8_, session.plan_->initial_, false};
        const auto workPath = dir.filePath("work.hcmerge"); const auto saved = SaveMergeWorkFile(workPath, merge, session, work, {}, false, {}); const auto original = read(workPath);
        Request plan; plan.mode_ = "directory-merge"; plan.headless_ = true; plan.takeAll_ = "left"; plan.overwrite_ = true;
        plan.file1_ = dir.filePath("l"); plan.file2_ = dir.filePath("r"); plan.output_ = dir.filePath("out"); plan.planOut_ = dir.filePath("plan.json");
        for (const auto& path : {plan.file1_, plan.file2_, plan.output_}) QVERIFY(QDir{}.mkpath(path));
        write(plan.file1_ + "/a", "new"); write(plan.output_ + "/a", "old"); QCOMPARE(Execute(plan, cancel, true).exitCode_, 0);
        const auto oldName = QCoreApplication::applicationName(); QCoreApplication::setApplicationName("RecoveryBlocked-" + QUuid::createUuid().toString(QUuid::Id128));
        const auto blocked = SaveRecoveryDirectory(); const auto cleanup = qScopeGuard([oldName, blocked] { QFile::remove(blocked); QCoreApplication::setApplicationName(oldName); });
        QVERIFY(QDir{}.mkpath(QFileInfo(blocked).absolutePath())); write(blocked, "not a directory");
        QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(workPath, merge, session, work, saved.expected_, true, {}), Failure); QCOMPARE(read(workPath), original);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = plan.planOut_;
        auto result = Execute(apply, cancel, true); QCOMPARE(result.error_, QString("SaveRecoveryDirectory")); QCOMPARE(read(plan.output_ + "/a"), QByteArray("old"));
        QVERIFY(QFile::remove(blocked)); apply.resume_ = true; result = Execute(apply, cancel, true);
        QVERIFY2(result.exitCode_ == 0, qPrintable(result.error_)); QCOMPARE(read(plan.output_ + "/a"), QByteArray("new"));
        const auto updated = SaveMergeWorkFile(workPath, merge, session, work, saved.expected_, true, {}); QVERIFY(updated.recovery_.isEmpty());
        QVERIFY(QDir(SaveRecoveryDirectory()).entryList({"*.hcsave"}, QDir::Files).isEmpty());
    }
    void inputSavePreservesEncodingAndRevision()
    {
        QTemporaryDir dir; const auto target = dir.filePath("target");
        write(target, QByteArray::fromHex("fffe61000a00")); auto snapshot = ReadTextSnapshot(target, "", {});
        auto saved = SaveInputBuffer(snapshot, QString::fromUtf8("가\n").toUtf8(), {}); QVERIFY2(saved.error_.isEmpty(), qPrintable(saved.error_));
        QCOMPARE(read(target), QByteArray::fromHex("fffe00ac0a00")); QVERIFY(saved.recovery_.isEmpty());
        write(target, QByteArray::fromHex("fffe62000a00")); saved = SaveInputBuffer(saved.snapshot_, "overwrite", {}); QVERIFY(!saved.error_.isEmpty()); QCOMPARE(read(target), QByteArray::fromHex("fffe62000a00"));
        write(target, QByteArray::fromHex("b0a10a")); snapshot = ReadTextSnapshot(target, "CP949", {});
        saved = SaveInputBuffer(snapshot, QString::fromUtf8("😀\n").toUtf8(), {}); QVERIFY(!saved.error_.isEmpty()); QCOMPARE(read(target), QByteArray::fromHex("b0a10a"));
        snapshot = ReadTextSnapshot(target, "CP949", {}); saved = SaveInputBuffer(snapshot, {}, {}); QVERIFY2(saved.error_.isEmpty(), qPrintable(saved.error_)); QCOMPARE(read(target), QByteArray{});
    }
    void saveRecoveryCommandLine()
    {
        auto parsed = Parse({"hc", "-mode", "recover", "-journal", "save.hcsave", "-dryrun", "-format", "json"}, true); QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.mode_, QString("recover"));
        QVERIFY(!Parse({"hc", "-mode", "recover", "-journal", "save.hcsave", "-report", "out.txt"}, true).error_.isEmpty());
        QVERIFY(!Parse({"hc", "-mode", "recover", "-journal", "save.hcsave", "-file1", "anything"}, true).error_.isEmpty());
        QVERIFY(Parse({"hc", "-mode", "recover"}, true).error_.isEmpty());
        Request list; list.mode_ = "recover"; const auto listed = Execute(list, std::make_shared<std::atomic_bool>(false), true);
        QCOMPARE(listed.exitCode_, 0); QCOMPARE(listed.outcome_, QString("RecoveryJournals")); QCOMPARE(listed.saveRecovery_["directory"].toString(), SaveRecoveryDirectory());
        QVERIFY(!Parse({"hc", "-mode", "recover", "-journal", "save.hcsave", "-gui"}, true).error_.isEmpty());
    }
    void guiTransportOptions()
    {
        auto parsed = Parse({"hc", "-gui", "-reuse", "-wait-timeout-ms", "100", "-file1", "left", "-file2", "right"}, true);
        QVERIFY(parsed.error_.isEmpty()); QVERIFY(parsed.request_.reuse_); QVERIFY(parsed.request_.wait_); QCOMPARE(parsed.request_.guiWaitMs_, 100);
        QVERIFY(!Parse({"hc", "-reuse", "-file1", "left", "-file2", "right"}, true).error_.isEmpty());
        QVERIFY(!Parse({"hc", "-wait-timeout-ms", "100", "-file1", "left", "-file2", "right"}, false).error_.isEmpty());
    }
    void largeBoundaryExactScripts()
    {
        std::string large, different; for (int i = 0; i < 20000; ++i) { large += "line-" + std::to_string(i) + "\r\n"; different += "other-" + std::to_string(i) + "\r\n"; }
        for (const auto& pair : {std::pair{std::string{}, large}, std::pair{large, std::string{}}, std::pair{large, different}, std::pair{std::string("head\ntail"), "head\n" + large + "tail"}})
        {
            const auto edits = Diff(pair.first, pair.second); QCOMPARE(edits.size(), std::size_t(1)); QCOMPARE(Apply(pair.first, edits), pair.second);
            QCOMPARE(edits[0].otherEnd_ - edits[0].otherBegin_, SplitLines(edits[0].replacement_).size());
            const auto map = AlignmentMap::Build(SplitLines(pair.first).size(), SplitLines(pair.second).size(), edits); QVERIFY(map.RowCount() >= 20000);
        }
        const auto merged = Merge("head\ntail", "head\n" + large + "tail", "head\nTAIL"); QVERIFY(merged.conflicts_.empty()); QCOMPARE(merged.text_, "head\n" + large + "TAIL");
        const auto shorter = large.substr(0, large.find("line-2500\r\n")), other = different.substr(0, different.find("other-2500\r\n"));
        const auto edits = Diff(shorter, other); QCOMPARE(edits.size(), std::size_t(1)); QCOMPARE(Apply(shorter, edits), other);
        Budget low; low.steps_ = 10; QVERIFY_EXCEPTION_THROWN(Diff("", large, low), Failure); QVERIFY_EXCEPTION_THROWN(Diff(large, different, low), Failure);
        std::atomic_bool stop{true}; low.canceled_ = &stop; QVERIFY_EXCEPTION_THROWN(Diff("", large, low), Failure);
    }
    void disjointShortcutRetainsSharedInterior()
    {
        std::string left, right;
        for (int i = 0; i < 500; ++i) { left += "left\n"; right += "right\n"; }
        for (int i = 0; i < 4000; ++i) { left += "shared\n"; right += "shared\n"; }
        for (int i = 0; i < 500; ++i) { left += "left\n"; right += "right\n"; }
        const auto edits = Diff(left, right); QCOMPARE(edits.size(), std::size_t(2)); QCOMPARE(Apply(left, edits), right);
        QCOMPARE(edits[0].end_, std::size_t(500)); QCOMPARE(edits[1].begin_, std::size_t(4500));
    }
    void batchResultsConcurrencyAndConsole()
    {
        QTemporaryDir dir; write(dir.filePath("a"), "a"); write(dir.filePath("b"), "b");
        requestFile(dir.filePath("same.json"), "a", "a"); requestFile(dir.filePath("diff.json"), "a", "b"); requestFile(dir.filePath("merge.json"), "a", "b", "out");
        const auto path = dir.filePath("batch.json"); manifest(path, {"same.json", "diff.json", "merge.json"});
        auto parsed = Parse({"hc", "-mode", "batch", "-manifest", path, "-jobs", "2"}, true); QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_));
        QVector<QJsonObject> events; QCOMPARE(RunBatch(parsed.request_, std::make_shared<std::atomic_bool>(false), [&](const auto& Event) { events.append(Event); return true; }), 1);
        QCOMPARE(events.back()["event"].toString(), "batchSummary"); QCOMPARE(events.back()["success"].toInt(), 2); QCOMPARE(events.back()["different"].toInt(), 1); QCOMPARE(read(dir.filePath("out")), "a");
        QSet<QString> ids; for (const auto& event : events) if (event["event"] == "result") { QVERIFY(!ids.contains(event["jobId"].toString())); ids.insert(event["jobId"].toString()); } QCOMPARE(ids.size(), 3);
        manifest(path, {"same.json", "diff.json"}); QProcess cli; cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-mode", "batch", "-manifest", path, "-jobs", "2"});
        QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 1); QVERIFY(cli.readAllStandardError().isEmpty());
        auto lines = cli.readAllStandardOutput().trimmed().split('\n'); QCOMPARE(lines.size(), 7); QCOMPARE(QJsonDocument::fromJson(lines.back()).object()["event"].toString(), "batchSummary");
        const auto report = dir.filePath("report.ndjson"); cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-mode", "batch", "-manifest", path, "-report", report});
        QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 1); QVERIFY(cli.readAllStandardOutput().isEmpty()); QCOMPARE(read(report).trimmed().split('\n').size(), 7);
    }
    void batchFailFastAndDifferencePriority()
    {
        QTemporaryDir dir; write(dir.filePath("a"), "a"); write(dir.filePath("b"), "b");
        requestFile(dir.filePath("first.json"), "missing", "b"); requestFile(dir.filePath("second.json"), "a", "b", "out"); manifest(dir.filePath("batch.json"), {"first.json", "second.json"});
        const auto parsed = Parse({"hc", "-mode", "batch", "-manifest", dir.filePath("batch.json"), "-failfast"}, true); QVERIFY(parsed.error_.isEmpty()); QVector<QJsonObject> events;
        auto sink = [&](const QJsonObject& Event) { events.append(Event); return true; };
        QCOMPARE(RunBatch(parsed.request_, std::make_shared<std::atomic_bool>(false), sink), 2); QVERIFY(!QFileInfo::exists(dir.filePath("out"))); QCOMPARE(events.back()["skipped"].toInt(), 1);
        requestFile(dir.filePath("first.json"), "a", "b"); events.clear(); QCOMPARE(RunBatch(parsed.request_, std::make_shared<std::atomic_bool>(false), sink), 1); QCOMPARE(read(dir.filePath("out")), "a"); QCOMPARE(events.back()["skipped"].toInt(), 0);
    }
    void batchPreflightConflictsAndManifestValidation()
    {
        QTemporaryDir dir; write(dir.filePath("a"), "a"); write(dir.filePath("b"), "b"); const auto path = dir.filePath("batch.json");
        requestFile(dir.filePath("one.json"), "a", "b", "out"); requestFile(dir.filePath("two.json"), "a", "b", "out"); manifest(path, {"one.json", "two.json"});
        auto parsed = Parse({"hc", "-mode", "batch", "-manifest", path}, true); QVERIFY(parsed.error_.isEmpty()); int delivered = 0;
        auto reject = [&] { bool rejected = false; try { RunBatch(parsed.request_, std::make_shared<std::atomic_bool>(false), [&](const auto&) { ++delivered; return true; }); } catch (const Failure&) { rejected = true; } QVERIFY(rejected); QCOMPARE(delivered, 0); QVERIFY(!QFileInfo::exists(dir.filePath("out"))); };
        reject(); requestFile(dir.filePath("two.json"), "out", "b"); reject();
        requestFile(dir.filePath("two.json"), "a", "b"); parsed.request_.report_ = dir.filePath("a"); reject(); parsed.request_.report_.clear();
        const auto alias = dir.filePath("alias"); QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(alias.utf16()), reinterpret_cast<LPCWSTR>(dir.filePath("a").utf16()), nullptr));
        requestFile(dir.filePath("two.json"), "a", "b", "alias"); reject();
        write(path, "{\"schemaVersion\":1,\"jobs\":[],\"jobs\":[]}"); reject();
        manifest(path, {"one.json"}); auto json = QJsonDocument::fromJson(read(path)).object(); auto jobs = json["jobs"].toArray(); jobs.append(jobs[0]); json["jobs"] = jobs; write(path, QJsonDocument(json).toJson()); reject();
        QVERIFY(!Parse({"hc", "-mode", "batch", "-manifest", path, "-jobs", "3"}, true).error_.isEmpty());
        QVERIFY(!Parse({"hc", "-mode", "batch", "-manifest", path, "-gui"}, true).error_.isEmpty());
    }
    void batchCancellationAndDeliveryFailure()
    {
        QTemporaryDir dir; write(dir.filePath("a"), "a"); write(dir.filePath("b"), "b"); requestFile(dir.filePath("one.json"), "a", "b", "out"); requestFile(dir.filePath("two.json"), "a", "b"); manifest(dir.filePath("batch.json"), {"one.json", "two.json"});
        const auto parsed = Parse({"hc", "-mode", "batch", "-manifest", dir.filePath("batch.json")}, true); QVERIFY(parsed.error_.isEmpty()); auto canceled = std::make_shared<std::atomic_bool>(false); QVector<QJsonObject> events;
        QCOMPARE(RunBatch(parsed.request_, canceled, [&](const QJsonObject& Event) { events.append(Event); if (Event["event"] == "started") canceled->store(true); return true; }), 3);
        QCOMPARE(events.back()["canceled"].toInt(), 2); QVERIFY(!QFileInfo::exists(dir.filePath("out")));
        canceled->store(false); QCOMPARE(RunBatch(parsed.request_, canceled, [](const auto&) { return false; }), 2); QVERIFY(canceled->load()); QVERIFY(!QFileInfo::exists(dir.filePath("out")));
        auto timed = parsed.request_; timed.timeoutMs_ = 100; canceled->store(false);
        QCOMPARE(RunBatch(timed, canceled, [](const QJsonObject& Event) { if (Event["event"] == "started") std::this_thread::sleep_for(std::chrono::milliseconds(150)); return true; }), 2); QVERIFY(!QFileInfo::exists(dir.filePath("out")));
        canceled->store(false); QCOMPARE(RunBatch(parsed.request_, canceled, [](const QJsonObject& Event) { return Event["event"] != "result"; }), 2); QCOMPARE(read(dir.filePath("out")), "a");
    }
    void batchAppliesReviewedDirectoryPlan()
    {
        QTemporaryDir dir; QVERIFY(QDir().mkdir(dir.filePath("left"))); QVERIFY(QDir().mkdir(dir.filePath("right"))); write(dir.filePath("left/a"), "copy");
        Request plan; plan.mode_ = "directory-merge"; plan.headless_ = true; plan.file1_ = dir.filePath("left"); plan.file2_ = dir.filePath("right"); plan.output_ = dir.filePath("output"); plan.planOut_ = dir.filePath("plan.json"); plan.takeAll_ = "left";
        auto planned = Execute(plan, std::make_shared<std::atomic_bool>(false), true); QVERIFY2(planned.error_.isEmpty(), qPrintable(planned.error_));
        write(dir.filePath("apply.json"), QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"mode", "apply"}, {"options", QJsonObject{{"plan", "plan.json"}}}}).toJson());
        manifest(dir.filePath("batch.json"), {"apply.json"}); const auto parsed = Parse({"hc", "-mode", "batch", "-manifest", dir.filePath("batch.json")}, true); QVERIFY(parsed.error_.isEmpty());
        QVector<QJsonObject> events; QCOMPARE(RunBatch(parsed.request_, std::make_shared<std::atomic_bool>(false), [&](const auto& Event) { events.append(Event); return true; }), 0);
        QCOMPARE(read(dir.filePath("output/a")), "copy"); QCOMPARE(events[1]["result"].toObject()["commit"].toString(), "Committed");
        // The apply output must not contain its batch controller file, even for a resumed plan.
        manifest(dir.filePath("output/batch.json"), {"../apply.json"}); auto collision = parsed.request_; collision.manifest_ = dir.filePath("output/batch.json");
        bool rejected = false; try { RunBatch(collision, std::make_shared<std::atomic_bool>(false), [](const auto&) { return true; }); } catch (const Failure& error) { rejected = error.code_ == "BatchPathConflict"; } QVERIFY(rejected);
    }
    void requestFilesRelativeRolesAndEncodings()
    {
        QTemporaryDir dir; const auto requestPath = dir.filePath(QString::fromUtf8("요청 😀.json"));
        write(dir.filePath("left.txt"), QByteArray::fromHex("b0a10a")); write(dir.filePath("right.txt"), QString::fromUtf8("가\n").toUtf8());
        const QJsonObject json{{"schemaVersion", 1}, {"requestId", "encoding-test"}, {"mode", "compare"},
            {"inputs", QJsonObject{{"left", QJsonObject{{"path", "left.txt"}}}, {"right", QJsonObject{{"path", "right.txt"}}}}},
            {"policy", QJsonObject{{"encodingByRole", QJsonObject{{"left", "CP949"}, {"right", "UTF-8"}}}}}};
        write(requestPath, QJsonDocument(json).toJson()); auto parsed = Parse({"hc", "-request", requestPath, "-format", "json"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QCOMPARE(parsed.request_.file1_, dir.filePath("left.txt")); QCOMPARE(InputEncoding(parsed.request_, 0), "CP949");
        auto result = Execute(parsed.request_, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QVERIFY(result.edits_.empty()); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.outcome_, "Equivalent"); QCOMPARE(result.Json()["requestId"].toString(), "encoding-test"); QCOMPARE(result.inputs_[0].encoding_, "CP949");
        auto three = json; auto inputs = three["inputs"].toObject(); inputs["center"] = QJsonObject{{"path", "right.txt"}}; three["inputs"] = inputs; write(requestPath, QJsonDocument(three).toJson());
        parsed = Parse({"hc", "-request", requestPath, "-timeout-ms", "1234"}, true); QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.file2_, dir.filePath("right.txt")); QCOMPARE(parsed.request_.file3_, dir.filePath("right.txt")); QCOMPARE(parsed.request_.timeoutMs_, 1234);
        QProcess cli; cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-request", requestPath, "-format", "json"}); QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 0);
        QCOMPARE(QJsonDocument::fromJson(cli.readAllStandardOutput()).object()["operation"].toString(), "compare3");
    }
    void requestValidationAndProtectedFiles()
    {
        QTemporaryDir dir; const auto path = dir.filePath("request.json"); const QJsonObject json{{"schemaVersion", 1}, {"mode", "merge"},
            {"inputs", QJsonObject{{"left", QJsonObject{{"path", "a"}}}, {"right", QJsonObject{{"path", "b"}}}}},
            {"output", QJsonObject{{"path", "out"}}}, {"options", QJsonObject{{"takeall", "left"}}}};
        write(dir.filePath("a"), "a"); write(dir.filePath("b"), "b");
        const auto bytes = QJsonDocument(json).toJson();
        QVector<QByteArray> invalid{QByteArray(1024 * 1024 + 1, ' '), "{}", "{\"schemaVersion\":1,\"schem\\u0061Version\":1}"};
        auto value = json; value["unknown"] = true; invalid << QJsonDocument(value).toJson(); value = json; value["schemaVersion"] = 2; invalid << QJsonDocument(value).toJson();
        value = json; value["limits"] = QJsonObject{{"timeoutMs", 500.5}}; invalid << QJsonDocument(value).toJson();
        value = json; value["output"] = QJsonObject{{"path", "request.json"}, {"overwrite", true}}; invalid << QJsonDocument(value).toJson();
        value = json; value["policy"] = QJsonObject{{"encodingByRole", QJsonObject{{"left", "unknown"}}}}; invalid << QJsonDocument(value).toJson();
        for (const auto& data : invalid) { write(path, data); QVERIFY2(!Parse({"hc", "-request", path}, true).error_.isEmpty(), data.constData()); QCOMPARE(read(path), data); }
        write(path, bytes); QVERIFY(!Parse({"hc", "-request", path, "-file1", "override"}, true).error_.isEmpty());
        const auto alias = dir.filePath("alias.json"); QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(alias.utf16()), reinterpret_cast<LPCWSTR>(path.utf16()), nullptr));
        QVERIFY(!Parse({"hc", "-request", path, "-report", alias}, true).error_.isEmpty());
        auto parsed = Parse({"hc", "-request", path}, true); QVERIFY(parsed.error_.isEmpty()); const auto result = Execute(parsed.request_, std::make_shared<std::atomic_bool>(false), true);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.exitCode_, 0); QCOMPARE(read(dir.filePath("out")), "a"); QCOMPARE(read(path), bytes);
    }
    void docxParagraphProjectionAndLocations()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.docx"); request.file2_ = dir.filePath("right.docx"); request.headless_ = true;
        const auto common = test::Paragraph(QString::fromUtf8("한글 & <문단> 😀"));
        write(request.file1_, test::Docx(common + test::Paragraph("left") + "<w:p><w:r><w:t>a</w:t><w:tab/><w:t>b</w:t><w:br/><w:t>c</w:t></w:r></w:p>"));
        write(request.file2_, test::Docx(common + test::Paragraph("right") + "<w:p><w:r><w:t>a</w:t><w:tab/><w:t>b</w:t><w:br/><w:t>c</w:t></w:r></w:p>"));
        auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.exitCode_, 1);
        QCOMPARE(result.operation_, "compare-document"); QVERIFY(!result.Json()["coverage"].toObject()["scopeComplete"].toBool());
        QVERIFY(!result.Json()["extension"].toObject()["documents"].toArray()[0].toObject()["paragraphs"].toArray()[0].toObject().contains("text"));
        QVERIFY(result.Json(true)["extension"].toObject()["documents"].toArray()[0].toObject()["paragraphs"].toArray()[0].toObject().contains("text"));
        const auto changes = result.extension_["changes"].toArray(); QCOMPARE(changes.size(), 1); QCOMPARE(changes[0].toObject()["begin"].toInt(), 1); QCOMPARE(changes[0].toObject()["end"].toInt(), 2);
        const auto paragraphs = result.extension_["documents"].toArray()[0].toObject()["paragraphs"].toArray(); QCOMPARE(paragraphs.size(), 3);
        QCOMPARE(paragraphs[2].toObject()["text"].toString(), "a\tb\nc"); QCOMPARE(paragraphs[0].toObject()["text"].toString(), QString::fromUtf8("한글 & <문단> 😀"));
        const auto location = paragraphs[1].toObject()["location"].toObject(); QCOMPARE(location["schema"].toString(), "office.paragraph.v1");
        QCOMPARE(location["payload"].toObject()["paragraph"].toInt(), 1); QCOMPARE(location["payload"].toObject()["locator"].toObject()["entryPath"].toString(), "word/document.xml");
        request.mode_ = "probe"; result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QCOMPARE(result.exitCode_, 0);
        request.mode_ = "merge"; result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY(!result.error_.isEmpty());
    }
    void progressiveComparisonResults()
    {
        QTemporaryDir dir;
        Request request;
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto compareFiles = [&](const QString& Extension, const QByteArray& Left, const QByteArray& Right) {
            request.file1_ = dir.filePath("left." + Extension);
            request.file2_ = dir.filePath("right." + Extension);
            write(request.file1_, Left); write(request.file2_, Right);
            request.preview_ = std::make_shared<ComparisonPreviewChannel>();
            return Execute(request, canceled, false);
        };
        auto result = compareFiles("txt", "same\nleft\n", "same\nright\n");
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        auto preview = request.preview_->Take();
        QVERIFY(preview && preview->kind_ == ComparisonPreview::Kind::Text);
        QCOMPARE(preview->compared_[0], std::size_t(2));
        QCOMPARE(preview->changes_.front().begin_, result.edits_.front().begin_);
        QCOMPARE(preview->text_[0], "same\nleft\n");

        QImage image(20, 256, QImage::Format_RGBA8888); image.fill(Qt::white);
        auto changed = image.copy(); changed.setPixelColor(2, 42, Qt::black);
        result = compareFiles("png", png(image), png(changed));
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        preview = request.preview_->Take();
        QVERIFY(preview && preview->kind_ == ComparisonPreview::Kind::Image);
        QVERIFY(!preview->images_[0].isEmpty() && !preview->images_[1].isEmpty());
        QCOMPARE(preview->compared_[0], std::size_t(256));
        QCOMPARE(preview->different_, std::uint64_t(1));

        const auto left = test::StoredZip({{"same.txt", "same"}, {"left.txt", "left"}, {"change.txt", "before"}});
        const auto right = test::StoredZip({{"same.txt", "same"}, {"right.txt", "right"}, {"change.txt", "after"}});
        for (const auto& engine : {QString("zip"), QString("native")}) {
            request.archiveEngine_ = engine;
            result = compareFiles("zip", left, right);
            QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
            preview = request.preview_->Take();
            QVERIFY(preview && preview->kind_ == ComparisonPreview::Kind::Archive);
            QCOMPARE(preview->compared_[0], std::size_t(4));
            QMap<QString, QString> expected, published;
            for (const auto& value : result.extension_["entries"].toArray()) {
                const auto item = value.toObject(); expected[item["path"].toString()] = item["state"].toString();
            }
            for (const auto& value : preview->entries_) {
                const auto item = value.toObject(); published[item["path"].toString()] = item["state"].toString();
            }
            QCOMPARE(published, expected);
        }
        result = compareFiles("docx", test::Docx(test::Paragraph("left paragraph")), test::Docx(test::Paragraph("right paragraph")));
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        preview = request.preview_->Take();
        QVERIFY(preview && preview->kind_ == ComparisonPreview::Kind::Document);
        QCOMPARE(preview->text_[0], "left paragraph\n");
        QCOMPARE(preview->compared_[0], std::size_t(1));
        QCOMPARE(preview->different_, std::uint64_t(1));
        QCOMPARE(result.extension_["changes"].toArray().size(), 1);
    }
    void docxScopeStrictAndPackageChanges()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.docx"); request.file2_ = dir.filePath("right.docx"); request.headless_ = true;
        const auto body = test::Paragraph("same") + "<w:tbl><w:tr><w:tc>" + test::Paragraph("table") + "</w:tc></w:tr></w:tbl>" +
            "<w:del>" + test::Paragraph("deleted") + "</w:del><w:p><w:r><w:drawing><w:txbxContent>" + test::Paragraph("textbox") + "</w:txbxContent></w:drawing></w:r></w:p>";
        write(request.file1_, test::Docx(body, "left-style")); write(request.file2_, test::Docx(body, "right-style", true));
        auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.exitCode_, 1);
        QVERIFY(result.extension_["textEqual"].toBool()); QVERIFY(!result.extension_["contentsEqual"].toBool());
        const auto paragraphs = result.extension_["documents"].toArray()[1].toObject()["paragraphs"].toArray(); QCOMPARE(paragraphs.size(), 3); QCOMPARE(paragraphs[1].toObject()["text"].toString(), "table");
        write(request.file2_, read(request.file1_)); result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QCOMPARE(result.exitCode_, 0);
        QProcess cli; cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", request.file1_, "-file2", request.file2_, "-format", "json"}); QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 0);
        QCOMPARE(QJsonDocument::fromJson(cli.readAllStandardOutput()).object()["extension"].toObject()["engine"].toString(), "office.docx");
        cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", request.file1_, "-file2", request.file2_, "-format", "json", "-include-content"}); QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 0);
        QCOMPARE(QJsonDocument::fromJson(cli.readAllStandardOutput()).object()["extension"].toObject()["documents"].toArray()[0].toObject()["paragraphs"].toArray()[0].toObject()["text"].toString(), "same");
    }
    void docxRejectsInvalidXmlRelationshipsAndLimits()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.docx"); request.file2_ = dir.filePath("right.docx"); request.headless_ = true;
        write(request.file2_, test::Docx(test::Paragraph("valid")));
        auto reject = [&](const QByteArray& Bytes, const QString& Reason) {
            write(request.file1_, Bytes); const auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false);
            QCOMPARE(result.exitCode_, 2); QVERIFY2(result.error_.contains(Reason), qPrintable(result.error_));
        };
        reject(test::StoredZip({{"other", "not a document"}}), "DocxMissingPart");
        reject(test::Docx("<w:p>"), "DocxInvalidXml");
        reject(test::Docx(test::Paragraph("ok"), {}, false, "../outside.xml"), "DocxPartPathUnsupported");
        reject(test::Docx(test::Paragraph("ok"), {}, false, "https://invalid.example/document.xml"), "DocxPartPathUnsupported");
        reject(test::Docx(test::Paragraph("ok"), {}, false, "word/document.xml\" TargetMode=\"External"), "DocxExternalMainPart");
        QByteArray deep; for (int i = 0; i < 257; ++i) deep += "<w:sdt>"; for (int i = 0; i < 257; ++i) deep += "</w:sdt>"; reject(test::Docx(deep), "DocxXmlDepthLimit");
        QByteArray many; for (int i = 0; i < 50001; ++i) many += "<w:p/>"; reject(test::Docx(many), "DocxParagraphLimit");
        reject(test::Docx(test::Paragraph(QString(256 * 1024 + 1, 'x'))), "DocxTextLimit");
        const auto dtd = test::StoredZip({{"_rels/.rels", "<!DOCTYPE Relationships [<!ENTITY x 'x'>]><Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'/>"}, {"[Content_Types].xml", ""}});
        reject(dtd, "DocxDtdUnsupported");
    }
    void archiveMirrorReopenBytes()
    {
        QTemporaryDir Temp; Request Input;
        Input.file1_ = Temp.filePath("source.zip"); Input.file2_ = Temp.filePath("target.zip");
        write(Input.file1_, test::StoredZip({{"a", "AAA"}, {"b", "BBB"}, {"new", "add"}}));
        write(Input.file2_, test::StoredZip({{"a", "aaa"}, {"b", "bbb"}, {"old", "end"}}));
        const auto Cancel = std::make_shared<std::atomic_bool>(false);
        const auto Initial = Execute(Input, Cancel, false); QVERIFY2(Initial.archive_, qPrintable(Initial.error_));
        auto Session = *Initial.archive_;
        QJsonArray Changes;
        for (int I = 0; I < 3; ++I) Changes.append(QJsonObject{{"side", 0}, {"ordinal", I}});
        Changes.append(QJsonObject{{"ordinal", 2}, {"remove", true}});
        const auto Rewrite = ArchiveOperation(Input, Session, {{"operation", "rewrite"}, {"target", 1}, {"changes", Changes}}, {});
        const auto Bytes = QByteArray::fromBase64(Rewrite["bytes"].toString().toLatin1());
        SaveArchiveSnapshot(Input, Session.originals_[1], Bytes, {});
        QCOMPARE(read(Input.file2_), Bytes);
        const auto Reopened = Execute(Input, Cancel, false);
        QVERIFY2(Reopened.extension_["contentsEqual"].toBool(), qPrintable(Reopened.error_));
        QCOMPARE(Reopened.extension_["entries"].toArray().size(), 3);
    }
    void nativeArchiveWorkingCopyNestedRewriteAndRevision()
    {
        try {
        QTemporaryDir dir; Request input; input.file1_ = dir.filePath("left.zip"); input.file2_ = dir.filePath("right.zip");
        const auto innerLeft = test::StoredZip({{"a.txt", "LEFT"}}), innerRight = test::StoredZip({{"a.txt", "RIGHT"}});
        const auto left = test::StoredZip({{"plain.txt", "same"}, {"inner.zip", innerLeft}}), right = test::StoredZip({{"plain.txt", "keep"}, {"inner.zip", innerRight}});
        write(input.file1_, left); write(input.file2_, right); input.archiveMembers_ = {QJsonArray{1}, QJsonArray{1}};
        const auto initial = Execute(input, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(initial.archive_, qPrintable(initial.error_)); QCOMPARE(initial.extension_["entries"].toArray().size(), 1);
        auto session = *initial.archive_;
        const auto Pair = ArchiveOperation(input, session, {{"operation", "read-pair"}, {"ordinals", QJsonArray{0, 0}}}, {})["contents"].toArray();
        QCOMPARE(Pair.size(), 2);
        QCOMPARE(QByteArray::fromBase64(Pair[0].toString().toLatin1()), QByteArray("LEFT"));
        QCOMPARE(QByteArray::fromBase64(Pair[1].toString().toLatin1()), QByteArray("RIGHT"));
        const auto One = ArchiveOperation(input, session, {{"operation", "read-pair"}, {"ordinals", QJsonArray{QJsonValue::Null, 0}}}, {})["contents"].toArray();
        QCOMPARE(One.size(), 2); QVERIFY(One[0].isNull()); QCOMPARE(One[1], Pair[1]);
        const auto rewrite = ArchiveOperation(input, session, {{"operation", "rewrite"}, {"target", 1}, {"changes", QJsonArray{QJsonObject{{"side", 0}, {"ordinal", 0}}}}}, {});
        session.working_[1] = QByteArray::fromBase64(rewrite["bytes"].toString().toLatin1()); session.members_[1] = rewrite["members"].toArray();
        const auto nested = ArchiveOperation(input, session, {}, {}); QVERIFY(nested["contentsEqual"].toBool()); QCOMPARE(read(input.file2_), right);
        session.members_ = {}; const auto outer = ArchiveOperation(input, session, {}, {}); const auto rows = outer["entries"].toArray(); QCOMPARE(rows.size(), 2);
        for (const auto& value : rows) { const auto row = value.toObject(); if (row["path"] == "plain.txt") { QCOMPARE(row["state"].toString(), QString("Changed")); const auto content = ArchiveOperation(input, session, {{"operation", "read"}, {"side", 1}, {"ordinal", row["right"].toObject()["ordinal"]}}, {}); QCOMPARE(QByteArray::fromBase64(content["bytes"].toString().toLatin1()), QByteArray("keep")); } }
        SaveArchiveSnapshot(input, session.originals_[1], session.working_[1], {}); QCOMPARE(read(input.file2_), session.working_[1]); QCOMPARE(read(input.file1_), left);
        QVERIFY_EXCEPTION_THROWN(SaveArchiveSnapshot(input, session.originals_[1], right, {}), Failure);
        write(input.file2_, test::StoredZip({{"same.txt", "a"}, {"same.txt", "b"}})); input.archiveMembers_ = {};
        const auto duplicate = Execute(input, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(duplicate.archive_, qPrintable(duplicate.error_)); auto state = *duplicate.archive_;
        QVERIFY_EXCEPTION_THROWN(ArchiveOperation(input, state, {{"operation", "rewrite"}, {"target", 1}, {"changes", QJsonArray{QJsonObject{{"side", 0}, {"ordinal", 0}}}}}, {}), Failure);
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void zipEntriesContentsAndNestedLocations()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.zip"); request.file2_ = dir.filePath("right.zip"); request.headless_ = true; request.archiveEngine_ = "zip";
        write(request.file1_, test::StoredZip({{"same", "same"}, {"changed.txt", "left"}, {"left-only", ""}, {"folder/", ""}, {QString::fromUtf8("한글.txt").toUtf8(), "unicode"}}));
        write(request.file2_, test::StoredZip({{"same", "same"}, {"changed.txt", "right"}, {"right-only", "new"}, {"folder", "file"}, {QString::fromUtf8("한글.txt").toUtf8(), "unicode"}}));
        auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QCOMPARE(result.operation_, "compare-archive"); QCOMPARE(result.extension_["engine"].toString(), "container.zip");
        const auto entries = result.extension_["entries"].toArray(); QCOMPARE(entries.size(), 6);
        QMap<QString, QJsonObject> paths; for (const auto& entry : entries) paths.insert(entry.toObject()["path"].toString(), entry.toObject());
        QCOMPARE(paths["changed.txt"]["state"].toString(), "Changed"); QCOMPARE(paths["folder"]["state"].toString(), "TypeChanged");
        QCOMPARE(paths["left-only"]["state"].toString(), "LeftOnly"); QCOMPARE(paths["right-only"]["state"].toString(), "RightOnly");
        const auto location = paths["changed.txt"]["left"].toObject()["location"].toObject();
        QCOMPARE(location["schema"].toString(), "archive.entry.v1"); QCOMPARE(location["payload"].toObject()["ordinal"].toInt(), 1);
        QCOMPARE(location["payload"].toObject()["locator"].toObject()["entryPath"].toString(), "changed.txt");
        QCOMPARE(location["resourceRevision"].toString(), "sha256:" + QString::fromLatin1(QCryptographicHash::hash(read(request.file1_), QCryptographicHash::Sha256).toHex()));
        QVERIFY(!QFileInfo::exists(dir.filePath("changed.txt"))); request.mode_ = "probe";
        result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QCOMPARE(result.exitCode_, 0); QVERIFY(!result.engineProbe_["mergeTwoAvailable"].toBool());
        QCOMPARE(result.engineProbe_["inputs"].toArray()[0].toObject()["validation"].toString(), "all-zip-entries-verified");
    }
    void nativeArchiveReviewedCliMerge()
    {
        QTemporaryDir dir; Request input; input.headless_ = true; input.mode_ = "merge"; input.file1_ = dir.filePath("left.zip"); input.file2_ = dir.filePath("right.zip"); input.output_ = dir.filePath("output.zip"); input.decisions_ = dir.filePath("choices.json");
        const auto left = test::StoredZip({{"a", "LEFT"}, {"added", "new"}}), right = test::StoredZip({{"a", "RIGHT"}, {"keep", "keep"}, {"remove", "gone"}}); write(input.file1_, left); write(input.file2_, right);
        QJsonObject plan{{"kind", "HyperCompareArchiveMerge"}, {"schemaVersion", 1}, {"target", 1}};
        plan["inputSha256"] = QJsonArray{QString::fromLatin1(QCryptographicHash::hash(left, QCryptographicHash::Sha256).toHex()), QString::fromLatin1(QCryptographicHash::hash(right, QCryptographicHash::Sha256).toHex())};
        plan["changes"] = QJsonArray{QJsonObject{{"side", 0}, {"ordinal", 0}}, QJsonObject{{"side", 0}, {"ordinal", 1}}, QJsonObject{{"remove", true}, {"ordinal", 2}}};
        write(input.decisions_, QJsonDocument(plan).toJson()); auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto preview = Execute(input, canceled, false); QCOMPARE(preview.completion_, QString("Complete")); QCOMPARE(preview.commit_, QString("NotRequested")); QVERIFY(!QFileInfo::exists(input.output_));
        const auto saved = Execute(input, canceled, true); QVERIFY2(saved.error_.isEmpty(), qPrintable(saved.error_)); QCOMPARE(saved.commit_, QString("Committed")); QVERIFY(QFileInfo::exists(input.output_)); QCOMPARE(read(input.file1_), left); QCOMPARE(read(input.file2_), right);
        auto comparisonInput = input; comparisonInput.mode_ = "compare"; comparisonInput.file1_ = input.output_; comparisonInput.file2_ = input.output_; comparisonInput.output_.clear(); comparisonInput.decisions_.clear();
        const auto verified = Execute(comparisonInput, canceled, false); QVERIFY2(verified.archive_, qPrintable(verified.error_)); QSet<QString> names; for (const auto& value : verified.extension_["entries"].toArray()) names.insert(value.toObject()["path"].toString()); QCOMPARE(names, QSet<QString>({"a", "added", "keep"}));
        plan["inputSha256"] = QJsonArray{"changed", "changed"}; write(input.decisions_, QJsonDocument(plan).toJson()); input.output_ = dir.filePath("rejected.zip"); QCOMPARE(Execute(input, canceled, true).error_, QString("ArchiveMergePlanInputChanged")); QVERIFY(!QFileInfo::exists(input.output_));
    }
    void zipRejectionsAndContentIntegrity()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.zip"); request.file2_ = dir.filePath("right.zip"); request.headless_ = true; request.archiveEngine_ = "zip";
        const auto good = test::StoredZip({{"a", "hello"}}); write(request.file1_, good); auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto rejected = [&](const QByteArray& Bytes) { write(request.file2_, Bytes); return Execute(request, cancel, true).error_; };
        QCOMPARE(rejected(test::StoredZip({{"../escape.txt", "x"}})), "ZipUnsafePath");
        QCOMPARE(rejected(test::StoredZip({{"a", "x"}, {"a", "y"}})), "ZipDuplicateNameUnsupported");
        QCOMPARE(rejected(test::StoredZip({{"a", "x", 0x801}})), "EncryptedZipUnsupported");
        QCOMPARE(rejected(test::StoredZip({{"link", "target", 0x800, 0120000u << 16}})), "ZipSpecialEntryUnsupported");
        QCOMPARE(rejected(test::StoredZip({{QString::fromUtf8("한글").toUtf8(), "x", 0}})), "ZipNameEncodingUnsupported");
        auto corrupt = good; corrupt[31] = 'X'; QCOMPARE(rejected(corrupt), "ZipContentInvalid");
        corrupt = good; corrupt.chop(10); QCOMPARE(rejected(corrupt), "InvalidZip");
        auto large = good; const auto central = large.indexOf(QByteArray::fromHex("504b0102"));
        qToLittleEndian<quint16>(8, large.data() + 8); qToLittleEndian<quint16>(8, large.data() + central + 10);
        qToLittleEndian<quint32>(16 * 1024 * 1024 + 1, large.data() + 22); qToLittleEndian<quint32>(16 * 1024 * 1024 + 1, large.data() + central + 24);
        QCOMPARE(rejected(large), "ArchiveExpandedLimit");
        QVERIFY(!QFileInfo::exists(dir.filePath("escape.txt")));
    }
    void zipPackagingDifferencesAndConsole()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.zip"); request.file2_ = dir.filePath("right.zip"); request.headless_ = true; request.archiveEngine_ = "zip";
        write(request.file1_, test::StoredZip({{"a", "a"}, {"B", "b"}})); write(request.file2_, test::StoredZip({{"B", "b"}, {"a", "a"}}, "comment"));
        const auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QVERIFY(result.extension_["contentsEqual"].toBool()); QVERIFY(!result.extension_["rawEqual"].toBool()); QCOMPARE(result.exitCode_, 1);
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", request.file1_, "-file2", request.file2_, "-format", "json"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 1); QCOMPARE(QJsonDocument::fromJson(process.readAllStandardOutput()).object()["extension"].toObject()["payloadSchema"].toString(), "archive.entries.v1");
        write(request.file1_, test::StoredZip({})); write(request.file2_, test::StoredZip({})); QCOMPARE(Execute(request, std::make_shared<std::atomic_bool>(false), false).exitCode_, 0);
    }
    void zipDeflateAndEntryBudget()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("compressed.zip"); request.file2_ = dir.filePath("stored.zip"); request.headless_ = true; request.archiveEngine_ = "zip";
        const auto compressed = QByteArray::fromBase64("UEsDBBQAAAAIAENuV11aGkI8IAAAAEAGAAAOAAAAY29tcHJlc3NlZC50eHRLzs8tKEotLk5N0U1JLEnkSh7lj/JH+aP8Uf4onwg+AFBLAQIUABQAAAAIAENuV11aGkI8IAAAAEAGAAAOAAAAAAAAAAAAAACAAQAAAABjb21wcmVzc2VkLnR4dFBLBQYAAAAAAQABADwAAABMAAAAAAA=");
        write(request.file1_, compressed); write(request.file2_, test::StoredZip({{"compressed.txt", QByteArray("compressed-data\n").repeated(100)}}));
        auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QVERIFY(result.extension_["contentsEqual"].toBool()); QCOMPARE(result.extension_["entries"].toArray()[0].toObject()["state"].toString(), "Equal");
        QVector<test::ZipEntry> many; for (int i = 0; i < 10001; ++i) many.append({QByteArray::number(i), ""});
        write(request.file2_, test::StoredZip(many)); result = Execute(request, std::make_shared<std::atomic_bool>(false), false); QCOMPARE(result.error_, "ArchiveEntryLimit");
    }
    void pngPixelsMetadataAndLocations()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.png"); request.file2_ = dir.filePath("right.png"); request.headless_ = true;
        QImage a(20, 12, QImage::Format_RGBA8888); a.fill(QColor(10, 20, 30, 85)); auto b = a.copy(); b.setPixelColor(5, 3, QColor(44, 55, 66, 85));
        write(request.file1_, png(a)); write(request.file2_, png(b)); const auto canceled = std::make_shared<std::atomic_bool>(false);
        auto result = Execute(request, canceled, false); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.exitCode_, 1);
        QCOMPARE(result.operation_, "compare-image"); const auto pair = result.extension_["pairs"].toArray()[0].toObject();
        QCOMPARE(pair["differentPixels"].toInteger(), 1); QCOMPARE(pair["bounds"].toObject(), (QJsonObject{{"x", 5}, {"y", 3}, {"width", 1}, {"height", 1}}));
        QCOMPARE(pair["locations"].toArray()[0].toObject()["schema"].toString(), "image.rect.v1");
        QVERIFY(!result.extension_["documents"].toArray()[0].toObject().contains("rgba"));
        b = a; b.setText("Comment", "metadata changed"); write(request.file2_, png(b)); result = Execute(request, canceled, false);
        QCOMPARE(result.exitCode_, 1); QVERIFY(result.extension_["pairs"].toArray()[0].toObject()["pixelEqual"].toBool());
        write(request.file2_, read(request.file1_)); result = Execute(request, canceled, false); QCOMPARE(result.exitCode_, 0);
        request.mode_ = "probe"; result = Execute(request, canceled, false); QCOMPARE(result.exitCode_, 0);
        QCOMPARE(result.engineProbe_["inputs"].toArray()[0].toObject()["validation"].toString(), "full-png-decode"); QVERIFY(!result.engineProbe_["mergeTwoAvailable"].toBool());
        request.mode_ = "merge"; request.output_ = dir.filePath("output.png"); result = Execute(request, canceled, true);
        QCOMPARE(result.error_, "ExtensionMergeUnsupported"); QVERIFY(!QFileInfo::exists(request.output_));
    }
    void pngAlphaDimensionsAndRejections()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("a.png"); request.file2_ = dir.filePath("b.png"); request.headless_ = true;
        QImage a(10, 20, QImage::Format_RGBA8888); a.fill(QColor(10, 20, 30, 0)); QImage b(20, 12, QImage::Format_RGBA8888); b.fill(QColor(10, 20, 30, 0));
        write(request.file1_, png(a)); write(request.file2_, png(b)); auto canceled = std::make_shared<std::atomic_bool>(false);
        auto result = Execute(request, canceled, false); QCOMPARE(result.extension_["pairs"].toArray()[0].toObject()["differentPixels"].toInteger(), 200);
        const auto locations = result.extension_["pairs"].toArray()[0].toObject()["locations"].toArray();
        QCOMPARE(locations[0].toObject()["payload"].toObject()["width"].toInt(), 10);
        QCOMPARE(locations[1].toObject()["payload"].toObject()["height"].toInt(), 12);
        b = a.copy(); b.setPixelColor(0, 0, QColor(99, 20, 30, 0)); write(request.file2_, png(b)); result = Execute(request, canceled, false);
        QCOMPARE(result.extension_["pairs"].toArray()[0].toObject()["differentPixels"].toInteger(), 1);
        auto invalid = png(a); qToBigEndian<quint32>(8193, invalid.data() + 16); write(request.file2_, invalid); result = Execute(request, canceled, false); QCOMPARE(result.error_, "ImagePixelLimit");
        invalid = png(a); invalid[24] = char(16); write(request.file2_, invalid); result = Execute(request, canceled, false); QCOMPARE(result.error_, "Png16BitUnsupported");
        invalid = png(a); invalid.insert(invalid.size() - 12, QByteArray::fromHex("000000086163544c000000010000000000000000"));
        write(request.file2_, invalid); result = Execute(request, canceled, false); QCOMPARE(result.error_, "AnimatedPngUnsupported");
        invalid = png(a); invalid.chop(5); write(request.file2_, invalid); result = Execute(request, canceled, false); QCOMPARE(result.error_, "TruncatedOrTrailingPng");
        request.file3_ = request.file1_; result = Execute(request, canceled, false); QCOMPARE(result.error_, "ExtensionThreeUnsupported");
    }
    void pngMaximumRasterAndConsole()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("a.png"); request.file2_ = dir.filePath("b.png");
        QImage image(2048, 2048, QImage::Format_RGBA8888); image.fill(QColor(20, 40, 60, 128)); write(request.file1_, png(image)); write(request.file2_, read(request.file1_));
        QElapsedTimer timer; timer.start(); const auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.exitCode_, 0);
        const auto document = result.extension_["documents"].toArray()[0].toObject();
        QCOMPARE(QByteArray::fromBase64(document["rgba"].toString().toLatin1()).size(), 2048 * 2048 * 4);
        qInfo("PNG two 2048x2048 full raster response: %lld ms", timer.elapsed());
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", request.file1_, "-file2", request.file2_, "-format", "json"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        const auto report = QJsonDocument::fromJson(process.readAllStandardOutput()).object(); QCOMPARE(report["extension"].toObject()["payloadSchema"].toString(), "image.rgba.v1");
        QVERIFY(!report["extension"].toObject()["documents"].toArray()[0].toObject().contains("rgba"));
    }
    void viewerCodecsAndMixedImageComparison()
    {
        QVERIFY(!IsImageComparisonFormat("pdf"));
        for (const auto& extension : QImageReader::supportedImageFormats())
            if (extension != "pdf") QVERIFY2(IsImageComparisonFormat(QString::fromLatin1(extension)), extension.constData());
        QTemporaryDir dir;
        Request request;
        auto cancel = std::make_shared<std::atomic_bool>(false);
        QImage image(40, 24, QImage::Format_RGB32); image.fill(Qt::white);
        request.file1_ = dir.filePath("left.png"); write(request.file1_, png(image));
        for (const auto& item : {std::pair{"jpg", "jpeg"}, {"bmp", "bmp"}, {"tif", "tiff"}, {"webp", "webp"}, {"ppm", "ppm"}}) {
            QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
            QVERIFY2(image.save(&buffer, item.second), item.first);
            request.file2_ = dir.filePath("right." + QString::fromLatin1(item.first));
            write(request.file2_, bytes);
            request.preview_ = std::make_shared<ComparisonPreviewChannel>();
            const auto result = Execute(request, cancel, false);
            QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
            QCOMPARE(result.operation_, "compare-image");
            QCOMPARE(result.extension_["engine"], "image.qt");
            const auto document = result.extension_["documents"].toArray()[1].toObject();
            QCOMPARE(document["width"].toInt(), 40);
            QCOMPARE(document["height"].toInt(), 24);
            QCOMPARE(document["frameScope"], "first-or-primary");
            if (QByteArrayView(item.first) == "bmp")
                QVERIFY(result.extension_["pairs"].toArray()[0].toObject()["pixelEqual"].toBool());
            auto preview = request.preview_->Take();
            QVERIFY(preview && preview->kind_ == ComparisonPreview::Kind::Image && preview->compared_[0] == 24);
            QVERIFY(!preview->images_[1].isEmpty());
        }
        request.mode_ = "probe";
        const auto probe = Execute(request, cancel, false);
        QVERIFY(probe.engineProbe_["compareAvailable"].toBool());
        QCOMPARE(probe.engineProbe_["engine"].toObject()["id"], "image.qt");
        request.mode_ = "auto";
        request.file2_ = dir.filePath("source.svg");
        write(request.file2_, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"24\"><text x=\"1\" y=\"18\">image</text></svg>");
        const auto svg = Execute(request, cancel, false);
        QVERIFY2(svg.error_.isEmpty(), qPrintable(svg.error_));
        QCOMPARE(svg.extension_["documents"].toArray()[1].toObject()["format"], "svg");
        request.file2_ = dir.filePath("first.gif");
        write(request.file2_, QByteArray::fromBase64("R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7"));
        const auto gif = Execute(request, cancel, false);
        QVERIFY2(gif.error_.isEmpty(), qPrintable(gif.error_));
        QCOMPARE(gif.extension_["documents"].toArray()[1].toObject()["width"].toInt(), 1);
        request.file2_ = dir.filePath("source.tga");
        write(request.file2_, QByteArray::fromHex(
            "0000020000000000000000000200010018200000ff00ff00000000000000000054525545564953494f4e2d5846494c452e00"));
        const auto tga = Execute(request, cancel, false);
        QVERIFY2(tga.error_.isEmpty(), qPrintable(tga.error_));
        QCOMPARE(tga.extension_["documents"].toArray()[1].toObject()["format"], "tga");
        request.file2_ = dir.filePath("invalid.jpg"); write(request.file2_, "invalid JPEG");
        QCOMPARE(Execute(request, cancel, false).error_, "ImageDecodeFailed");
    }
    void largeImageUsesOriginalPixelCoordinates()
    {
        QTemporaryDir dir;
        Request request; request.file1_ = dir.filePath("left.ppm"); request.file2_ = dir.filePath("right.ppm");
        constexpr int width = 2300, height = 2000;
        QByteArray source("P6\n2300 2000\n255\n");
        source.append(QByteArray(width * height * 3, '\0'));
        write(request.file1_, source); source.back() = char(255); write(request.file2_, source);
        const auto result = Execute(request, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        const auto pair = result.extension_["pairs"].toArray()[0].toObject();
        QCOMPARE(pair["differentPixels"].toInt(), 1);
        QCOMPARE(pair["bounds"].toObject(), (QJsonObject{{"x", width - 1}, {"y", height - 1}, {"width", 1}, {"height", 1}}));
        const auto document = result.extension_["documents"].toArray()[0].toObject();
        QCOMPARE(document["width"].toInt(), width); QCOMPARE(document["height"].toInt(), height);
        QCOMPARE(document["rasterWidth"].toInt(), 2048);
        QVERIFY(document["rasterHeight"].toInt() < height);
    }
    void comparisonReportStorageAndCoverage()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        write(r.file1_, "left secret"); write(r.file2_, "right secret"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        auto session = Execute(r, cancel, false); QCOMPARE(session.completion_, QString("Complete")); const auto path = dir.filePath("report.json");
        const auto receipt = SaveComparisonReport(path, r, session, {{"scope", "loaded-snapshots"}}, false, {});
        QVERIFY(receipt.warnings_.isEmpty()); QVERIFY(receipt.recovery_.isEmpty()); const auto original = read(path);
        QVERIFY(!original.contains("left secret")); QVERIFY(!original.contains("right secret"));
        QCOMPARE(QJsonDocument::fromJson(original).object()["reportKind"].toString(), QString("gui-comparison-snapshot"));
        QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(path, r, session, {}, false, {}), Failure); QCOMPARE(read(path), original);
        SaveComparisonReport(path, r, session, {{"updated", true}}, true, {});
        QVERIFY(QJsonDocument::fromJson(read(path)).object()["viewState"].toObject()["updated"].toBool());
        QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(r.file1_, r, session, {}, true, {}), Failure); QCOMPARE(read(r.file1_), QByteArray("left secret"));
        const auto alias = dir.filePath("alias.json"); QVERIFY(CreateHardLinkW(reinterpret_cast<const wchar_t*>(alias.utf16()), reinterpret_cast<const wchar_t*>(r.file1_.utf16()), nullptr));
        QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(alias, r, session, {}, true, {}), Failure); QCOMPARE(read(alias), QByteArray("left secret"));
        auto protectedRequest = r; protectedRequest.protectedInputs_.append(path);
        QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(path, protectedRequest, session, {}, true, {}), Failure);
        Budget stopped; std::atomic_bool canceled{true}; stopped.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(dir.filePath("canceled.json"), r, session, {}, false, stopped), Failure);
        QVERIFY(!QFileInfo::exists(dir.filePath("canceled.json")));
        session.extension_ = {{"payloadSchema", "image.rgba.v1"}, {"documents", QJsonArray{QJsonObject{{"rgba", "secret-raster"}, {"width", 1}}}}};
        SaveComparisonReport(path, r, session, {}, true, {}); QVERIFY(!read(path).contains("secret-raster"));
        r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_));
        session = Execute(r, cancel, false); QVERIFY_EXCEPTION_THROWN(SaveComparisonReport(r.file1_ + "/report.json", r, session, {}, false, {}), Failure);
        QVERIFY(!QFileInfo::exists(r.file1_ + "/report.json"));
    }
    void boundedSearchWorker()
    {
        const auto raw = QString("가 123\n나 456\n").toUtf8();
        QJsonObject input{{"text", QString::fromLatin1(raw.toBase64())}, {"query", "\\d+"}, {"regex", true}};
        auto result = RunWorker("search.text", input, {}); QCOMPARE(result["status"].toString(), QString("Complete"));
        QCOMPARE(result["matches"].toArray().size(), 2); QCOMPARE(result["matches"].toArray()[0].toObject()["begin"].toInt(), 4);
        input["query"] = "["; QCOMPARE(RunWorker("search.text", input, {})["reason"].toString(), QString("InvalidSearchExpression"));
        input["query"] = "^"; result = RunWorker("search.text", input, {}); QVERIFY(result["matches"].toArray().size() >= 2);
        input["text"] = QString::fromLatin1(QByteArray(10000, 'x').toBase64()); input["query"] = "x"; input["all"] = false; input["cursor"] = 9000;
        result = RunWorker("search.text", input, {}); QVERIFY(result["matches"].toArray().contains(QJsonObject{{"begin", 9000}, {"end", 9001}}));
        WorkerPolicy shortPolicy; shortPolicy.timeoutMs_ = 1;
        QCOMPARE(RunWorker("search.text", input, {}, shortPolicy)["status"].toString(), QString("Unavailable"));
    }
    void analysisMemoryAdmission()
    {
        constexpr std::uint64_t mib = 1024 * 1024;
        auto pool = std::make_shared<ControllerMemory>([] { return 100 * mib; });
        auto scope = pool->Enter(256 * mib);
        Budget limits; limits.memoryReserve_ = [pool](std::uint64_t Bytes) { return pool->ReserveController(Bytes); };
        auto occupied = pool->ReserveController(156 * mib);
        QVERIFY_EXCEPTION_THROWN(Diff("a\nb\n", "a\nc\n", limits), Failure);
        QVERIFY_EXCEPTION_THROWN(MultiAlignmentMap::Build({"a\nb\n", "a\nc\n", "a\nd\n"}, limits), Failure);
        // Equal input does not allocate a diff workspace, even with no free budget.
        QVERIFY(Diff("same\n", "same\n", limits).empty());
        QCOMPARE(pool->Reserved(), 156 * mib);
        occupied.reset();
        const auto edits = Diff("a\nb\n", "a\nc\n", limits); QCOMPARE(edits.size(), std::size_t(1));
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
        limits.steps_ = 0;
        QVERIFY_EXCEPTION_THROWN(Diff("a\nb\n", "a\nc\n", limits), Failure);
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
        limits.steps_ = 50'000'000;
        int calls = 0;
        limits.memoryReserve_ = [&](std::uint64_t Bytes) -> std::shared_ptr<void> {
            if (++calls == 5) throw Failure("ControllerMemoryLimit");
            return pool->ReserveController(Bytes);
        };
        // Both diffs succeed; the merge-result allocation is rejected independently.
        QVERIFY_EXCEPTION_THROWN(Merge("a\n", "b\n", "c\n", limits), Failure);
        QCOMPARE(calls, 5); QCOMPARE(pool->Reserved(), std::uint64_t(0));
        limits.memoryReserve_ = [pool](std::uint64_t Bytes) { return pool->ReserveController(Bytes); };
        std::string left, right;
        for (int i = 0; i < 20000; ++i) { left += "left" + std::to_string(i) + "\n"; right += "right" + std::to_string(i) + "\n"; }
        std::vector<std::future<bool>> jobs;
        for (int i = 0; i < 4; ++i) jobs.push_back(std::async(std::launch::async, [&] {
            try { return Apply(left, Diff(left, right, limits)) == right; }
            catch (const Failure& error) { return error.code_ == "ControllerMemoryLimit"; }
        }));
        for (auto& job : jobs) QVERIFY(job.get());
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
    }
    void controllerMemoryAdmission()
    {
        constexpr std::uint64_t mib = 1024 * 1024;
        std::atomic<std::uint64_t> measured{100 * mib};
        auto pool = std::make_shared<ControllerMemory>([&] { return measured.load(); });
        auto scope = pool->Enter(1024 * mib);
        auto first = pool->TryWorker(512 * mib, 64 * mib, 64 * mib); QCOMPARE(first.bytes_, 512 * mib);
        auto second = pool->TryWorker(512 * mib, 64 * mib, 64 * mib); QCOMPARE(second.bytes_, 284 * mib);
        QVERIFY(!pool->TryWorker(512 * mib, 64 * mib, 64 * mib).lease_);
        QCOMPARE(pool->Reserved(), 924 * mib);
        measured = 120 * mib; QVERIFY(!pool->TryWorker(128 * mib, 64 * mib, 32 * mib).lease_); pool->Check();
        measured = 100 * mib;
        QVERIFY_EXCEPTION_THROWN(pool->Enter(256 * mib), Failure); pool->Check();
        second = {}; first = {}; QCOMPARE(pool->Reserved(), std::uint64_t(0));
        auto smaller = pool->Enter(256 * mib);
        auto adjusted = pool->TryWorker(512 * mib, 64 * mib, 64 * mib); QCOMPARE(adjusted.bytes_, 92 * mib);
        adjusted = {}; smaller.reset();
        measured = 1025 * mib; QVERIFY_EXCEPTION_THROWN(pool->TryWorker(256 * mib, 64 * mib, 64 * mib), Failure);
        measured = 100 * mib;
        // Concurrent reservations cannot each spend the same available bytes.
        constexpr int workers = 16;
        std::latch entered(workers), release(1);
        std::atomic_int admitted{0}, failures{0};
        std::vector<std::jthread> threads;
        for (int i = 0; i < workers; ++i) {
            threads.emplace_back([&] {
                try {
                    auto reservation = pool->TryWorker(128 * mib, 128 * mib, 32 * mib);
                    if (reservation.lease_) ++admitted;
                    entered.count_down();
                    release.wait();
                } catch (const Failure&) {
                    ++failures;
                    entered.count_down();
                }
            });
        }
        entered.wait();
        const auto reserved = pool->Reserved();
        release.count_down();
        threads.clear();
        QCOMPARE(failures.load(), 0);
        QCOMPARE(admitted.load(), 5); QCOMPARE(reserved, 800 * mib); QCOMPARE(pool->Reserved(), std::uint64_t(0));
        scope.reset(); QVERIFY_EXCEPTION_THROWN(pool->Enter(255 * mib), Failure);
    }
    void controllerReservationsAndStreamingReport()
    {
        constexpr std::uint64_t mib = 1024 * 1024; std::uint64_t measured = 100 * mib;
        auto pool = std::make_shared<ControllerMemory>([&] { return measured; }); auto scope = pool->Enter(256 * mib);
        auto first = pool->ReserveController(100 * mib); QCOMPARE(pool->Reserved(), 100 * mib);
        QVERIFY_EXCEPTION_THROWN(pool->ReserveController(57 * mib), Failure);
        QVERIFY(!pool->TryWorker(64 * mib, 64 * mib, 0).lease_);
        measured = 200 * mib; pool->Check(); first.reset(); QCOMPARE(pool->Reserved(), std::uint64_t(0));
        { auto last = pool->ReserveController(56 * mib); QVERIFY_EXCEPTION_THROWN(pool->ReserveController(1), Failure); }
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
        QTemporaryDir dir; Request request; request.format_ = "json"; request.report_ = dir.filePath("report.json");
        Result result; result.operation_ = "directory2"; result.completion_ = "Complete"; result.exitCode_ = 0;
        for (int i = 0; i < 20000; ++i) result.entries_.append(QJsonObject{{"path", QString("한글/quote\"%1.txt").arg(i)}, {"status", "Equivalent"}});
        QCOMPARE(WriteReport(request, result), 0);
        QCOMPARE(QJsonDocument::fromJson(read(request.report_)).object(), result.Json());
        QCOMPARE(result.Json(false, false)["entries"].toArray().size(), 0);
        SaveComparisonReport(dir.filePath("gui.json"), request, result, {{"scope", "test"}}, false, {});
        const auto gui = QJsonDocument::fromJson(read(dir.filePath("gui.json"))).object();
        QCOMPARE(gui["entries"], result.Json()["entries"]); QCOMPARE(gui["viewState"].toObject()["scope"].toString(), QString("test"));
    }
    void controllerMemoryCliAndRequest()
    {
        for (const auto& value : {"255", "2049", "0", "-1", "256.5", "bad"})
            QVERIFY(!Parse({"hc", "-file1", "a", "-file2", "b", "-memory-mib", value}, true).error_.isEmpty());
        auto parsed = Parse({"hc", "-file1", "a", "-file2", "b", "-memory-mib", "256"}, true);
        QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.memoryMiB_, 256);
        QTemporaryDir dir; const auto path = dir.filePath("request.json");
        write(dir.filePath("a.cpp"), "int f(){return 1;}\n"); write(dir.filePath("b.cpp"), "int f(){return 2;}\n");
        QJsonObject json{{"schemaVersion", 1}, {"mode", "compare"},
            {"inputs", QJsonObject{{"left", QJsonObject{{"path", "a.cpp"}}}, {"right", QJsonObject{{"path", "b.cpp"}}}}},
            {"limits", QJsonObject{{"memoryMiB", 512}}}};
        write(path, QJsonDocument(json).toJson()); parsed = Parse({"hc", "-request", path}, true);
        QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.memoryMiB_, 512);
        parsed = Parse({"hc", "-request", path, "-memory-mib", "256"}, true); QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.memoryMiB_, 256);
        QProcess cli; cli.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-request", path, "-memory-mib", "256", "-format", "json"});
        QVERIFY(cli.waitForFinished(10000)); QCOMPARE(cli.exitCode(), 1);
        const auto report = QJsonDocument::fromJson(cli.readAllStandardOutput()).object(); QCOMPARE(report["completion"].toString(), "Complete");
        for (const auto& value : {QJsonValue(255), QJsonValue(2049), QJsonValue(256.5), QJsonValue("512")})
        { json["limits"] = QJsonObject{{"memoryMiB", value}}; write(path, QJsonDocument(json).toJson()); QVERIFY(!Parse({"hc", "-request", path}, true).error_.isEmpty()); }
        Budget limits; ConfigureMemoryBudget(limits, 1024);
        const auto before = ProcessControllerMemory()->Reserved();
        const auto response = RunWorker("source.tree-sitter", {{"language", "cpp"}, {"source", QString::fromLatin1(QByteArray("int f(){}").toBase64())}}, limits);
        QCOMPARE(response["status"].toString(), "Complete"); QVERIFY(response["workerMemoryLimitBytes"].toDouble() >= 64 * 1024 * 1024);
        QCOMPARE(ProcessControllerMemory()->Reserved(), before);
        Budget checked; checked.memoryCheck_ = [] { throw Failure("ControllerMemoryLimit"); };
        QVERIFY_EXCEPTION_THROWN(Diff("left", "right", checked), Failure);
        QCOMPARE(RunWorker("source.tree-sitter", {}, checked)["reason"].toString(), "ControllerMemoryLimit");
    }
    void workerSharedCapacityAndAbandonedLease()
    {
        struct Handles { HANDLE values_[2]{}; ~Handles() { for (auto value : values_) if (value) CloseHandle(value); } } handles;
        const auto owner = QString::fromLatin1(QCryptographicHash::hash(QDir::homePath().toUtf8(), QCryptographicHash::Sha256).toHex());
        for (int i = 0; i < 2; ++i)
        { const auto name = QString("Local\\HyperCompare.Worker.%1.%2").arg(owner).arg(i); handles.values_[i] = CreateMutexW(nullptr, FALSE, reinterpret_cast<const wchar_t*>(name.utf16())); QVERIFY(handles.values_[i]); }
        std::promise<DWORD> acquired; auto ready = acquired.get_future(); std::promise<void> release; auto released = release.get_future();
        std::thread holder([&] { const auto wait = WaitForMultipleObjects(2, handles.values_, TRUE, 3000); acquired.set_value(wait); released.wait(); });
        struct Join { std::promise<void>& release_; std::thread& thread_; ~Join() { if (thread_.joinable()) { release_.set_value(); thread_.join(); } } } join{release, holder};
        const auto held = ready.get(); QVERIFY(held == WAIT_OBJECT_0 || (held >= WAIT_ABANDONED_0 && held < WAIT_ABANDONED_0 + 2));
        Budget budget; budget.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
        QCOMPARE(RunWorker("source.tree-sitter", {{"language", "cpp"}, {"source", ""}}, budget)["reason"].toString(), "TimeLimit");
        release.set_value(); holder.join(); // Deliberately exit without ReleaseMutex: both slots become abandoned.
        QCOMPARE(RunWorker("source.tree-sitter", {{"language", "cpp"}, {"source", ""}}, Budget{})["status"].toString(), "Complete");
    }
    void workerProtocolAndPolicyBounds()
    {
        const QJsonObject payload{{"language", "cpp"}, {"source", QString::fromLatin1(QByteArray("int f(){}").toBase64())}};
        const auto response = RunWorker("source.tree-sitter", payload, Budget{});
        QCOMPARE(response["status"].toString(), "Complete"); QCOMPARE(response["engine"].toString(), "source.tree-sitter");
        QCOMPARE(response["digest"].toString(), QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(payload).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex()));
        QCOMPARE(RunWorker("unknown", payload, Budget{})["reason"].toString(), "WorkerEngineUnsupported");
        QCOMPARE(RunWorker("source.tree-sitter", {{"language", "cpp"}, {"source", "%%%"}}, Budget{})["reason"].toString(), "InvalidInputEncoding");
        WorkerPolicy policy; policy.requestBytes_ = 1;
        QCOMPARE(RunWorker("source.tree-sitter", payload, Budget{}, policy)["reason"].toString(), "WorkerInputLimit");
        policy = {}; policy.responseBytes_ = 1;
        QCOMPARE(RunWorker("source.tree-sitter", payload, Budget{}, policy)["reason"].toString(), "WorkerOutputLimit");
        policy = {}; policy.memoryBytes_ = 1024ull * 1024 * 1024;
        QCOMPARE(RunWorker("source.tree-sitter", payload, Budget{}, policy)["reason"].toString(), "WorkerPolicy");
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-internal-worker"}); QVERIFY(process.waitForStarted());
        const QJsonObject altered{{"schema", 1}, {"nonce", QString(36, 'a')}, {"engine", "source.tree-sitter"}, {"digest", QString(64, '0')}, {"request", payload}};
        process.write(QJsonDocument(altered).toJson(QJsonDocument::Compact)); process.closeWriteChannel(); QVERIFY(process.waitForFinished()); QCOMPARE(process.exitCode(), 2);
    }
    void engineRegistryContractsAndSignatures()
    {
        QSet<QString> ids;
        for (const auto& engine : RegisteredEngines())
        {
            QVERIFY(!ids.contains(engine.id_)); ids.insert(engine.id_); QVERIFY(!engine.version_.isEmpty()); QVERIFY(!engine.locationSchema_.isEmpty());
            if (engine.mergeTwo_ || engine.mergeBase_) QVERIFY(!engine.writer_.isEmpty());
        }
        QCOMPARE(FindComparisonEngine("text")->id_, "text.myers"); QCOMPARE(FindComparisonEngine("png")->id_, "image.png");
        QCOMPARE(DetectResourceFormat("fake.png", "plain text"), "text");
        QCOMPARE(DetectResourceFormat("fake.txt", QByteArray::fromHex("89504e470d0a1a0a")), "png");
        QCOMPARE(DetectResourceFormat("a.DOCX", QByteArray::fromHex("504b0304")), "docx");
        QCOMPARE(DetectResourceFormat("a.zip", QByteArray::fromHex("504b0506")), "zip");
        QCOMPARE(DetectResourceFormat("a.txt", QByteArray::fromHex("610062")), "binary");
        QCOMPARE(DetectResourceFormat("a.txt", QByteArray::fromHex("fffe6100")), "text");
        QCOMPARE(Capabilities()["engineRegistry"].toObject()["schemaVersion"].toInt(), 1);
    }
    void engineProbeInputsAndLimits()
    {
        QTemporaryDir dir; Request request; request.mode_ = "probe"; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        write(request.file1_, "hello\n"); write(request.file2_, "world\n"); auto cancel = std::make_shared<std::atomic_bool>(false);
        auto result = Execute(request, cancel, true); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.operation_, "probe");
        QVERIFY(result.inputs_.isEmpty()); QVERIFY(!result.engineProbe_["outputValidated"].toBool());
        QCOMPARE(result.engineProbe_["inputs"].toArray()[0].toObject()["validation"].toString(), "full-text-decode");
        QVERIFY(result.engineProbe_["mergeTwoAvailable"].toBool()); QCOMPARE(result.commit_, "NotRequested");
        write(request.file2_, QByteArray::fromHex("89504e470d0a1a0a")); result = Execute(request, cancel, false);
        QCOMPARE(result.exitCode_, 2); QCOMPARE(result.completion_, "Complete"); QCOMPARE(result.outcome_, "Unsupported");
        QCOMPARE(result.engineProbe_["inputs"].toArray()[1].toObject()["reason"].toString(), "InvalidPng");
        write(request.file2_, QByteArray::fromHex("ff")); result = Execute(request, cancel, false); QCOMPARE(result.exitCode_, 2);
        write(request.file1_, QByteArray::fromHex("6100")); write(request.file2_, QByteArray::fromHex("6200")); request.encoding_ = "UTF-16LE";
        result = Execute(request, cancel, false); QCOMPARE(result.exitCode_, 0);
        request.encoding_.clear(); write(request.file2_, QByteArray(16 * 1024 * 1024 + 1, 'a')); result = Execute(request, cancel, false);
        QVERIFY(result.engineProbe_["inputs"].toArray()[1].toObject()["pagedText"].toBool());
        QVERIFY(!result.engineProbe_["pagedEditAndMergeTwo"].toBool()); // Left still contains binary NUL.
        write(request.file1_, "text\n"); result = Execute(request, cancel, false);
        QVERIFY(result.engineProbe_["pagedEditAndMergeTwo"].toBool());
    }
    void engineProbeDirectoryModesAndConsole_data()
    {
        QTest::addColumn<QString>("ThirdRole");
        QTest::newRow("two-folders") << QString{};
        QTest::newRow("independent-three-folders") << QString("file3");
        QTest::newRow("base-three-folders") << QString("base");
    }
    void engineProbeDirectoryModesAndConsole()
    {
        QFETCH(QString, ThirdRole);
        QTemporaryDir dir; Request request; request.mode_ = "probe"; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        const auto third = dir.filePath("third");
        QVERIFY(QDir().mkpath(request.file1_)); QVERIFY(QDir().mkpath(request.file2_)); QVERIFY(QDir().mkpath(third));
        write(request.file1_ + "/file.txt", "left\n"); write(request.file2_ + "/file.txt", "right\n"); write(third + "/file.txt", "third\n");
        if (ThirdRole == "file3") request.file3_ = third;
        if (ThirdRole == "base") request.base_ = third;
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto result = Execute(request, canceled, false);
        QCOMPARE(result.exitCode_, 0); QVERIFY(result.error_.isEmpty());
        const auto& probe = result.engineProbe_;
        QVERIFY(probe["available"].toBool()); QVERIFY(probe["compareAvailable"].toBool()); QVERIFY(probe["reason"].toString().isEmpty());
        QCOMPARE(probe["mergeTwoAvailable"].toBool(), ThirdRole.isEmpty());
        QCOMPARE(probe["mergeBaseAvailable"].toBool(), ThirdRole == "base");
        QVERIFY(!probe["outputValidated"].toBool()); QVERIFY(result.inputs_.isEmpty()); QCOMPARE(result.commit_, "NotRequested");
        QCOMPARE(probe["inputs"].toArray().size(), ThirdRole.isEmpty() ? 2 : 3);
        QCOMPARE(probe["inputs"].toArray()[0].toObject()["validation"].toString(), "root-only");
        const auto directory = probe["engine"].toObject();
        QCOMPARE(directory["id"].toString(), "directory.native");
        QCOMPARE(directory["compare"].toObject()["independentThree"], Capabilities()["directoryIndependentThree"]);
        QVERIFY(directory["compare"].toObject()["independentThree"].toBool());
        auto comparison = request; comparison.mode_ = "directory";
        const auto compared = Execute(comparison, canceled, false);
        QCOMPARE(compared.exitCode_, 1); QVERIFY(compared.error_.isEmpty()); QCOMPARE(compared.completion_, "Complete");
        QCOMPARE(compared.operation_, ThirdRole.isEmpty() ? QString("directory2") : ThirdRole == "base" ? QString("directory3") : QString("directory-compare3"));
        QStringList args{"-mode", "probe", "-file1", request.file1_, "-file2", request.file2_, "-format", "json"};
        if (!ThirdRole.isEmpty()) args << "-" + ThirdRole << third;
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", args);
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        const auto report = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
        QCOMPARE(report["engineProbe"].toObject(), probe);
        QCOMPARE(read(request.file1_ + "/file.txt"), QByteArray("left\n")); QCOMPARE(read(request.file2_ + "/file.txt"), QByteArray("right\n")); QCOMPARE(read(third + "/file.txt"), QByteArray("third\n"));
        QVERIFY(!Parse({"hc", "-mode", "probe", "-file1", request.file1_, "-file2", request.file2_}, false).error_.isEmpty());
    }
    void functionRelationsMovementAndModification()
    {
        const QByteArray a = "int a(){return 1;}\n", b = "int b(){return 2;}\n", c = "int c(){return 3;}\n";
        const auto left = AnalyzeFunctions("l.cpp", a + b + c);
        const auto right = AnalyzeFunctions("r.cpp", b + c + "int a(){return 10;}\n");
        const auto match = MatchFunctions(left, right); QCOMPARE(match["status"].toString(), "Complete");
        QCOMPARE(match["moved"].toInt(), 1); QCOMPARE(match["modified"].toInt(), 1);
        QCOMPARE(match["relations"].toArray()[0].toObject()["status"].toString(), "MovedModified");
        const auto shifted = AnalyzeFunctions("r.cpp", "// prefix\n\nint extra(){return 0;}\n" + a + b + c);
        const auto shift = MatchFunctions(left, shifted); QCOMPARE(shift["moved"].toInt(), 0); QCOMPARE(shift["modified"].toInt(), 0);
        QCOMPARE(shift["relations"].toArray().last().toObject()["status"].toString(), "Added");
        const auto removed = MatchFunctions(left, AnalyzeFunctions("r.cpp", a + c));
        QCOMPARE(removed["relations"].toArray()[1].toObject()["status"].toString(), "Removed");
    }
    void functionRelationsOverloadsAmbiguityAndPartial()
    {
        const auto left = AnalyzeFunctions("l.cpp", "namespace N { int f(int x){return x;} double f(double x){return x;} }\nnamespace Other { int f(){return 1;} }");
        const auto right = AnalyzeFunctions("r.cpp", "namespace Other { int f(){return 1;} }\nnamespace N { double f(double x){return x;} int f(int x){return x;} }");
        const auto match = MatchFunctions(left, right); QCOMPARE(match["moved"].toInt(), 1); QCOMPARE(match["ambiguous"].toInt(), 0);
        const auto duplicates = AnalyzeFunctions("a.cpp", "int f(){return 1;} int f(){return 1;}");
        const auto ambiguous = MatchFunctions(duplicates, duplicates); QCOMPARE(ambiguous["status"].toString(), "Partial"); QCOMPARE(ambiguous["ambiguous"].toInt(), 4);
        auto partial = left; partial["status"] = "Partial"; partial["functions"] = QJsonArray{};
        const auto unknown = MatchFunctions(partial, right);
        for (const auto& value : unknown["relations"].toArray()) QCOMPARE(value.toObject()["status"].toString(), "Unmatched");
    }
    void functionRenameConservativeCorrespondence()
    {
        const QByteArray body = "{if(x < 0) return -x; return x * 2 + 1;}";
        const auto left = AnalyzeFunctions("l.cpp", "int oldName(int x)" + body + " int stable(){return 1;}");
        const auto right = AnalyzeFunctions("r.cpp", "int stable(){return 1;} int newName(int x)" + body);
        const auto match = MatchFunctions(left, right);
        QCOMPARE(match["renamed"].toInt(), 1); QCOMPARE(match["modified"].toInt(), 0); QCOMPARE(match["moved"].toInt(), 1);
        const auto relation = match["relations"].toArray()[0].toObject();
        QCOMPARE(relation["status"].toString(), "MovedRenamed"); QCOMPARE(relation["newName"].toString(), "newName");
        QCOMPARE(relation["match"].toString(), "UniqueBodySignature");
        const auto single = AnalyzeFunctions("l.cpp", "int oldName(int x)" + body);
        for (const QByteArray changed : {"long newName(int x)" + body, "namespace Other { int newName(int x)" + body + "}",
            QByteArray("int newName(int x){if(x < 0) return -x; return x * 3 + 1;}"), "int newName(int x)" + body + " int duplicate(int x)" + body})
            QCOMPARE(MatchFunctions(single, AnalyzeFunctions("r.cpp", changed))["renamed"].toInt(), 0);
        const auto duplicateLeft = AnalyzeFunctions("l.cpp", "int oldName(int x)" + body + " int unchanged(int x)" + body);
        const auto duplicateRight = AnalyzeFunctions("r.cpp", "int newName(int x)" + body + " int unchanged(int x)" + body);
        QCOMPARE(MatchFunctions(duplicateLeft, duplicateRight)["renamed"].toInt(), 0);
        auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.cpp", "int a(){return 0;}"), AnalyzeFunctions("r.cpp", "int b(){return 0;}"))["renamed"].toInt(), 0);
        const auto unicode = AnalyzeFunctions("r.cpp", QByteArray("int ") + QString::fromUtf8("새이름").toUtf8() + "(int x)" + body);
        QCOMPARE(MatchFunctions(single, unicode)["renamed"].toInt(), 1);
        const auto qualified = MatchFunctions(AnalyzeFunctions("l.cpp", "int N::oldName(int x)" + body), AnalyzeFunctions("r.cpp", "int N::newName(int x)" + body));
        QCOMPARE(qualified["renamed"].toInt(), 1);
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp");
        write(request.file1_, "int oldName(int x)" + body); write(request.file2_, "int newName(int x)" + body);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(request, cancel, false);
        request.semantic_ = "off"; const auto plain = Execute(request, cancel, false);
        QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.merged_.text_, plain.merged_.text_);
    }
    void functionRenameWithNumericBodyChange()
    {
        const QByteArray body = "(int x){ int y = x * 2; y += x; y -= x; if (y < x) { y += x; } return y + x; }";
        auto changed = body; changed.replace("* 2", "* 3");
        for (const auto& extension : {"c", "cpp"})
        {
            const auto left = AnalyzeFunctions(QString("left.") + extension, "int oldName" + body);
            const auto right = AnalyzeFunctions(QString("right.") + extension, "int newName" + changed);
            QCOMPARE(left["status"].toString(), "Complete"); QCOMPARE(right["status"].toString(), "Complete");
            const auto match = MatchFunctions(left, right); QCOMPARE(match["renamed"].toInt(), 1); QCOMPARE(match["modified"].toInt(), 1);
            const auto row = match["relations"].toArray()[0].toObject(); QCOMPARE(row["status"].toString(), "RenamedModified");
            QCOMPARE(row["match"].toString(), "UniqueNumericLiteralShape"); QCOMPARE(row["newName"].toString(), "newName");
            auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
            auto operation = changed; operation.replace("* 3", "+ 3");
            QCOMPARE(MatchFunctions(left, AnalyzeFunctions(QString("right.") + extension, "int newName" + operation))["renamed"].toInt(), 1);
            for (const auto& source : {"long newName" + changed, "int newName" + changed + " int another" + changed})
                QCOMPARE(MatchFunctions(left, AnalyzeFunctions(QString("right.") + extension, source))["renamed"].toInt(), 0);
            const auto clones = AnalyzeFunctions(QString("left.") + extension, "int oldName" + body + " int stable" + changed);
            const auto cloneRight = AnalyzeFunctions(QString("right.") + extension, "int newName" + changed + " int stable" + changed);
            QCOMPARE(MatchFunctions(clones, cloneRight)["renamed"].toInt(), 0);
        }
        const auto moved = MatchFunctions(AnalyzeFunctions("l.cpp", "int oldName" + body + " int stable(){return 7;}"),
            AnalyzeFunctions("r.cpp", "int stable(){return 7;} int newName" + changed));
        QCOMPARE(moved["relations"].toArray()[0].toObject()["status"].toString(), "MovedRenamedModified");
        const auto scoped = MatchFunctions(AnalyzeFunctions("l.cpp", "namespace A { int oldName" + body + "}"),
            AnalyzeFunctions("r.cpp", "namespace B { int newName" + changed + "}")); QCOMPARE(scoped["renamed"].toInt(), 0);
        QTemporaryDir dir; Request request; request.mode_ = "merge"; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp"); request.base_ = dir.filePath("base.cpp"); request.output_ = dir.filePath("out");
        write(request.file1_, "int oldName" + body); write(request.file2_, "int newName" + changed); write(request.base_, "int oldName" + body);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(request, cancel, false); request.semantic_ = "off"; const auto plain = Execute(request, cancel, false);
        QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_); QCOMPARE(annotated.merged_.conflicts_.size(), plain.merged_.conflicts_.size());
    }
    void pythonSmallTokenRename()
    {
        const QByteArray body = "(x):\n    y = x * 2\n    y += x\n    y -= x\n    y *= x\n    y /= x\n    y += y\n    if y > x:\n        y += x\n    return y + x\n";
        const auto left = AnalyzeFunctions("l.py", "def before" + body);
        QVERIFY(left["functions"].toArray()[0].toObject()["bodyTokens"].toInt() >= 32);
        for (int kind = 0; kind < 2; ++kind)
        {
            auto changed = body; changed.replace(kind ? "return y + x" : "* 2", kind ? "return x + x" : "/ 2");
            const auto right = AnalyzeFunctions("r.py", "def after" + changed);
            const auto result = MatchFunctions(left, right); QCOMPARE(result["status"].toString(), "Complete");
            QCOMPARE(result["renamed"].toInt(), 1); QCOMPARE(result["modified"].toInt(), 1);
            QCOMPARE(result["relations"].toArray()[0].toObject()["match"].toString(), "UniqueTokenEdit");
            auto indent = changed; indent.replace("    return", "        return");
            auto insertion = changed; insertion.replace("return", "pass\n    return");
            for (const auto& rejected : {"def after" + indent, "def after" + insertion, "@trace\ndef after" + changed, "def __init__" + changed})
                QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", rejected))["renamed"].toInt(), 0);
            auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
            QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + body + "def stable" + body),
                AnalyzeFunctions("r.py", "def after" + changed + "def stable" + body))["renamed"].toInt(), 0);
            auto missing = right; auto fs = missing["functions"].toArray(); auto f = fs[0].toObject(); f.remove("tokenStructure"); fs[0] = f; missing["functions"] = fs;
            QCOMPARE(MatchFunctions(left, missing)["renamed"].toInt(), 0);
        }
        auto changed = body; changed.replace("* 2", "/ 2");
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l.py"); r.file2_ = dir.filePath("r.py"); write(r.file1_, "def before" + body); write(r.file2_, "def after" + changed);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(r, cancel, false); r.semantic_ = "off"; const auto plain = Execute(r, cancel, false);
        QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_);
    }
    void pythonNumericRename()
    {
        const QByteArray body = "(x):\n    y = x * 2\n    y += x\n    y -= x\n    y *= x\n    if y > x:\n        y += x\n    return y + x\n";
        for (const auto& number : {QByteArray("2"), QByteArray("2.5")})
        {
            auto original = body; original.replace("* 2", "* " + number);
            auto changed = original; changed.replace("* " + number, "* " + (number == "2" ? QByteArray("3") : QByteArray("3.5")));
            const auto left = AnalyzeFunctions("l.py", "def before" + original);
            const auto right = AnalyzeFunctions("r.py", "def after" + changed);
            const auto result = MatchFunctions(left, right); QCOMPARE(result["status"].toString(), "Complete");
            QCOMPARE(result["renamed"].toInt(), 1); QCOMPARE(result["modified"].toInt(), 1);
            QCOMPARE(result["relations"].toArray()[0].toObject()["match"].toString(), "UniqueNumericLiteralShape");
            auto indent = changed; indent.replace("    return", "        return");
            auto operation = changed; operation.replace("y -= x", "y *= x");
            for (const auto& rejected : {"def after" + indent, "def after" + operation, "@trace\ndef after" + changed, "def __init__" + changed})
                QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", rejected))["renamed"].toInt(), 0);
            auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
            QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + original + "def stable" + original),
                AnalyzeFunctions("r.py", "def after" + changed + "def stable" + original))["renamed"].toInt(), 0);
        }
        auto floatBody = body; floatBody.replace("* 2", "* 3.5");
        auto complexBody = body; complexBody.replace("* 2", "* 3j");
        auto shortBody = QByteArray("(x):\n    return x * 2\n"); auto shortChanged = shortBody; shortChanged.replace("2", "3");
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + body), AnalyzeFunctions("r.py", "def after" + floatBody))["renamed"].toInt(), 0);
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + body), AnalyzeFunctions("r.py", "def after" + complexBody))["renamed"].toInt(), 0);
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + shortBody), AnalyzeFunctions("r.py", "def after" + shortChanged))["renamed"].toInt(), 0);
        auto changed = body; changed.replace("* 2", "* 3");
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l.py"); r.file2_ = dir.filePath("r.py"); write(r.file1_, "def before" + body); write(r.file2_, "def after" + changed);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(r, cancel, false); r.semantic_ = "off"; const auto plain = Execute(r, cancel, false);
        QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_);
    }
    void pythonConservativeRename()
    {
        const QByteArray body = "(x: int = 1):\n    y = x * 2\n    if y > x:\n        y += x\n    return y + x\n";
        const auto left = AnalyzeFunctions("l.py", "def before" + body);
        const auto right = AnalyzeFunctions("r.py", "def after" + body);
        const auto match = MatchFunctions(left, right); QCOMPARE(match["status"].toString(), "Complete");
        QCOMPARE(match["renamed"].toInt(), 1); QCOMPARE(match["modified"].toInt(), 0);
        QCOMPARE(match["relations"].toArray()[0].toObject()["match"].toString(), "UniqueBodySignature");
        const auto stable = QByteArray("def stable():\n    return 0\n");
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def before" + body + stable), AnalyzeFunctions("r.py", stable + "def after" + body))["moved"].toInt(), 1);
        auto changed = body; changed.replace("y += x", "y -= x");
        auto indent = body; indent.replace("    return", "        return");
        auto argument = body; argument.replace("= 1", "= 2");
        for (const auto& rejected : {"def after" + changed, "def after" + indent, "def after" + argument,
            "@trace\ndef after" + body, "async def after" + body, "def __init__" + body})
            QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", rejected))["renamed"].toInt(), 0);
        auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
        const auto duplicates = AnalyzeFunctions("l.py", "def before" + body + "def stable" + body);
        QCOMPARE(MatchFunctions(duplicates, AnalyzeFunctions("r.py", "def after" + body + "def stable" + body))["renamed"].toInt(), 0);
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.py", "def a():\n    return 1\n"), AnalyzeFunctions("r.py", "def b():\n    return 1\n"))["renamed"].toInt(), 0);
        const auto method = QByteArray(body).replace("\n", "\n    ");
        const auto classLeft = AnalyzeFunctions("l.py", "class A:\n    def before" + method);
        QCOMPARE(MatchFunctions(classLeft, AnalyzeFunctions("r.py", "class A:\n    def after" + method))["renamed"].toInt(), 1);
        QCOMPARE(MatchFunctions(classLeft, AnalyzeFunctions("r.py", "class B:\n    def after" + method))["renamed"].toInt(), 0);
        QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.cpp", "int before(){return 1;}"))["reason"].toString(), "LanguageMismatch");
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l.py"); r.file2_ = dir.filePath("r.py"); write(r.file1_, "def before" + body); write(r.file2_, "def after" + body);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(r, cancel, false); r.semantic_ = "off"; const auto plain = Execute(r, cancel, false);
        QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_);
    }
    void pythonFunctionRelations()
    {
        const QByteArray first = "@trace\ndef first(x: int = 1):\n    if x:\n        x += 1\n    return x\n";
        const QByteArray second = "async def second(x):\n    return await x()\n";
        const auto left = AnalyzeFunctions("left.py", first + second);
        QCOMPARE(left["status"].toString(), "Complete"); QCOMPARE(left["language"].toString(), "python");
        QCOMPARE(left["functions"].toArray().size(), 2); QCOMPARE(left["functions"].toArray()[0].toObject()["line"].toInt(), 0);
        auto changed = first; changed.replace("x += 1", "x += 2");
        const auto moved = MatchFunctions(left, AnalyzeFunctions("right.PYW", second + changed));
        QCOMPARE(moved["status"].toString(), "Complete"); QCOMPARE(moved["moved"].toInt(), 1); QCOMPARE(moved["modified"].toInt(), 1);
        auto indent = first; indent.replace("    return x", "        return x");
        QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", indent + second))["modified"].toInt(), 1);
        auto spacing = first; spacing.replace("x += 1", "x  +=  1  # comment");
        QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", spacing + second))["modified"].toInt(), 0);
        auto decorator = first; decorator.replace("@trace", "@other");
        QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", decorator + second))["modified"].toInt(), 1);
        const auto methods = AnalyzeFunctions("m.pyi", "class A:\n    def same(self): ...\nclass B:\n    def same(self): ...\n");
        QCOMPARE(methods["status"].toString(), "Complete"); const auto functions = methods["functions"].toArray(); QCOMPARE(functions.size(), 2);
        QCOMPARE(functions[0].toObject()["name"].toString(), "A::same"); QCOMPARE(functions[1].toObject()["scope"].toString(), "B");
        const auto nested = AnalyzeFunctions("n.py", "def outer():\n    def inner():\n        return 1\n    return inner()\n");
        QCOMPARE(nested["functions"].toArray().size(), 1);
        QCOMPARE(AnalyzeFunctions("bad.py", "def broken(:\n")["status"].toString(), "Partial");
        auto renamed = first; renamed.replace("def first", "def renamed");
        QCOMPARE(MatchFunctions(left, AnalyzeFunctions("r.py", renamed + second))["renamed"].toInt(), 0);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l.py"); r.file2_ = dir.filePath("r.py"); write(r.file1_, first + second); write(r.file2_, second + changed);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(r, cancel, false); r.semantic_ = "off"; const auto plain = Execute(r, cancel, false);
        QCOMPARE(annotated.semantic_["status"].toString(), "Complete"); QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_);
    }
    void functionRenameSeparatedTokenEdits()
    {
        for (const auto& extension : {"c", "cpp", "py"})
        {
            const bool python = QByteArray(extension) == "py";
            const QByteArray body = python ? QByteArray("(x):\n    y = x * 2\n    y += x\n    y -= x\n    y *= x\n    y /= x\n    y += y\n    if y < x:\n        y += x\n    return y + x\n") :
                QByteArray("(int x){ int y = x * 2; y += x; y -= x; if (y < x) { y += x; } return y + x; }");
            const QByteArray declaration = python ? "def " : "int ";
            const auto path = QString("input.") + extension;
            const auto left = AnalyzeFunctions(path, declaration + "before" + body);
            auto changed = body; changed.replace("* 2", "/ 2"); changed.replace("return y + x", "return x + x");
            const auto right = AnalyzeFunctions(path, declaration + "after" + changed);
            const auto result = MatchFunctions(left, right);
            QCOMPARE(result["renamed"].toInt(), 1); QCOMPARE(result["modified"].toInt(), 1);
            QCOMPARE(result["relations"].toArray()[0].toObject()["match"].toString(), "UniqueTokenEdit");
            QCOMPARE(MatchFunctions(right, left)["renamed"].toInt(), 1);
            const auto clones = AnalyzeFunctions(path, declaration + "before" + body + declaration + "stable" + body);
            const auto cloneRight = AnalyzeFunctions(path, declaration + "after" + changed + declaration + "stable" + body);
            QCOMPARE(MatchFunctions(clones, cloneRight)["renamed"].toInt(), 0);
            auto excessive = changed; excessive.replace("y += x", "y *= x"); excessive.replace("y -= x", "y /= x");
            QCOMPARE(MatchFunctions(left, AnalyzeFunctions(path, declaration + "after" + excessive))["renamed"].toInt(), 0);
            Budget low; low.steps_ = 1; QVERIFY_EXCEPTION_THROWN(MatchFunctions(left, right, low), Failure);
            QTemporaryDir dir; Request request; request.file1_ = dir.filePath("l." + QString(extension)); request.file2_ = dir.filePath("r." + QString(extension));
            write(request.file1_, declaration + "before" + body); write(request.file2_, declaration + "after" + changed);
            const auto cancel = std::make_shared<std::atomic_bool>(false);
            const auto annotated = Execute(request, cancel, false); request.semantic_ = "off"; const auto plain = Execute(request, cancel, false);
            QCOMPARE(annotated.edits_, plain.edits_); QCOMPARE(annotated.output_, plain.output_);
        }
    }
    void largeTextPagedEditMergeSave()
    {
        try {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        const QByteArray line = QByteArray(1020, 'a') + "\r\n"; QByteArray left;
        for (int i = 0; i < 17000; ++i) left += line;
        auto right = left; right.replace(9000 * line.size(), 1, "b"); write(request.file1_, left); write(request.file2_, right);
        const auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(request, cancel, false);
        QVERIFY2(result.largeText_, qPrintable(result.error_)); QCOMPARE(result.completion_, "Complete"); QCOMPARE(result.exitCode_, 1);
        const auto& comparison = *result.largeText_; QCOMPARE(comparison.changes_.size(), std::size_t(1));
        const auto edit = comparison.changes_[0]; QCOMPARE(edit.begin_, std::size_t(9000)); QVERIFY(edit.replacement_.empty());
        auto merged = ReplaceLargeText(comparison.documents_[1], comparison.lines_[1][edit.otherBegin_], comparison.lines_[1][edit.otherEnd_], comparison.documents_[0], comparison.lines_[0][edit.begin_], comparison.lines_[0][edit.end_], {});
        QCOMPARE(read(request.file2_), right); // Only explicit Save touches the destination.
        auto edited = EditLargeText(merged, 0, line.size(), QByteArray("한글\r\n"), {});
        QCOMPARE(ReadLargeTextRange(edited, 0, 8, {}), QByteArray("한글\r\n"));
        QCOMPARE(ReadLargeTextRange(merged, 0, line.size(), {}), line); // Undo revision shares immutable pieces.
        const auto saved = SaveLargeText(request, edited, {}); QVERIFY(saved.recovery_.isEmpty());
        QCOMPARE(saved.rawHash_, QCryptographicHash::hash(QByteArray("한글\r\n") + left.mid(line.size()), QCryptographicHash::Sha256));
        QCOMPARE(read(request.file2_), QByteArray("한글\r\n") + left.mid(line.size()));
        QCOMPARE(read(request.file1_), left);
        QVERIFY_EXCEPTION_THROWN(SaveLargeText(request, edited, {}), Failure); // Original revision is now stale.
        QVERIFY_EXCEPTION_THROWN(EditLargeText(edited, 1, 2, "x", {}), Failure);
        std::atomic_bool stopped{true}; Budget canceled; canceled.canceled_ = &stopped;
        QVERIFY_EXCEPTION_THROWN(CompareLargeText(comparison.documents_, canceled), Failure);
        auto oneSided = request; oneSided.mode_ = "compare"; oneSided.file2_ = dir.filePath("new/sub/right.txt"); oneSided.allowMissingInputs_[1] = true;
        const auto missing = Execute(oneSided, cancel, false); QVERIFY2(missing.largeText_, qPrintable(missing.error_));
        const auto target = ReplaceLargeText(missing.largeText_->documents_[1], 0, 0, missing.largeText_->documents_[0], 0, missing.largeText_->documents_[0].bytes_, {});
        QVERIFY(!QFileInfo::exists(oneSided.file2_)); SaveLargeText(oneSided, target, {}); QCOMPARE(read(oneSided.file2_), left);
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeTextImmutableIndexesAndPairReuse()
    {
        QTemporaryDir dir; Request input; input.file1_ = dir.filePath("a.txt"); input.file2_ = dir.filePath("b.txt"); input.file3_ = dir.filePath("c.txt");
        write(input.file1_, "same\na\n"); write(input.file2_, "same\nb\n"); write(input.file3_, "same\nc\n");
        auto first = OpenLargeTextSession(input, {}); QCOMPARE(first->session_->pairCache_.size(), std::size_t(3));
        for (const auto& document : first->session_->documents_) {
            QVERIFY(document.index_); QCOMPARE(document.index_->contiguous_.backing_, document.pieces_[0].backing_);
        }
        auto second = PairLargeTextSession(*first->session_, {1, 2}, {});
        QCOMPARE(second->session_->pairCache_, first->session_->pairCache_);
        QCOMPARE(second->documents_[0].index_, first->session_->documents_[1].index_);
        auto documents = second->documents_; documents[1] = EditLargeText(documents[1], 5, 6, "b", {});
        QVERIFY(!documents[1].index_);
        auto edited = UpdateLargeTextSession(*second, documents, {});
        QVERIFY(edited->changes_.empty()); QCOMPARE(edited->documents_[0].index_, second->documents_[0].index_);
        QVERIFY(edited->documents_[1].index_ != second->documents_[1].index_);
        QCOMPARE(edited->session_->pairCache_[0], first->session_->pairCache_[0]);
        QCOMPARE(ReadLargeTextRange(second->documents_[1], 0, 7, {}), QByteArray("same\nc\n"));
        QCOMPARE(ReadLargeTextRange(edited->documents_[1], 0, 7, {}), QByteArray("same\nb\n"));
        auto again = PairLargeTextSession(*edited->session_, {0, 1}, {}); QCOMPARE(again->session_->pairCache_, edited->session_->pairCache_);
        std::atomic_bool canceled{true}; Budget limits; limits.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(PairLargeTextSession(*again->session_, {0, 1}, limits), Failure);
    }
    void largeTextRegexWholeFileUnicodeAndLimits()
    {
        QTemporaryDir dir; const auto path = dir.filePath("regex.txt");
        const QByteArray prefix(65533, 'x'); const auto text = prefix + QByteArray("\nBEGIN\n") + QByteArray(1100000, 'a') + QByteArray("\nEND\n") + QString::fromUtf8("한글42 😀\n한글43 😀\n").toUtf8(); write(path, text);
        const auto document = ReadLargeText(path, {}, {});
        const auto multiline = FindLargeText(document, "(?s)BEGIN.*?END", 0, false, Qt::CaseSensitive, {}, true);
        QVERIFY(multiline.found_); QCOMPARE(multiline.begin_, std::uint64_t(prefix.size() + 1)); QVERIFY(multiline.end_ - multiline.begin_ > largeTextPageMaximum);
        const auto first = FindLargeText(document, QString::fromUtf8("(?m)^한글\\d+ (?=😀)"), 0, false, Qt::CaseSensitive, {}, true); QVERIFY(first.found_);
        QCOMPARE(ReadLargeTextRange(document, first.begin_, first.end_, {}), QString::fromUtf8("한글42 ").toUtf8());
        const auto last = FindLargeText(document, QString::fromUtf8("한글\\d+"), document.bytes_, true, Qt::CaseSensitive, {}, true); QVERIFY(last.begin_ > first.begin_);
        const auto previous = FindLargeText(document, QString::fromUtf8("한글\\d+"), last.begin_, true, Qt::CaseSensitive, {}, true); QCOMPARE(previous.begin_, first.begin_);
        const auto wrapped = FindLargeText(document, "BEGIN", document.bytes_, false, Qt::CaseInsensitive, {}, true); QVERIFY(wrapped.wrapped_); QCOMPARE(wrapped.begin_, multiline.begin_);
        const auto zero = FindLargeText(document, "(?=BEGIN)", 0, false, Qt::CaseSensitive, {}, true); QVERIFY(zero.found_); QCOMPARE(zero.begin_, zero.end_);
        QVERIFY_EXCEPTION_THROWN(FindLargeText(document, "[", 0, false, Qt::CaseSensitive, {}, true), Failure);
        QVERIFY_EXCEPTION_THROWN(FindLargeText(document, "\\C", 0, false, Qt::CaseSensitive, {}, true), Failure);
        Budget limited; limited.steps_ = 1000; QVERIFY_EXCEPTION_THROWN(FindLargeText(document, "(a+)+z", 0, false, Qt::CaseSensitive, limited, true), Failure);
        std::atomic_bool canceled{true}; Budget stopped; stopped.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(FindLargeText(document, "BEGIN", 0, false, Qt::CaseSensitive, stopped, true), Failure);
        write(path, {}); const auto empty = ReadLargeText(path, {}, {}); const auto emptyMatch = FindLargeText(empty, "^$", 0, false, Qt::CaseSensitive, {}, true); QVERIFY(emptyMatch.found_); QCOMPARE(emptyMatch.end_, std::uint64_t(0));
    }
    void largeThreeInputLineLimitAfterEditing()
    {
        QTemporaryDir dir; Request input; input.file1_ = dir.filePath("a.txt"); input.file2_ = dir.filePath("b.txt"); input.file3_ = dir.filePath("c.txt");
        write(input.file1_, QByteArray("a\n").repeated(1'000'000)); write(input.file2_, QByteArray("a\n").repeated(999'998)); write(input.file3_, "a\n");
        const auto initial = OpenLargeTextSession(input, {}); const auto selected = PairLargeTextSession(*initial->session_, {0, 2}, {});
        auto documents = selected->documents_; documents[1] = EditLargeText(documents[1], documents[1].bytes_, documents[1].bytes_, "b\nc\n", {});
        QVERIFY_EXCEPTION_THROWN(UpdateLargeTextSession(*selected, std::move(documents), {}), Failure);
        QCOMPARE(initial->session_->documents_[2].bytes_, std::uint64_t(2));
    }
    void largeSaveInterruptedPreservesDestination()
    {
        QTemporaryDir dir; Request input; const auto path = dir.filePath("source.txt");
        const QByteArray original(4 * 1024 * 1024, 'a'); write(path, original);
        const auto document = ReadLargeText(path, {}, {}); const auto edited = EditLargeText(document, 0, 1, "b", {});
        for (const auto& code : {"Canceled", "Timeout", "SimulatedTransportFailure"}) {
            Budget limits; int checkpoints = 0; limits.memoryCheck_ = [&] { if (++checkpoints == 20) throw Failure(code); };
            bool failed = false; try { SaveLargeText(input, edited, limits); } catch (const Failure& failure) { failed = true; QVERIFY2(failure.code_.find(code) != std::string::npos, failure.what()); }
            QVERIFY(failed); QCOMPARE(read(path), original);
        }
        const auto saved = SaveLargeText(input, edited, {}); QCOMPARE(saved.rawHash_, QCryptographicHash::hash(QByteArray("b") + original.mid(1), QCryptographicHash::Sha256));
    }
    void largeTextEncodingBoundaries()
    {
        try {
        QTemporaryDir dir;
        for (const auto& encoding : {QString("UTF-8"), QString("UTF-16LE"), QString("UTF-16BE"), QString("CP949")}) {
            QString text(65535, QChar('a')); text += QString::fromUtf8("한글\r\n"); text += QString(65535, QChar('b'));
            if (encoding != "CP949") text += QString::fromUtf8("😀");
            const bool bom = encoding != "CP949";
            const auto encoded = hc::document::EncodeDocumentText(text, encoding, bom); QVERIFY(encoded.HasValue());
            const auto path = dir.filePath(encoding + ".txt"); write(path, encoded.Value());
            const auto original = ReadLargeText(path, encoding, {}); QCOMPARE(ReadLargeTextRange(original, 0, original.bytes_, {}), text.toUtf8());
            const auto edited = EditLargeText(original, 0, 1, "Z", {}); SaveLargeText({}, edited, {});
            const auto expected = hc::document::EncodeDocumentText(QString("Z") + text.mid(1), encoding, bom); QVERIFY(expected.HasValue()); QCOMPARE(read(path), expected.Value());
            const auto refreshed = ReadLargeText(path, encoding, {}); const auto empty = EditLargeText(refreshed, 0, refreshed.bytes_, {}, {}); SaveLargeText({}, empty, {});
            QCOMPARE(read(path), !bom ? QByteArray{} : encoding == "UTF-8" ? QByteArray::fromHex("efbbbf") : encoding == "UTF-16LE" ? QByteArray::fromHex("fffe") : QByteArray::fromHex("feff"));
        }
        write(dir.filePath("bad"), QByteArray::fromHex("6161f09f")); QVERIFY_EXCEPTION_THROWN(ReadLargeText(dir.filePath("bad"), "UTF-8", {}), Failure);
        write(dir.filePath("bad16"), QByteArray::fromHex("fffe610000d8")); QVERIFY_EXCEPTION_THROWN(ReadLargeText(dir.filePath("bad16"), "UTF-16LE", {}), Failure);
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void rangeOnlyDiffMatchesPayloadDiff()
    {
        Budget rangesOnly; rangesOnly.rangesOnly_ = true; QVERIFY_EXCEPTION_THROWN(Merge("a", "b", "c", rangesOnly), Failure);
        std::mt19937 rng(812);
        for (int trial = 0; trial < 100; ++trial) {
            std::string a, b;
            for (int i = 0; i < 45; ++i) { a += std::to_string(rng() % 13) + "\n"; b += std::to_string(rng() % 13) + "\n"; }
            const auto expected = Diff(a, b); Budget ranges; ranges.rangesOnly_ = true; ranges.traceBytes_ = trial % 2 ? 64 * 1024 * 1024 : LinearDiffWorkspaceBytes(90);
            const auto actual = Diff(a, b, ranges);
            auto rebuilt = actual; const auto lines = SplitLines(b);
            for (auto& edit : rebuilt) { QVERIFY(edit.replacement_.empty()); for (auto i = edit.otherBegin_; i < edit.otherEnd_; ++i) edit.replacement_ += lines[i]; }
            QCOMPARE(Apply(a, rebuilt), b);
            std::size_t actualCost = 0, expectedCost = 0;
            for (const auto& edit : actual) actualCost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            for (const auto& edit : expected) expectedCost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            QCOMPARE(actualCost, expectedCost);
        }
    }
    void largeTextSelectionProjectsUnicodePositions()
    {
        QTemporaryDir dir; const auto left = dir.filePath("left"), right = dir.filePath("right");
        write(left, "keep\n가나다XYZ\nend\n"); write(right, "keep\nabcXYZ\nend\n");
        const auto comparison = CompareLargeText({ReadLargeText(left, {}, {}), ReadLargeText(right, {}, {})}, {});
        QCOMPARE(comparison.changes_.size(), std::size_t(1));
        const auto selected = MergeLargeTextChange(comparison, 0, 0, std::pair<std::uint64_t, std::uint64_t>{8, 11}, {});
        QCOMPARE(ReadLargeTextRange(selected, 0, selected.bytes_, {}), QByteArray("keep\na나cXYZ\nend\n"));
        const auto reverse = MergeLargeTextChange(comparison, 1, 0, std::pair<std::uint64_t, std::uint64_t>{6, 7}, {});
        QCOMPARE(ReadLargeTextRange(reverse, 0, reverse.bytes_, {}), QByteArray("keep\n가b다XYZ\nend\n"));
        QVERIFY_EXCEPTION_THROWN(MergeLargeTextChange(comparison, 0, 0, (std::pair<std::uint64_t, std::uint64_t>{0, 1}), {}), Failure);
        QCOMPARE(read(left), QByteArray("keep\n가나다XYZ\nend\n")); QCOMPARE(read(right), QByteArray("keep\nabcXYZ\nend\n"));
    }
    void largeThreeWayMergeMatchesCoreAndResolves()
    {
        try {
            QTemporaryDir dir; Request input; input.mode_ = "merge"; input.file1_ = dir.filePath("left"); input.file2_ = dir.filePath("right"); input.base_ = dir.filePath("base"); input.output_ = dir.filePath("out");
            const auto run = [&](const QByteArray& Base, const QByteArray& Left, const QByteArray& Right) {
                write(input.base_, Base); write(input.file1_, Left); write(input.file2_, Right);
                const auto actual = OpenLargeTextSession(input, {}); const auto expected = Merge(Base.toStdString(), Left.toStdString(), Right.toStdString());
                const auto& output = actual->session_->documents_[actual->session_->result_];
                QCOMPARE(ReadLargeTextRange(output, 0, output.bytes_, {}), QByteArray::fromStdString(expected.text_));
                QCOMPARE(LargeTextUnresolved(*actual), expected.conflicts_.size());
            };
            run("a\nb\nc\n", "LEFT\nb\nc\n", "a\nb\nRIGHT\n");
            run("a\nb\nc\n", "a\nLEFT\nc\n", "a\nRIGHT\nc\n");
            run("a\nb\n", "X\na\nb\n", "Y\na\nb\n");
            run("a\nb\n", "a\n", "a\nCHANGED\n");
            std::mt19937 rng(712); for (int trial = 0; trial < 60; ++trial) {
                QByteArray base, left, right; for (int i = 0; i < 20; ++i) { const auto line = QByteArray::number(i) + "\n"; base += line; left += rng() % 5 ? line : QByteArray("LEFT\n"); right += rng() % 5 ? line : QByteArray("RIGHT\n"); } run(base, left, right);
            }
            write(input.base_, "a\nb\nc\nd\n"); write(input.file1_, "a\nLEFT\nc\nONE\n"); write(input.file2_, "a\nRIGHT\nc\nTWO\n");
            auto value = OpenLargeTextSession(input, {}); QCOMPARE(LargeTextUnresolved(*value), std::size_t(2));
            value = ResolveLargeTextConflict(*value, 0, Resolution::LeftThenRight, {}); value = ResolveLargeTextConflict(*value, 1, Resolution::Right, {});
            const auto& result = value->session_->documents_[3]; QCOMPARE(ReadLargeTextRange(result, 0, result.bytes_, {}), QByteArray("a\nLEFT\nRIGHT\nc\nTWO\n")); QCOMPARE(LargeTextUnresolved(*value), std::size_t(0));
            QVERIFY(!QFileInfo::exists(input.output_)); ValidateLargeTextInputs(*value->session_, {}); SaveLargeText(input, result, {}); QCOMPARE(read(input.output_), QByteArray("a\nLEFT\nRIGHT\nc\nTWO\n"));
            write(input.file1_, "external"); QVERIFY_EXCEPTION_THROWN(ValidateLargeTextInputs(*value->session_, {}), Failure);
            QVERIFY_EXCEPTION_THROWN(BindLargeTextOutput(*value, input.file2_, true, input, {}), Failure);
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeIndependentThreePairEditing()
    {
        try {
            QTemporaryDir dir; Request input; input.file1_ = dir.filePath("a"); input.file2_ = dir.filePath("b"); input.file3_ = dir.filePath("c");
            write(input.file1_, "one\n"); write(input.file2_, "two\n"); write(input.file3_, "three\n");
            auto value = OpenLargeTextSession(input, {}); QCOMPARE(value->session_->comparisons_.size(), 3);
            value = PairLargeTextSession(*value->session_, {1, 2}, {});
            auto documents = value->documents_; documents[1] = EditLargeText(documents[1], 0, documents[1].bytes_, "EDIT\n", {});
            value = UpdateLargeTextSession(*value, std::move(documents), {}); value = PairLargeTextSession(*value->session_, {0, 2}, {});
            QCOMPARE(ReadLargeTextRange(value->documents_[1], 0, value->documents_[1].bytes_, {}), QByteArray("EDIT\n")); QCOMPARE(read(input.file3_), QByteArray("three\n"));
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeSearchCrossesChunksAndWraps()
    {
        try {
            QTemporaryDir dir; const auto path = dir.filePath("text"); const QByteArray needle("한글Needle😀"); QByteArray text(65533, 'x'); text += needle; text += QByteArray(150000, 'y'); text += needle.toLower(); text += "end"; write(path, text);
            const auto document = ReadLargeText(path, {}, {});
            auto match = FindLargeText(document, QString::fromUtf8(needle), 0, false, Qt::CaseSensitive, {}); QVERIFY(match.found_); QCOMPARE(match.begin_, std::uint64_t(65533));
            const auto second = FindLargeText(document, QString::fromUtf8(needle), match.end_, false, Qt::CaseInsensitive, {}); QVERIFY2(second.found_, qPrintable(QString("start=%1 size=%2 tail=%3 wholeIndex=%4").arg(match.end_).arg(text.size()).arg(QString::fromUtf8(text.right(30))).arg(QString::fromUtf8(text).indexOf(QString::fromUtf8(needle), int(QString::fromUtf8(text.left(qsizetype(match.end_))).size()), Qt::CaseInsensitive)))); QVERIFY(second.begin_ > 200000); QVERIFY(!second.wrapped_);
            const auto wrapped = FindLargeText(document, QString::fromUtf8(needle), second.end_, false, Qt::CaseInsensitive, {}); QVERIFY(wrapped.wrapped_); QCOMPARE(wrapped.begin_, match.begin_);
            const auto previous = FindLargeText(document, QString::fromUtf8(needle), second.begin_, true, Qt::CaseInsensitive, {}); QCOMPARE(previous.begin_, match.begin_);
            const auto crossingCursor = FindLargeText(document, QString::fromUtf8(needle), match.begin_ + 3, false, Qt::CaseSensitive, {}); QVERIFY(crossingCursor.found_); QVERIFY(crossingCursor.wrapped_); QCOMPARE(crossingCursor.begin_, match.begin_);
            QVERIFY(!FindLargeText(document, "absent", 0, false, Qt::CaseInsensitive, {}).found_);
            std::atomic_bool canceled{true}; Budget limits; limits.canceled_ = &canceled; QVERIFY_EXCEPTION_THROWN(FindLargeText(document, "Needle", 0, false, Qt::CaseSensitive, limits), Failure);
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeWorkRoundTripCorruptionAndReport()
    {
        try {
            QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right"); request.file3_ = dir.filePath("third");
            write(request.file1_, "a\n"); write(request.file2_, "b\n"); write(request.file3_, "c\n");
            const auto original = OpenLargeTextSession(request, {}); auto documents = original->documents_; documents[1] = EditLargeText(documents[1], 0, documents[1].bytes_, "한글😀\n", {});
            const auto working = UpdateLargeTextSession(*original, std::move(documents), {}); const auto path = dir.filePath("work.hclarge");
            SaveLargeTextWork(path, request, *working, false, {}); const auto stored = read(path);
            const auto restored = LoadLargeTextWork(path, request, *original, {}); QCOMPARE(ReadLargeTextRange(restored->documents_[1], 0, restored->documents_[1].bytes_, {}), QByteArray("한글😀\n")); QCOMPARE(read(request.file2_), QByteArray("b\n"));
            QVERIFY_EXCEPTION_THROWN(SaveLargeTextWork(request.file1_, request, *working, true, {}), Failure); QCOMPARE(read(request.file1_), QByteArray("a\n"));
            QVERIFY_EXCEPTION_THROWN(SaveLargeTextWork(path, request, *working, false, {}), Failure);
            auto corrupt = stored; corrupt[corrupt.size() - 1] ^= 1; write(path, corrupt); QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, request, *original, {}), Failure);
            write(path, stored.left(stored.size() - 1)); QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, request, *original, {}), Failure);
            write(path, stored + "extra"); QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, request, *original, {}), Failure); write(path, stored);
            Budget denied; denied.memoryReserve_ = [](std::uint64_t) -> std::shared_ptr<void> { throw Failure("MemoryLimit"); }; QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, request, *original, denied), Failure);
            const auto report = dir.filePath("report.json"); SaveLargeTextReport(report, request, *working, false, {}); const auto json = QJsonDocument::fromJson(read(report)).object(); QCOMPARE(json["kind"].toString(), "HyperCompareLargeReport"); QVERIFY(json["workingCopy"].toBool()); QCOMPARE(json["documents"].toArray().size(), 3);
            QVERIFY_EXCEPTION_THROWN(SaveLargeTextReport(request.file2_, request, *working, true, {}), Failure);
            write(request.file1_, "external"); QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, request, *original, {}), Failure); QCOMPARE(read(request.file1_), QByteArray("external"));
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeMergeWorkKeepsConflictChoices()
    {
        try {
            QTemporaryDir dir; Request input; input.mode_ = "merge"; input.file1_ = dir.filePath("left"); input.file2_ = dir.filePath("right"); input.base_ = dir.filePath("base"); input.output_ = dir.filePath("out");
            write(input.base_, "a\nb\nc\n"); write(input.file1_, "LEFT\nb\nONE\n"); write(input.file2_, "RIGHT\nb\nTWO\n");
            const auto original = OpenLargeTextSession(input, {}); const auto chosen = ResolveLargeTextConflict(*original, 0, Resolution::Left, {}); const auto path = dir.filePath("work.hclarge"); SaveLargeTextWork(path, input, *chosen, false, {});
            auto restored = LoadLargeTextWork(path, input, *original, {}); QCOMPARE(LargeTextUnresolved(*restored), std::size_t(1)); QCOMPARE(restored->session_->conflicts_[0].choice_, Resolution::Left);
            restored = ResolveLargeTextConflict(*restored, 1, Resolution::Right, {}); const auto& result = restored->session_->documents_[3]; QCOMPARE(ReadLargeTextRange(result, 0, result.bytes_, {}), QByteArray("LEFT\nb\nTWO\n"));
            auto docs = restored->documents_; docs[1] = EditLargeText(docs[1], 0, 0, "manual\n", {}); restored = UpdateLargeTextSession(*restored, std::move(docs), {}); QVERIFY(restored->session_->reviewRequired_);
            SaveLargeTextWork(path, input, *restored, true, {}); const auto reviewed = LoadLargeTextWork(path, input, *original, {}); QVERIFY(reviewed->session_->reviewRequired_); QVERIFY_EXCEPTION_THROWN(ResolveLargeTextConflict(*reviewed, 0, Resolution::Right, {}), Failure);
            write(input.file1_, "LATEST\nb\nONE\n"); const auto fresh = OpenLargeTextSession(input, {}); QVERIFY_EXCEPTION_THROWN(LoadLargeTextWork(path, input, *fresh, {}), Failure);
            const auto recovered = LoadLargeTextWork(path, input, *fresh, {}, true); QVERIFY(recovered->session_->reviewRequired_); QVERIFY(recovered->session_->conflicts_.empty());
            QCOMPARE(ReadLargeTextRange(recovered->session_->documents_[0], 0, recovered->session_->documents_[0].bytes_, {}), QByteArray("LATEST\nb\nONE\n"));
            QVERIFY(ReadLargeTextRange(recovered->session_->documents_[3], 0, recovered->session_->documents_[3].bytes_, {}).startsWith("manual\n")); QCOMPARE(read(input.file1_), QByteArray("LATEST\nb\nONE\n"));
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void functionRenameSmallTokenEdits()
    {
        const QByteArray body = "(int x){ int y = x * 2; y += x; y -= x; if (y < x) { y += x; } return y + x; }";
        for (const auto& extension : {"c", "cpp"})
        {
            const auto left = AnalyzeFunctions(QString("l.") + extension, "int oldName" + body);
            for (int kind = 0; kind < 4; ++kind)
            {
                auto changed = body;
                if (kind == 0) changed.replace("* 2", "/ 2");
                if (kind == 1) changed.replace("return y + x", "return y + x + 1");
                if (kind == 2) changed.replace("return y + x", "return y");
                if (kind == 3) changed.replace("return y + x", "return x + x");
                const auto right = AnalyzeFunctions(QString("r.") + extension, "int newName" + changed);
                const auto result = MatchFunctions(left, right); QCOMPARE(result["renamed"].toInt(), 1); QCOMPARE(result["modified"].toInt(), 1);
                QCOMPARE(result["relations"].toArray()[0].toObject()["match"].toString(), "UniqueTokenEdit");
                auto missing = right; auto functions = missing["functions"].toArray(); auto f = functions[0].toObject(); f["bodySequence"] = QJsonArray{}; functions[0] = f; missing["functions"] = functions;
                const auto limited = MatchFunctions(left, missing); QCOMPARE(limited["renamed"].toInt(), 0); QVERIFY(limited["bodySimilarityLimited"].toBool());
                auto partial = left; partial["status"] = "Partial"; QCOMPARE(MatchFunctions(partial, right)["renamed"].toInt(), 0);
                Budget low; low.steps_ = 1; QVERIFY_EXCEPTION_THROWN(MatchFunctions(left, right, low), Failure);
            }
        }
        auto changed = body; changed.replace("* 2", "/ 2");
        const auto clones = MatchFunctions(AnalyzeFunctions("l.cpp", "int oldName" + body + " int stable" + body),
            AnalyzeFunctions("r.cpp", "int newName" + changed + " int stable" + changed)); QCOMPARE(clones["renamed"].toInt(), 0);
        auto distantBody = changed; distantBody.replace("return y + x", "return x - y");
        QCOMPARE(MatchFunctions(AnalyzeFunctions("l.cpp", "int oldName" + body), AnalyzeFunctions("r.cpp", "int newName" + distantBody))["renamed"].toInt(), 1);
        QByteArray a, b;
        for (int i = 0; i < 33; ++i) { a += "int old" + QByteArray::number(i) + body; b += "int new" + QByteArray::number(i) + changed; }
        const auto crowded = MatchFunctions(AnalyzeFunctions("l.cpp", a), AnalyzeFunctions("r.cpp", b));
        QCOMPARE(crowded["renamed"].toInt(), 0); QVERIFY(crowded["bodySimilarityLimited"].toBool());
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l.cpp"); r.file2_ = dir.filePath("r.cpp"); write(r.file1_, "int oldName" + body); write(r.file2_, "int newName" + changed);
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto annotated = Execute(r, cancel, false); r.semantic_ = "off"; const auto plain = Execute(r, cancel, false); QCOMPARE(annotated.edits_, plain.edits_);
        for (const auto& document : annotated.semantic_["documents"].toArray()) for (const auto& function : document.toObject()["functions"].toArray()) QVERIFY(!function.toObject().contains("bodySequence"));
    }
    void functionRelationsRandomOrderOracle()
    {
        std::mt19937 rng(0x51a7); std::vector<int> order(40); std::iota(order.begin(), order.end(), 0);
        const auto document = [](const std::vector<int>& Values) {
            QJsonArray functions; for (int value : Values) functions.append(QJsonObject{{"name", QString::number(value)}, {"scope", ""}, {"signature", "signature"}, {"body", "body"}});
            return QJsonObject{{"status", "Complete"}, {"functions", functions}};
        };
        const auto left = document(order);
        for (int trial = 0; trial < 100; ++trial)
        {
            std::shuffle(order.begin(), order.end(), rng); std::vector<int> lengths(order.size(), 1); int longest = 1;
            for (std::size_t i = 0; i < order.size(); ++i) for (std::size_t j = 0; j < i; ++j)
                if (order[j] < order[i]) { lengths[i] = std::max(lengths[i], lengths[j] + 1); longest = std::max(longest, lengths[i]); }
            const auto result = MatchFunctions(left, document(order)); QCOMPARE(result["moved"].toInt(), int(order.size()) - longest);
        }
    }
    void sourceAnalysisSessionAndConsole()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("l.cpp"); request.file2_ = dir.filePath("r.cpp"); request.base_ = dir.filePath("base.cpp");
        write(request.file1_, "int a(){return 1;} int b(){return 2;}"); write(request.file2_, "int b(){return 2;} int a(){return 1;}"); write(request.base_, "int a(){return 0;} int b(){return 2;}");
        request.headless_ = true; const auto cancel = std::make_shared<std::atomic_bool>(false); const auto value = Execute(request, cancel, false);
        QCOMPARE(value.completion_, "Complete"); QCOMPARE(value.semantic_["pairs"].toArray().size(), 3); QCOMPARE(value.semantic_["status"].toString(), "Complete");
        QCOMPARE(value.Json()["sourceAnalysis"], QJsonValue(value.semantic_));
        request.semantic_ = "off"; const auto off = Execute(request, cancel, false);
        QCOMPARE(off.semantic_["status"].toString(), "Disabled"); QCOMPARE(off.edits_, value.edits_); QCOMPARE(off.merged_.text_, value.merged_.text_);
        QVERIFY(!Parse({"hc", "-semantic", "invalid", "-file1", request.file1_, "-file2", request.file2_}, true).error_.isEmpty());
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", request.file1_, "-file2", request.file2_, "-format", "json"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 1);
        const auto report = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
        QCOMPARE(report["sourceAnalysis"].toObject()["pairs"].toArray()[0].toObject()["moved"].toInt(), 1);
    }
    void functionTemplatesAndResourceLimits()
    {
        const auto a = AnalyzeFunctions("a.cpp", "template<class T=int> T f(T x){return x;}\n");
        const auto b = AnalyzeFunctions("b.cpp", "template<class T=long> T f(T x){return x;}\n");
        QCOMPARE(a["status"].toString(), "Complete"); QCOMPARE(a["functions"].toArray()[0].toObject()["begin"].toInt(), 0);
        const auto relation = MatchFunctions(a, b)["relations"].toArray()[0].toObject();
        QCOMPARE(relation["status"].toString(), "Modified"); QCOMPARE(relation["match"].toString(), "UniqueName");
        QByteArray source; for (int i = 0; i < 10001; ++i) source += "int f" + QByteArray::number(i) + "(){return 0;}\n";
        QElapsedTimer timer; timer.start(); const auto limited = AnalyzeFunctions("large.cpp", source);
        QCOMPARE(limited["status"].toString(), "Unavailable"); QVERIFY((QStringList{"FunctionLimit", "TimeLimit"}.contains(limited["reason"].toString())));
        QVERIFY(timer.elapsed() < 5000); qInfo("Semantic 10001-function limit: %lld ms", timer.elapsed());
    }
    void csharpMethodsAndMoves()
    {
        const auto Left = AnalyzeFunctions("a.cs", "class Cart { int Price() { return 3; } int Tax() { return 1; } int Sum() { return 4; } }");
        const auto Right = AnalyzeFunctions("b.cs", "class Cart { int Tax() { return 1; } int Sum() { return 4; } int Price() { return 5; } }");
        QCOMPARE(Left["status"].toString(), "Complete");
        QCOMPARE(Left["functions"].toArray().size(), 3);
        const auto Match = MatchFunctions(Left, Right);
        const auto Price = Match["relations"].toArray().first().toObject();
        QCOMPARE(Price["name"].toString(), "Cart::Price");
        QCOMPARE(Price["right"].toInt(), 2);
        QCOMPARE(Match["modified"].toInt(), 1);
        QVERIFY(Match["moved"].toInt() > 0);
    }
    void semanticWorkerScopesAndTokens()
    {
        const QByteArray source = "namespace space {\nint first(int x) { return x; }\nstruct Type { int second() { return 2; } };\n}\nint space::Type::outside() { return 3; }\n";
        const auto result = AnalyzeFunctions("sample.cpp", source);
        QCOMPARE(result["status"].toString(), "Complete");
        const auto functions = result["functions"].toArray(); QCOMPARE(functions.size(), 3);
        QCOMPARE(functions[0].toObject()["name"].toString(), "space::first");
        QCOMPARE(functions[1].toObject()["name"].toString(), "space::Type::second");
        QCOMPARE(functions[2].toObject()["name"].toString(), "space::Type::outside");
        QCOMPARE(functions[0].toObject()["line"].toInt(), 1);
        const auto normal = AnalyzeFunctions("a.c", "int f(int x){ return x + 1; }")["functions"].toArray()[0].toObject();
        const auto comment = AnalyzeFunctions("b.c", "int /* header */ f(int x) { /*body*/ return x+1; }")["functions"].toArray()[0].toObject();
        QCOMPARE(normal["signature"], comment["signature"]); QCOMPARE(normal["body"], comment["body"]);
        const auto changed = AnalyzeFunctions("b.c", "int f(int x) { return x + 2; }")["functions"].toArray()[0].toObject();
        QCOMPARE(normal["signature"], changed["signature"]); QVERIFY(normal["body"] != changed["body"]);
    }
    void semanticWorkerUnicodeErrorsAndLimits()
    {
        const auto unicode = AnalyzeFunctions("a.cpp", QString::fromUtf8("// 한글😀\nint 함수() { return 1; }\n").toUtf8());
        QCOMPARE(unicode["status"].toString(), "Complete");
        const auto function = unicode["functions"].toArray()[0].toObject();
        QCOMPARE(function["name"].toString(), QString::fromUtf8("함수")); QCOMPARE(function["begin"].toInt(), 14);
        QCOMPARE(AnalyzeFunctions("a.txt", "int f(){}")["status"].toString(), "Unsupported");
        const auto broken = AnalyzeFunctions("a.cpp", "int good() {return 1;}\nint bad( {\n");
        QCOMPARE(broken["status"].toString(), "Partial"); QVERIFY(broken["syntaxErrors"].toBool());
        QCOMPARE(broken["functions"].toArray().size(), 1);
        std::atomic_bool cancel{true}; Budget canceled; canceled.canceled_ = &cancel;
        QCOMPARE(AnalyzeFunctions("a.cpp", "", canceled)["reason"].toString(), "Canceled");
        Budget expired; expired.deadline_ = std::chrono::steady_clock::now();
        QCOMPARE(AnalyzeFunctions("a.cpp", "", expired)["reason"].toString(), "TimeLimit");
        QCOMPARE(AnalyzeFunctions("a.cpp", QByteArray(16 * 1024 * 1024 + 1, ' '))["reason"].toString(), "InputLimit");
        const auto anonymous = AnalyzeFunctions("a.cpp", "namespace { int f() {} } struct { int g() {} } value;");
        QCOMPARE(anonymous["functions"].toArray().size(), 2);
        Budget shortBudget; shortBudget.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
        QCOMPARE(AnalyzeFunctions("a.cpp", QByteArray(1024 * 1024, ' '), shortBudget)["reason"].toString(), "TimeLimit");
        QProcess malformed; malformed.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-internal-worker"});
        QVERIFY(malformed.waitForStarted()); malformed.write("{invalid}"); malformed.closeWriteChannel(); QVERIFY(malformed.waitForFinished());
        QCOMPARE(malformed.exitCode(), 2); QVERIFY(malformed.readAllStandardOutput().isEmpty());
    }
    // One table decides styling, large-text styles and structure-analysis language.
    void compareLanguageDetection()
    {
        const auto id = [](const QString& Path, const QByteArray& Head = {}) { return DetectCompareLanguage(Path, Head).id_; };
        QCOMPARE(id("a.c"), QString("c")); QCOMPARE(id("a.h"), QString("cpp"));
        for (const auto* name : {"a.cc", "a.hh", "a.hxx", "a.inl", "a.ipp", "a.tcc", "a.cppm", "a.c++", "a.H"}) QCOMPARE(id(name), QString("cpp"));
        for (const auto* name : {"a.py", "a.pyw", "a.pyi", "a.py.orig", "a.py~", "a.pyi.bak.tmp"}) QCOMPARE(id(name), QString("python"));
        QCOMPARE(id("tool", "#!/usr/bin/env python3\nprint(1)\n"), QString("python"));
        QCOMPARE(id("tool", "#!/bin/sh\npython x\n"), QString("none"));
        QCOMPARE(id("notes.txt"), QString("none")); QCOMPARE(id(".gitignore"), QString("none"));
        QVERIFY(DetectCompareLanguage("a.cs").structure_); QCOMPARE(DetectCompareLanguage("a.cs").lexer_, QByteArray("cpp"));
        QCOMPARE(CompareLanguageById("bogus").id_, QString("none"));
        auto resolver = ResolveCompareLanguages({"left.cpp", "MERGED"}, {}, "auto");
        QCOMPARE(resolver("MERGED").id_, QString("cpp"));
        resolver = ResolveCompareLanguages({"a.cpp", "b.py", "c"}, {}, "auto"); QCOMPARE(resolver("c").id_, QString("none"));
        resolver = ResolveCompareLanguages({"a.txt", "b.txt"}, {}, "python"); QCOMPARE(resolver("a.txt").id_, QString("python"));
        QCOMPARE(AnalyzeFunctions("a.hh", "int f(){return 1;}")["status"].toString(), QString("Complete"));
        QCOMPARE(AnalyzeFunctions("a.cs", "class C { int f(){return 1;} }")["status"].toString(), QString("Complete"));
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("l.txt"); request.file2_ = dir.filePath("r.txt"); request.headless_ = true;
        write(request.file1_, "def a():\n    return 1\n"); write(request.file2_, "def a():\n    return 2\n");
        QCOMPARE(Parse({"hc", "-file1", request.file1_, "-file2", request.file2_, "-syntax", "python"}, true).request_.syntax_, QString("python"));
        QVERIFY(!Parse({"hc", "-file1", request.file1_, "-file2", request.file2_, "-syntax", "rust"}, true).error_.isEmpty());
        const auto file = dir.filePath("request.json");
        write(file, QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"mode", "compare"}, {"inputs", QJsonObject{{"left", QJsonObject{{"path", request.file1_}}},
            {"right", QJsonObject{{"path", request.file2_}}}}}, {"policy", QJsonObject{{"syntax", "c"}}}}).toJson());
        QCOMPARE(Parse({"hc", "-request", file}, true).request_.syntax_, QString("c"));
        // Structure analysis follows the override: two .txt inputs analyzed as Python.
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        QCOMPARE(Execute(request, cancel, false).semantic_["status"].toString(), QString("Unsupported"));
        request.syntax_ = "python"; const auto python = Execute(request, cancel, false);
        QCOMPARE(python.semantic_["documents"].toArray()[0].toObject()["language"].toString(), QString("python"));
        QCOMPARE(python.semantic_["pairs"].toArray()[0].toObject()["modified"].toInt(), 1);
    }
    // Node budget, deadline and job memory scale with the input; the fixed limits
    // failed every 4 MiB input. An empty request no longer commits a 64 MiB buffer.
    void semanticWorkerLargeInputs()
    {
        QByteArray cpp, python;
        for (int i = 0; cpp.size() < 4 * 1024 * 1024; ++i)
        {
            cpp += "int f" + QByteArray::number(i) + "(int x) {\n";
            for (int j = 0; j < 10; ++j) cpp += "    x = x * 3 + " + QByteArray::number(j) + "; if (x > 100) { x -= 7; }\n";
            cpp += "    return x;\n}\n";
        }
        for (int i = 0; python.size() < 4 * 1024 * 1024; ++i)
        {
            python += "def f" + QByteArray::number(i) + "(x):\n";
            for (int j = 0; j < 10; ++j) python += "    x = x * 3 + " + QByteArray::number(j) + "\n    if x > 100:\n        x -= 7\n";
            python += "    return x\n";
        }
        QElapsedTimer timer; timer.start();
        const auto a = AnalyzeFunctions("big.cpp", cpp); const auto cppMs = timer.restart();
        const auto b = AnalyzeFunctions("big.py", python); const auto pythonMs = timer.elapsed();
        QVERIFY2(a["status"] == "Complete", qPrintable(a["reason"].toString())); QVERIFY2(b["status"] == "Complete", qPrintable(b["reason"].toString()));
        QVERIFY(a["functions"].toArray().size() > 8000); QVERIFY(b["functions"].toArray().size() > 8000);
        qInfo("Semantic 4 MiB: C++ %lld ms, Python %lld ms", cppMs, pythonMs);
        QProcess worker; worker.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-internal-worker"}); QVERIFY(worker.waitForStarted());
        const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(worker.processId())); QVERIFY(handle);
        worker.closeWriteChannel(); QVERIFY(worker.waitForFinished()); WaitForSingleObject(handle, 5000);
        PROCESS_MEMORY_COUNTERS counters{}; counters.cb = sizeof(counters); QVERIFY(K32GetProcessMemoryInfo(handle, &counters, sizeof(counters))); CloseHandle(handle);
        QVERIFY2(counters.PeakPagefileUsage < 32 * 1024 * 1024, qPrintable(QString::number(counters.PeakPagefileUsage)));
    }
    // An incremental analysis equals a fresh analysis of the same text after every edit.
    void sourceTreeIncrementalEquivalence()
    {
        const QList<QPair<QString, QByteArray>> samples{
            {"cpp", "namespace outer {\n// note\ntemplate<class T> T twice(T v) { return v * 2; }\nstruct Box {\n    int value(int x) const { int y = x * 3; y += 4; if (y > 9) { y -= x; } return y; }\n"
                "    static int count() { return 42; }\n};\n}\n#if 0\nint hidden() { return 0; }\n#endif\nint Box_outside(int a, int b) {\n    const char* s = \"text {\";\n"
                "    for (int i = 0; i < a; ++i) { b += i * 7; b -= 1; b ^= 3; b += a; b *= 2; b -= i; b += 9; b -= 4; b += 1; }\n    return a + b;\n}\nauto lambda = [](int q) { return q + 1; };\n"},
            {"c", "#include <stdio.h>\nstatic int add(int a, int b) { return a + b; }\nint main(void) { int x = add(1, 2); /* comment */ printf(\"%d\\n\", x); return 0; }\nvoid empty(void) {}\n"},
            {"python", "import os\n\nclass Box:\n    @staticmethod\n    def value(x):\n        y = x * 2\n        y += x\n        y -= 1\n        y *= x\n        y += 3\n        y -= x\n        y += 2\n        return y\n\n"
                "    def __init__(self):\n        self.v = 1\n\ndef plain(a, b):\n    c = a + b * 3\n    for i in range(10):\n        c += i * 2\n        c -= 1j\n    return c\n\ndef other():\n    return \"\"\"text\n    more\"\"\"\n"}};
        const QList<QByteArray> fragments{"x", " ", "\n", "{", "}", "(", ")", ";", "/*", "*/", "\"", "\"\"\"", "#if 0\n", "#endif\n", "namespace z {", "class W {", "};",
            "    ", "def g():\n    return 1\n", "int h() { return 3; }\n", "1", "return", "@dec\n", "int", ":"};
        std::mt19937 random(0x26102801); qsizetype reused = 0; int steps = 0;
        const auto analyze = [](SourceTree& Tree) {
            try { return Tree.Analyze(std::chrono::steady_clock::now() + std::chrono::seconds(30)); }
            catch (const Failure& error) { return QJsonObject{{"failure", QString::fromStdString(error.code_)}}; }
        };
        for (const auto& [language, original] : samples)
        {
            SourceTree tree(language); tree.Reset(original); auto text = original; analyze(tree);
            for (int step = 0; step < 3400; ++step, ++steps)
            {
                // Long random runs drift into noise; restart from the sample now and then.
                if (step % 60 == 59) { tree.Edit(0, text.size(), original); text = original; }
                const auto begin = qsizetype(random() % std::uint32_t(text.size() + 1)), end = std::min(text.size(), begin + qsizetype(random() % 6));
                const auto bytes = random() % 3 ? fragments[int(random() % std::uint32_t(fragments.size()))] : QByteArray{};
                text.replace(begin, end - begin, bytes); tree.Edit(begin, end, bytes); QCOMPARE(tree.Text(), text);
                const auto incremental = analyze(tree); reused += tree.Reused();
                SourceTree clean(language); clean.Reset(text);
                if (incremental != analyze(clean)) QFAIL(qPrintable(QString("%1 step %2:\n%3").arg(language).arg(step).arg(QString::fromUtf8(text))));
            }
        }
        // Reused digests show that the comparison exercised the incremental path; random
        // fragments often unbalance braces or comments, which changes every later function.
        qInfo("SourceTree equivalence: %d edits, %lld reused digests", steps, qint64(reused)); QVERIFY(reused > steps / 4);
    }
    static QByteArray workerFrame(const QJsonObject& Header, const QByteArray& Body = {})
    {
        const auto header = QJsonDocument(Header).toJson(QJsonDocument::Compact); QByteArray frame(4, '\0');
        qToLittleEndian<quint32>(quint32(header.size()), frame.data()); frame += header;
        QByteArray length(4, '\0'); qToLittleEndian<quint32>(quint32(Body.size()), length.data()); return frame + length + Body;
    }
    static QList<QJsonObject> workerHeaders(QByteArray Output)
    {
        QList<QJsonObject> headers;
        while (Output.size() >= 8)
        {
            const auto header = qFromLittleEndian<quint32>(Output.constData()); if (Output.size() < 8 + qsizetype(header)) break;
            const auto body = qFromLittleEndian<quint32>(Output.constData() + 4 + header);
            headers.append(QJsonDocument::fromJson(Output.mid(4, header)).object()); Output.remove(0, 8 + header + body);
        }
        return headers;
    }
    void residentWorkerFramesAndBounds()
    {
        const auto run = [](const QByteArray& Input) {
            QProcess worker; worker.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-internal-worker-resident"});
            if (!worker.waitForStarted()) return std::pair{-1, QByteArray{}};
            worker.write(Input); worker.closeWriteChannel(); if (!worker.waitForFinished(10000)) worker.kill();
            return std::pair{worker.exitCode(), worker.readAllStandardOutput()};
        };
        const auto nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto [code, output] = run(workerFrame({{"type", "open"}, {"doc", 1}}));
        QCOMPARE(code, 2); QVERIFY(output.isEmpty());
        QByteArray oversized(8, '\0'); qToLittleEndian<quint32>(workerFrameHeaderLimit + 1, oversized.data());
        std::tie(code, output) = run(oversized); QVERIFY(output.isEmpty());
        const QByteArray text = "int f() { return 1; }\n";
        const auto digest = QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
        std::tie(code, output) = run(workerFrame({{"type", "hello"}, {"schema", 1}, {"nonce", nonce}}) +
            workerFrame({{"type", "analyze"}, {"requestId", 1}, {"doc", 7}, {"revision", 1}}) +
            workerFrame({{"type", "open"}, {"doc", 7}, {"revision", 1}, {"language", "cpp"}, {"digest", QString(64, '0')}}, text) +
            workerFrame({{"type", "analyze"}, {"requestId", 2}, {"doc", 7}, {"revision", 1}}) +
            workerFrame({{"type", "open"}, {"doc", 7}, {"revision", 1}, {"language", "cpp"}, {"digest", digest}}, text) +
            workerFrame({{"type", "edit"}, {"doc", 7}, {"baseRevision", 1}, {"revision", 2}, {"begin", 17}, {"end", 18}, {"digest", "bad"}}, "2") +
            workerFrame({{"type", "analyze"}, {"requestId", 3}, {"doc", 7}, {"revision", 2}}) +
            workerFrame({{"type", "open"}, {"doc", 7}, {"revision", 3}, {"language", "cpp"}, {"digest", digest}}, text) +
            workerFrame({{"type", "analyze"}, {"requestId", 4}, {"doc", 7}, {"revision", 3}}) + workerFrame({{"type", "shutdown"}}));
        QCOMPARE(code, 0); const auto headers = workerHeaders(output); QCOMPARE(headers.size(), 5);
        QCOMPARE(headers[0]["type"].toString(), QString("ready")); QCOMPARE(headers[0]["nonce"].toString(), nonce);
        // Unknown document, a wrong open digest and a wrong edit digest all ask the host to resend.
        for (int i = 1; i <= 3; ++i) { QCOMPARE(headers[i]["type"].toString(), QString("resync")); QCOMPARE(headers[i]["requestId"].toInt(), i); }
        QCOMPARE(headers[4]["type"].toString(), QString("analyzed")); QCOMPARE(headers[4]["requestId"].toInt(), 4);
    }
    // Unchanged inputs are answered from the last result; an edit sends one range and
    // reuses the digests of the untouched functions.
    void residentWorkerReusesUnchangedInputs()
    {
        QByteArray left; for (int i = 0; i < 400; ++i) left += "int f" + QByteArray::number(i) + "(int x) { int y = x * 3; y += " + QByteArray::number(i) + "; return y; }\n";
        auto right = left; right.replace("y += 7;", "y += 77;");
        const auto& cpp = CompareLanguageById("cpp"); const auto reserved = ProcessControllerMemory()->Reserved();
        auto documents = std::make_unique<SourceDocuments>(); const auto before = ResidentSourceWorkerStats();
        const auto first = documents->Analyze(0, cpp, left, Budget{}); const auto second = documents->Analyze(1, cpp, right, Budget{});
        QCOMPARE(first["status"].toString(), QString("Complete")); QCOMPARE(first["functions"], AnalyzeFunctionsAs(cpp, left)["functions"]);
        const auto opened = ResidentSourceWorkerStats(); QCOMPARE(opened.opens_ - before.opens_, std::uint64_t(2)); QVERIFY(ResidentSourceWorkerRunningForTesting());
        auto edited = left; edited.insert(edited.indexOf("int f200"), "int added(int z) { return z; }\n");
        const auto again = documents->Analyze(0, cpp, edited, Budget{}); const auto unchanged = documents->Analyze(1, cpp, right, Budget{});
        QCOMPARE(again["functions"], AnalyzeFunctionsAs(cpp, edited)["functions"]); QCOMPARE(unchanged, second);
        const auto after = ResidentSourceWorkerStats();
        QCOMPARE(after.edits_ - opened.edits_, std::uint64_t(1)); QCOMPARE(after.cached_ - opened.cached_, std::uint64_t(1)); QCOMPARE(after.opens_, opened.opens_);
        QVERIFY(after.reused_ - opened.reused_ >= 399);
        // The worker and its memory reservation exist only while a window holds documents.
        documents.reset(); QTRY_VERIFY(!ResidentSourceWorkerRunningForTesting()); QCOMPARE(ProcessControllerMemory()->Reserved(), reserved);
    }
    void residentWorkerRestartAndCrashLimit()
    {
        const auto& cpp = CompareLanguageById("cpp"); SourceDocuments documents; QByteArray text = "int a() { return 1; }\n";
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["status"].toString(), QString("Complete"));
        const auto starts = ResidentSourceWorkerStats().starts_;
        KillResidentSourceWorkerForTesting(); text += "int b() { return 2; }\n";
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["functions"].toArray().size(), 2);
        QCOMPARE(ResidentSourceWorkerStats().starts_, starts + 1);
        // A text that ends the worker twice is not sent a third time.
        FailResidentSourceRequestsForTesting(2); text += "int c() { return 3; }\n";
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["reason"].toString(), QString("WorkerFailure"));
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["reason"].toString(), QString("WorkerFailure"));
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["reason"].toString(), QString("WorkerCrashRepeated"));
        text += "int d() { return 4; }\n";
        QCOMPARE(documents.Analyze(0, cpp, text, Budget{})["functions"].toArray().size(), 4);
    }
    void residentWorkerCancelAndDeadline()
    {
        QByteArray big;
        for (int i = 0; big.size() < 6 * 1024 * 1024; ++i)
        { big += "int f" + QByteArray::number(i) + "(int x) {\n"; for (int j = 0; j < 10; ++j) big += "    x = x * 3 + " + QByteArray::number(j) + "; if (x > 100) { x -= 7; }\n"; big += "    return x;\n}\n"; }
        const auto& cpp = CompareLanguageById("cpp"); SourceDocuments documents;
        std::atomic_bool cancel{false}; Budget budget; budget.canceled_ = &cancel; budget.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); cancel = true; });
        QElapsedTimer timer; timer.start(); const auto canceled = documents.Analyze(0, cpp, big, budget); const auto elapsed = timer.elapsed(); stopper.join();
        QCOMPARE(canceled["reason"].toString(), QString("Canceled")); qInfo("Resident cancel returned %lld ms after the request (cancel at 300 ms)", elapsed);
        QVERIFY(elapsed < 1300);
        // The worker survives a cooperative cancel and answers the next request.
        QCOMPARE(documents.Analyze(1, cpp, "int z() { return 0; }\n", Budget{})["status"].toString(), QString("Complete"));
        Budget expired; expired.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        QCOMPARE(documents.Analyze(0, cpp, big + "int tail() { return 1; }\n", expired)["reason"].toString(), QString("TimeLimit"));
    }
    void overviewDocumentGeometryAndLimits()
    {
        const auto Document = BuildOverviewDocument("  abc\r\n\t한글e\xcc\x81\rblank\n  \nend");
        QCOMPARE(Document.lines_, std::size_t(5));
        QCOMPARE(Document.At(0), (OverviewStroke{2, 5}));
        QCOMPARE(Document.At(1), (OverviewStroke{8, 13}));
        QCOMPARE(Document.At(2), (OverviewStroke{0, 5}));
        QCOMPARE(Document.At(3), OverviewStroke{});
        QCOMPARE(Document.At(4), (OverviewStroke{0, 3}));
        QCOMPARE(Document.At(5), OverviewStroke{});
        QVERIFY(BuildOverviewDocument("").strokes_.empty());
        QCOMPARE(BuildOverviewDocument(std::string(10000, 'x')).At(0).end_, std::uint16_t(128));
        std::string Large; Large.reserve(8'000'000);
        for (int Line = 0; Line < 100000; ++Line) Large += "    target_link_libraries(HyperCompare PRIVATE Qt6::Widgets)\r\n";
        QElapsedTimer Timer; Timer.start(); const auto Summary = BuildOverviewDocument(Large);
        QCOMPARE(Summary.lines_, std::size_t(100000)); QCOMPARE(Summary.strokes_.size(), std::size_t(4096));
        QCOMPARE(Summary.At(99999).indent_, std::uint16_t(4));
        qInfo("Minimap 100000 source lines: %lld us, %zu geometry bytes", Timer.nsecsElapsed() / 1000, Summary.strokes_.size() * sizeof(OverviewStroke));
        std::atomic_bool Canceled{true}; Budget Limits; Limits.canceled_ = &Canceled;
        QVERIFY_EXCEPTION_THROWN(BuildOverviewDocument(Large, Limits), Failure);
    }
    void overviewTypesAndBoundaries()
    {
        const auto insertion = AlignmentMap::Build(0, 3, {{0, 0, 0, 3, {}}});
        const auto aligned = BuildOverviewRaster(insertion, 4, true);
        QCOMPARE(aligned.rows_, (std::array<std::size_t, 2>{4, 4}));
        QCOMPARE(aligned.bands_[0], (std::vector<std::uint8_t>{Gap, Gap, Gap, 0}));
        QCOMPARE(aligned.bands_[1], (std::vector<std::uint8_t>{Added, Added, Added, 0}));
        const auto plain = BuildOverviewRaster(insertion, 4, false);
        QCOMPARE(plain.rows_, (std::array<std::size_t, 2>{1, 4}));
        QCOMPARE(plain.bands_[0], (std::vector<std::uint8_t>{Gap, 0, 0, 0}));
        const auto deletion = BuildOverviewRaster(AlignmentMap::Build(3, 0, {{0, 3, 0, 0, {}}}), 4, true);
        QCOMPARE(deletion.bands_[0], (std::vector<std::uint8_t>{Removed, Removed, Removed, 0}));
        QCOMPARE(deletion.bands_[1], aligned.bands_[0]);
        const auto unequal = BuildOverviewRaster(AlignmentMap::Build(2, 3, {{0, 2, 0, 3, {}}}), 4, true);
        QCOMPARE(unequal.bands_[0], (std::vector<std::uint8_t>{Modified, Modified, Gap, 0}));
        QCOMPARE(unequal.bands_[1], (std::vector<std::uint8_t>{Modified, Modified, Modified, 0}));
        const auto mixed = BuildOverviewRaster(AlignmentMap::Build(2, 2, {{0, 1, 0, 0, {}}, {2, 2, 1, 2, {}}}), 1, false);
        QCOMPARE(mixed.bands_[0], (std::vector<std::uint8_t>{Removed | Gap}));
        QCOMPARE(mixed.bands_[1], (std::vector<std::uint8_t>{Added | Gap}));
        const auto empty = BuildOverviewRaster(AlignmentMap::Build(0, 0, {}), 1, true);
        QCOMPARE(empty.rows_[0], std::size_t(1)); QCOMPARE(empty.bands_[0], (std::vector<std::uint8_t>{0}));
        QVERIFY(BuildOverviewRaster(insertion, 0, true).bands_[0].empty());
    }
    void overviewProjectionCoverage()
    {
        std::mt19937 rng(0x0be71e);
        for (int trial = 0; trial < 1000; ++trial)
        {
            std::string a, b;
            for (auto n = rng() % 15; n > 0; --n) a += std::string(1, char('a' + rng() % 5)) + '\n';
            for (auto n = rng() % 15; n > 0; --n) b += std::string(1, char('a' + rng() % 5)) + '\n';
            const auto map = AlignmentMap::Build(SplitLines(a).size(), SplitLines(b).size(), Diff(a, b));
            const std::size_t pixels = 1 + rng() % 30;
            for (bool align : {false, true})
            {
                const auto raster = BuildOverviewRaster(map, pixels, align);
                for (unsigned side = 0; side < 2; ++side)
                {
                    struct Span { std::size_t first, last; std::uint8_t kind; };
                    std::vector<Span> spans;
                    for (const auto& run : map.Runs())
                    {
                        if (!run.changed_) continue;
                        const auto own = run.end_[side] - run.begin_[side], other = run.end_[1 - side] - run.begin_[1 - side];
                        const auto begin = align ? run.rowBegin_ : run.begin_[side];
                        if (own) spans.push_back({begin, begin + own, std::uint8_t(other ? Modified : side ? Added : Removed)});
                        if (own < other) spans.push_back({begin + own, align ? run.rowEnd_ : begin + own, Gap});
                    }
                    // Independent interval-intersection oracle for every bin.
                    for (std::size_t p = 0; p < pixels; ++p)
                    {
                        std::uint8_t expected = 0; const auto rows = raster.rows_[side];
                        for (const auto& span : spans)
                        {
                            const bool overlaps = span.first == span.last ? span.first * pixels / rows == p :
                                span.first * pixels < (p + 1) * rows && p * rows < span.last * pixels;
                            if (overlaps) expected |= span.kind;
                        }
                        QCOMPARE(raster.bands_[side][p], expected);
                    }
                }
            }
        }
    }
    void overviewLargeMapBoundedRaster()
    {
        std::vector<Edit> edits;
        for (std::size_t line = 0; line < 200000; line += 2) edits.push_back({line, line + 1, line, line + 1, {}});
        const auto map = AlignmentMap::Build(200000, 200000, edits);
        QElapsedTimer timer; timer.start(); const auto raster = BuildOverviewRaster(map, 1000000, true);
        QCOMPARE(raster.bands_[0].size(), std::size_t(4096)); QCOMPARE(raster.bands_[1].size(), std::size_t(4096));
        QCOMPARE(raster.rows_[0], std::size_t(200001));
        for (auto flags : raster.bands_[0]) QCOMPARE(flags, std::uint8_t(Modified));
        qInfo("Overview 100000 changes: %lld us, %zu output bins", timer.nsecsElapsed() / 1000, raster.bands_[0].size() + raster.bands_[1].size());
    }
    void inlineRangesUnicodeAndLineEndings()
    {
        const std::string a = "head\r\naXbcYd\r\n한글😀 끝\r\ntail\n", b = "head\r\naQbcRd\r\n한굴😃 끝\r\ntail\n";
        const auto diff = BuildInlineDiff(a, b, Diff(a, b));
        const std::vector<ByteRange> expected{{7, 8}, {10, 11}, {17, 24}};
        QCOMPARE(diff.ranges_[0], expected); QCOMPARE(diff.ranges_[1], expected);
        QCOMPARE(diff.pairedLines_, std::size_t(2)); QCOMPARE(diff.skippedLines_, std::size_t(0));
        const auto insert = BuildInlineDiff("ab", "a한😀b", Diff("ab", "a한😀b"));
        QVERIFY(insert.ranges_[0].empty()); QCOMPARE(insert.ranges_[1], (std::vector<ByteRange>{{1, 8}}));
        const auto remove = BuildInlineDiff("a한😀b", "ab", Diff("a한😀b", "ab"));
        QCOMPARE(remove.ranges_[0], insert.ranges_[1]); QVERIFY(remove.ranges_[1].empty());
        for (const auto& [left, right] : std::vector<std::pair<std::string, std::string>>{
            {"x\r\ny\r", "x\ny\n"}, {"\r\n", "\n"}, {"x", "x\n"}, {"", "new\n"}, {"old", ""}, {"", ""}})
        {
            const auto endings = BuildInlineDiff(left, right, Diff(left, right));
            QVERIFY(endings.ranges_[0].empty()); QVERIFY(endings.ranges_[1].empty());
            QCOMPARE(endings.skippedLines_, std::size_t(0));
        }
        // Only ordinal pairs in a replacement block receive character ranges.
        const auto unequal = BuildInlineDiff("aX\nbY\n", "aQ\nbR\ncS\n", {{0, 2, 0, 3, {}}});
        QCOMPARE(unequal.pairedLines_, std::size_t(2));
        QCOMPARE(unequal.ranges_[1], (std::vector<ByteRange>{{1, 2}, {4, 5}}));
    }
    void inlineGraphemeClustersRemainWhole()
    {
        const std::vector<std::pair<std::string, std::string>> cases{
            {"e\xcc\x81", "e\xcc\x80"}, {"e\xcc\x81", "é"},
            {"👩‍💻", "👨‍💻"}, {"👍🏻", "👍🏿"}, {"🇰🇷", "🇯🇵"},
            {"\xe1\x84\x80\xe1\x85\xa1", "\xe1\x84\x80\xe1\x85\xa2"},
            {"1️⃣", "2️⃣"}, {"☀️", "☀"}, {"a\xcc\x81\xcc\x88", "a\xcc\x81"}};
        for (const auto& [a, b] : cases)
        {
            const auto left = "prefix " + a + " suffix\r\n", right = "prefix " + b + " suffix\n";
            const auto compared = BuildInlineDiff(left, right, Diff(left, right));
            QCOMPARE(compared.skippedLines_, std::size_t(0));
            QCOMPARE(compared.ranges_[0], (std::vector<ByteRange>{{7, 7 + a.size()}}));
            QCOMPARE(compared.ranges_[1], (std::vector<ByteRange>{{7, 7 + b.size()}}));
            const auto inserted = BuildInlineDiff("x y", "x " + a + "y", {{0, 1, 0, 1, {}}});
            QVERIFY(inserted.ranges_[0].empty());
            QCOMPARE(inserted.ranges_[1], (std::vector<ByteRange>{{2, 2 + a.size()}}));
        }
        // Regression: prior flag + intervening emoji must reset RI pairing.
        const std::string flagPrefix = "🇰🇷😀";
        const auto flags = BuildInlineDiff(flagPrefix + "🇰🇷🇰🇷", flagPrefix + "🇯🇵🇰🇷", {{0, 1, 0, 1, {}}});
        QCOMPARE(flags.ranges_[0], (std::vector<ByteRange>{{flagPrefix.size(), flagPrefix.size() + 8}}));
        QCOMPARE(flags.ranges_[1], flags.ranges_[0]);
        // Attaching a combining mark replaces the whole preceding grapheme.
        const auto attached = BuildInlineDiff("a", "a\xcc\x81", {{0, 1, 0, 1, {}}});
        QCOMPARE(attached.ranges_[0], (std::vector<ByteRange>{{0, 1}}));
        QCOMPARE(attached.ranges_[1], (std::vector<ByteRange>{{0, 3}}));
        const auto deleted = BuildInlineDiff("👩‍💻", "", {{0, 1, 0, 0, {}}});
        QVERIFY(deleted.ranges_[0].empty()); // Whole-line removal has no paired line.
    }
    void inlineRandomizedCommonSubsequence()
    {
        std::mt19937 rng(0x1a11ce);
        const std::vector<std::string> alphabet{"a", "b", "c", "한", "😀", "e\xcc\x81", "👩‍💻", "👍🏻", "🇰🇷", "가"};
        for (int iteration = 0; iteration < 1500; ++iteration)
        {
            std::array<std::string, 2> texts;
            std::array<std::vector<std::string_view>, 2> clusters;
            std::array<std::vector<std::size_t>, 2> boundaries;
            for (std::size_t side = 0; side < 2; ++side)
            {
                for (auto n = rng() % 24; n > 0; --n)
                {
                    const auto& token = alphabet[rng() % alphabet.size()];
                    boundaries[side].push_back(texts[side].size()); texts[side] += token;
                    clusters[side].push_back(token);
                }
                boundaries[side].push_back(texts[side].size());
            }
            // Explicit one-line pairing includes empty sides, unlike a whole-line insertion.
            const std::array<std::string, 2> lines{texts[0] + '\n', texts[1] + '\n'};
            const auto diff = BuildInlineDiff(lines[0], lines[1], {{0, 1, 0, 1, {}}});
            QCOMPARE(diff.skippedLines_, std::size_t(0));
            std::array<std::string, 2> common;
            std::size_t commonClusters = 0;
            for (std::size_t side = 0; side < 2; ++side)
            {
                std::size_t previous = 0;
                for (const auto& range : diff.ranges_[side])
                {
                    QVERIFY(range.begin_ >= previous && range.begin_ < range.end_ && range.end_ <= texts[side].size());
                    for (auto offset : {range.begin_, range.end_})
                        QVERIFY(std::binary_search(boundaries[side].begin(), boundaries[side].end(), offset));
                    common[side] += texts[side].substr(previous, range.begin_ - previous); previous = range.end_;
                }
                common[side] += texts[side].substr(previous);
            }
            QCOMPARE(common[0], common[1]);
            for (std::size_t pos = 0; pos < common[0].size(); ++commonClusters)
            {
                const auto token = std::find_if(alphabet.begin(), alphabet.end(), [&](const auto& Value) { return common[0].compare(pos, Value.size(), Value) == 0; });
                QVERIFY(token != alphabet.end()); pos += token->size();
            }
            // Word anchors can deliberately choose a shorter character subsequence.
            QVERIFY(commonClusters <= lcs(clusters[0], clusters[1]));
        }
    }
    void inlineWordAnchorsAndRefinement()
    {
        const auto swapped = BuildInlineDiff("alpha beta", "beta alpha", {{0, 1, 0, 1, {}}});
        QCOMPARE(swapped.ranges_[0], (std::vector<ByteRange>{{0, 6}}));
        QCOMPARE(swapped.ranges_[1], (std::vector<ByteRange>{{4, 10}}));
        const auto punctuation = BuildInlineDiff("alpha(beta)", "beta(alpha)", {{0, 1, 0, 1, {}}});
        QCOMPARE(punctuation.ranges_[0], (std::vector<ByteRange>{{0, 6}}));
        QCOMPARE(punctuation.ranges_[1], (std::vector<ByteRange>{{4, 10}}));
        const auto renamed = BuildInlineDiff("value = item_count + 10;", "value = item_total + 20;", {{0, 1, 0, 1, {}}});
        QVERIFY(!renamed.ranges_[0].empty());
        for (const auto& range : renamed.ranges_[0]) QVERIFY(range.begin_ >= 13); // common item_ prefix is retained
        const auto repeated = BuildInlineDiff("repeat repeat one", "repeat repeat two", {{0, 1, 0, 1, {}}});
        for (const auto& range : repeated.ranges_[0]) QVERIFY(range.begin_ >= 14);
        const auto unicode = BuildInlineDiff("한글 식별자", "식별자 한글", {{0, 1, 0, 1, {}}});
        QCOMPARE(unicode.ranges_[0], (std::vector<ByteRange>{{0, 7}}));
        QCOMPARE(unicode.ranges_[1], (std::vector<ByteRange>{{9, 16}}));
        // A single identifier still uses the exact grapheme LCS oracle.
        std::mt19937 rng(0x70ad);
        for (int trial = 0; trial < 500; ++trial)
        {
            std::string a, b; for (int i = 0; i < 24; ++i) { a += char('a' + rng() % 4); b += char('a' + rng() % 4); }
            const auto diff = BuildInlineDiff(a, b, {{0, 1, 0, 1, {}}}); std::size_t retained = a.size();
            for (const auto& range : diff.ranges_[0]) retained -= range.end_ - range.begin_;
            Lines aa, bb; for (std::size_t i = 0; i < a.size(); ++i) { aa.push_back(std::string_view(a).substr(i, 1)); bb.push_back(std::string_view(b).substr(i, 1)); }
            QCOMPARE(retained, lcs(aa, bb));
        }
        const std::string middle = " stable_word ";
        const auto split = BuildInlineDiff(std::string(300, 'x') + middle + std::string(300, 'u'),
            std::string(300, 'y') + middle + std::string(300, 'v'), {{0, 1, 0, 1, {}}});
        QCOMPARE(split.skippedLines_, std::size_t(0)); QCOMPARE(split.cells_, std::uint64_t(181202));
        QCOMPARE(split.ranges_[0], (std::vector<ByteRange>{{0, 300}, {300 + middle.size(), 600 + middle.size()}}));
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        write(r.file1_, "alpha beta\n"); write(r.file2_, "beta alpha\n");
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto gui = Execute(r, cancel, false);
        QVERIFY(gui.pairViews_[0]); QCOMPARE(gui.pairViews_[0]->inline_.ranges_, swapped.ranges_);
        r.headless_ = true; const auto cli = Execute(r, cancel, false);
        QCOMPARE(gui.Json(), cli.Json()); QCOMPARE(gui.edits_, cli.edits_); QCOMPARE(gui.merged_.text_, cli.merged_.text_);
        std::string a, b;
        for (int i = 0; i < 10; ++i)
        {
            const auto anchor = " anchor_" + std::to_string(i) + " ";
            a += std::string(200, 'x') + anchor; b += std::string(200, 'y') + anchor;
        }
        const auto bounded = BuildInlineDiff(a, b, {{0, 1, 0, 1, {}}});
        QCOMPARE(bounded.skippedLines_, std::size_t(1)); QVERIFY(bounded.ranges_[0].empty()); QVERIFY(bounded.cells_ <= 262144);
    }
    void inlineBudgetsAndCancellation()
    {
        const auto run = [](const std::string& A, const std::string& B, const Budget& Limits = Budget{}) {
            return BuildInlineDiff(A, B, {{0, SplitLines(A).size(), 0, SplitLines(B).size(), {}}}, Limits);
        };
        const auto huge = run(std::string(16385, 'a'), std::string(16385, 'b'));
        QCOMPARE(huge.skippedLines_, std::size_t(1)); QCOMPARE(huge.cells_, std::uint64_t(0));
        const auto dense = run(std::string(1000, 'a'), std::string(1000, 'b'));
        QCOMPARE(dense.skippedLines_, std::size_t(1)); QVERIFY(dense.ranges_[0].empty());
        Budget low; low.steps_ = 0;
        QCOMPARE(run("abc", "xyz", low).skippedLines_, std::size_t(1));
        low = {}; low.traceBytes_ = 1;
        QCOMPARE(run("abc", "xyz", low).skippedLines_, std::size_t(1));
        low = {}; low.deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        QCOMPARE(run("abc", "xyz", low).skippedLines_, std::size_t(1));
        std::atomic_bool cancel{true}; low = {}; low.canceled_ = &cancel;
        QVERIFY_EXCEPTION_THROWN(run("a", "b", low), Failure);
        QVERIFY_EXCEPTION_THROWN(BuildInlineDiff("a", "b", {{0, 2, 0, 1, {}}}), Failure);
        std::string a, b;
        for (int i = 0; i < 5000; ++i) { a += "a\n"; b += "b\n"; }
        auto many = run(a, b); QCOMPARE(many.pairedLines_, std::size_t(5000)); QCOMPARE(many.skippedLines_, std::size_t(904));
        QCOMPARE(many.ranges_[0].size(), std::size_t(4096));
        a.clear(); b.clear();
        for (int i = 0; i < 40; ++i) { a += std::string(400, 'a') + '\n'; b += std::string(400, 'b') + '\n'; }
        QElapsedTimer timer; timer.start(); const auto bounded = run(a, b);
        QVERIFY(bounded.cells_ <= 4'000'000); QVERIFY(bounded.skippedLines_ > 0);
        qInfo("Inline dense corpus: %lld ms, %llu cells, %zu skipped pairs", timer.elapsed(), bounded.cells_, bounded.skippedLines_);
        // A pair is either complete or omitted when the output-range cap is hit.
        a.clear(); b.clear();
        for (int i = 0; i < 900; ++i) { for (int j = 0; j < 20; ++j) { a += "Xa"; b += "Ya"; } a += '\n'; b += '\n'; }
        const auto fragmented = run(a, b);
        QCOMPARE(fragmented.ranges_[0].size() + fragmented.ranges_[1].size(), std::size_t(32760));
        QCOMPARE(fragmented.ranges_[0].size(), fragmented.ranges_[1].size()); QVERIFY(fragmented.skippedLines_ > 0);
    }
    void inlineRuntimePresentationOnly()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        write(r.file1_, "same\naXb\n"); write(r.file2_, "same\naYb\n");
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto gui = Execute(r, canceled, false); QCOMPARE(gui.completion_, QString("Complete"));
        QVERIFY(gui.pairViews_[0]); QCOMPARE(gui.pairViews_[0]->inline_.ranges_[0], (std::vector<ByteRange>{{6, 7}}));
        r.headless_ = true; const auto cli = Execute(r, canceled, false);
        QVERIFY(!cli.pairViews_[0]); QCOMPARE(cli.Json(), gui.Json());
        r.headless_ = false; write(r.file1_, QByteArray(20000, 'a')); write(r.file2_, QByteArray(20000, 'b'));
        const auto limited = Execute(r, canceled, false);
        QCOMPARE(limited.completion_, QString("Complete")); QCOMPARE(limited.exitCode_, 1);
        QCOMPARE(limited.pairViews_[0]->inline_.skippedLines_, std::size_t(1)); QVERIFY(!limited.edits_.empty());
    }
    void similarLineAlignmentAndInlineRanges()
    {
        const std::string a = "head\nalpha_value = 1;\nomega_counter = 2;\ntail\n";
        const std::string b = "head\n// new log\nalpha_value = 9;\n// keep inserted\nomega_counter = 8;\ntail\n";
        const auto edits = Diff(a, b); QCOMPARE(edits.size(), std::size_t(1));
        const auto ordinary = AlignmentMap::Build(4, 6, edits); const auto map = ordinary.WithSimilarLines(a, b);
        QVERIFY(map.HasSimilarLines()); QCOMPARE(map.RowCount(), std::size_t(6));
        QCOMPARE(map.DisplayRow(0, 1), std::size_t(2)); QCOMPARE(map.DisplayRow(0, 2), std::size_t(4));
        QVERIFY(!map.LineAtRow(0, 1)); QVERIFY(!map.LineAtRow(0, 3));
        QCOMPARE(map.MapLine(0, 1), std::size_t(2)); QCOMPARE(map.MapLine(1, 4), std::size_t(2));
        for (unsigned side = 0; side < 2; ++side) for (std::size_t line = 0; line < map.LineCount(side); ++line)
            QCOMPARE(map.LineAtRow(side, map.DisplayRow(side, line)), std::optional<std::size_t>(line));
        const auto decorated = BuildInlineDiff(a, b, edits, {}, &map);
        QCOMPARE(decorated.pairedLines_, std::size_t(2)); QCOMPARE(decorated.skippedLines_, std::size_t(0));
        QCOMPARE(decorated.ranges_[0], (std::vector<ByteRange>{{a.find('1'), a.find('1') + 1}, {a.find('2'), a.find('2') + 1}}));
        QCOMPARE(decorated.ranges_[1], (std::vector<ByteRange>{{b.find('9'), b.find('9') + 1}, {b.find('8'), b.find('8') + 1}}));
        const auto reverse = AlignmentMap::Build(6, 4, Diff(b, a)).WithSimilarLines(b, a);
        QVERIFY(reverse.HasSimilarLines()); QCOMPARE(reverse.DisplayRow(1, 2), map.DisplayRow(0, 2));
        Budget low; low.steps_ = 0; QVERIFY(!ordinary.WithSimilarLines(a, b, low).HasSimilarLines());
        low = {}; low.deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        QVERIFY(!ordinary.WithSimilarLines(a, b, low).HasSimilarLines());
        std::atomic_bool canceled{true}; low = {}; low.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(ordinary.WithSimilarLines(a, b, low), Failure);
        QVERIFY_EXCEPTION_THROWN(ordinary.WithSimilarLines("wrong", b), Failure);
        const std::string repeated = "repeat_value = 1;\nrepeat_value = 1;\n", changed = "extra\nrepeat_value = 2;\nrepeat_value = 2;\n";
        QVERIFY(!AlignmentMap::Build(2, 3, Diff(repeated, changed)).WithSimilarLines(repeated, changed).HasSimilarLines());
        std::string largeA, largeB = "inserted\n";
        for (int i = 0; i < 129; ++i) { largeA += "field = 1;\n"; largeB += "field = 2;\n"; }
        QVERIFY(!AlignmentMap::Build(129, 130, Diff(largeA, largeB)).WithSimilarLines(largeA, largeB).HasSimilarLines());
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        write(request.file1_, QByteArray::fromStdString(a)); write(request.file2_, QByteArray::fromStdString(b));
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto gui = Execute(request, cancel, false);
        QVERIFY(gui.pairViews_[0]->alignment_->HasSimilarLines()); QCOMPARE(gui.pairViews_[0]->inline_.ranges_, decorated.ranges_);
        request.headless_ = true; const auto cli = Execute(request, cancel, false); QCOMPARE(gui.Json(), cli.Json()); QCOMPARE(gui.edits_, cli.edits_);
        request.headless_ = false; const auto buffers = CompareOpenBuffers(request, gui, {QByteArray::fromStdString(a), QByteArray::fromStdString(b)}, {});
        QCOMPARE(buffers.completion_, QString("Complete")); QVERIFY(buffers.pairViews_[0]->alignment_->HasSimilarLines());
    }
    void alignmentBoundaries()
    {
        const std::string left = "a\r\nkeep\nz", right = "prefix\na\r\ninsert\nkeep\nZ\nend";
        const auto map = AlignmentMap::Build(3, 6, Diff(left, right));
        QCOMPARE(map.MapLine(0, 0), std::size_t(1)); QCOMPARE(map.MapLine(0, 1), std::size_t(3));
        QCOMPARE(map.MapLine(0, 2), std::size_t(4)); QCOMPARE(map.MapLine(0, 3), std::size_t(6));
        QCOMPARE(map.MapLine(1, 0), std::size_t(0)); QCOMPARE(map.MapLine(1, 2), std::size_t(1));
        QCOMPARE(map.MapLine(1, 5), std::size_t(2)); QCOMPARE(map.MapLine(1, 6), std::size_t(3));
        const auto empty = AlignmentMap::Build(0, 0, {}); QVERIFY(empty.Runs().empty()); QCOMPARE(empty.MapLine(0, 0), std::size_t(0));
        const auto inserted = AlignmentMap::Build(0, 3, Diff("", left));
        QCOMPARE(inserted.MapLine(0, 0), std::size_t(3)); QCOMPARE(inserted.MapLine(1, 1), std::size_t(0));
        const auto deleted = AlignmentMap::Build(3, 0, Diff(left, ""));
        QCOMPARE(deleted.MapLine(0, 2), std::size_t(0)); QCOMPARE(deleted.MapLine(1, 0), std::size_t(3));
        const auto eof = AlignmentMap::Build(1, 2, Diff("keep\n", "keep\nextra\n"));
        QCOMPARE(eof.MapLine(0, 0), std::size_t(0)); QCOMPARE(eof.MapLine(0, 1), std::size_t(2));
        QVERIFY_EXCEPTION_THROWN(map.MapLine(2, 0), Failure);
    }
    void alignmentDisplayRows()
    {
        const auto map = AlignmentMap::Build(4, 7, Diff("a\nb\nc\nz\n", "prefix\na\nB\nC\nD\nz\ntail"));
        QCOMPARE(map.RowCount(), std::size_t(7));
        const std::array<std::size_t, 5> rows{1, 2, 3, 5, 7};
        for (std::size_t line = 0; line < rows.size(); ++line) QCOMPARE(map.DisplayRow(0, line), rows[line]);
        for (const auto row : {0u, 4u, 6u, 7u}) QVERIFY(!map.LineAtRow(0, row));
        QCOMPARE(*map.LineAtRow(0, 3), std::size_t(2));
        QVERIFY_EXCEPTION_THROWN(map.DisplayRow(0, 5), Failure);
        QVERIFY_EXCEPTION_THROWN(map.DisplayRow(2, 0), Failure);
        QVERIFY_EXCEPTION_THROWN(map.LineAtRow(2, 0), Failure);
        const auto empty = AlignmentMap::Build(0, 0, {});
        QCOMPARE(empty.RowCount(), std::size_t(0)); QCOMPARE(empty.DisplayRow(1, 0), std::size_t(0)); QVERIFY(!empty.LineAtRow(0, 0));
        const auto large = AlignmentMap::Build(1, 300000, {{1, 1, 1, 300000, {}}});
        QCOMPARE(large.Runs().size(), std::size_t(2)); QCOMPARE(large.RowCount(), std::size_t(300000));
        QVERIFY(!large.LineAtRow(0, 290000)); QCOMPARE(*large.LineAtRow(1, 290000), std::size_t(290000));
    }
    void alignmentRandomCorrespondence()
    {
        std::mt19937 random(10959);
        for (int trial = 0; trial < 4000; ++trial)
        {
            std::string left, right;
            for (auto* text : {&left, &right})
            {
                const auto count = random() % 24;
                for (unsigned i = 0; i < count; ++i) { *text += char('a' + random() % 8); *text += random() % 3 ? "\n" : "\r\n"; }
                if (!text->empty() && random() % 2) text->pop_back();
            }
            const auto a = SplitLines(left), b = SplitLines(right); const auto edits = Diff(left, right);
            const auto map = AlignmentMap::Build(a.size(), b.size(), edits);
            QVERIFY(map.Runs().size() <= edits.size() * 2 + 1);
            for (unsigned side = 0; side < 2; ++side)
            {
                std::size_t previous = 0;
                for (std::size_t line = 0; line <= map.LineCount(side); ++line)
                {
                    const auto target = map.MapLine(side, line); QVERIFY(target >= previous); QVERIFY(target <= map.LineCount(1 - side)); previous = target;
                    if (line < map.LineCount(side)) QCOMPARE(*map.LineAtRow(side, map.DisplayRow(side, line)), line);
                }
                std::size_t nextLine = 0;
                for (std::size_t row = 0; row < map.RowCount(); ++row)
                    if (const auto line = map.LineAtRow(side, row)) QCOMPARE(*line, nextLine++);
                QCOMPARE(nextLine, map.LineCount(side));
            }
            std::array<std::size_t, 2> end{};
            for (const auto& run : map.Runs())
            {
                QCOMPARE(run.begin_, end); end = run.end_;
                if (run.changed_) continue;
                for (auto line = run.begin_[0]; line < run.end_[0]; ++line)
                {
                    const auto other = map.MapLine(0, line); QCOMPARE(a[line], b[other]); QCOMPARE(map.MapLine(1, other), line);
                    QCOMPARE(map.DisplayRow(0, line), map.DisplayRow(1, other));
                }
            }
            QCOMPARE(end[0], a.size()); QCOMPARE(end[1], b.size());
        }
    }
    void alignmentLimitsAndCompactRuns()
    {
        const auto map = AlignmentMap::Build(290000, 300000, {{150000, 150000, 150000, 160000, {}}});
        QCOMPARE(map.Runs().size(), std::size_t(3));
        for (std::size_t line = 0; line < 290000; ++line) QCOMPARE(map.MapLine(0, line), line < 150000 ? line : line + 10000);
        const std::vector<std::vector<Edit>> invalid{
            {{1, 0, 1, 1, {}}}, {{0, 1, 0, 9, {}}}, {{1, 1, 1, 1, {}}}, {{1, 2, 0, 1, {}}},
            {{0, 1, 0, 1, {}}, {0, 1, 0, 1, {}}}, {{0, 1, 0, 2, {}}}};
        for (const auto& edits : invalid) QVERIFY_EXCEPTION_THROWN(AlignmentMap::Build(4, 4, edits), Failure);
        QVERIFY_EXCEPTION_THROWN(AlignmentMap::Build(2'000'001, 0, {}), Failure);
        std::atomic_bool stop{true}; Budget limits; limits.canceled_ = &stop;
        QVERIFY_EXCEPTION_THROWN(AlignmentMap::Build(1, 1, {}, limits), Failure);
        limits.canceled_ = nullptr; limits.deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        QVERIFY_EXCEPTION_THROWN(AlignmentMap::Build(1, 1, {}, limits), Failure);
    }
    void mergeWorkRoundTrip()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "head\na\r\nkeep\r\nz"); write(r.file2_, "head\nA\r\nkeep\r\nZ");
        const auto session = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        MergeModel model(session.plan_); MergeWork work{session.inputs_[0].utf8_, model.State(), false};
        const auto edit = model.Prepare(1, model.Revision(), Resolution::Right); model.Apply(edit);
        work.text_.replace(qsizetype(edit.begin_), qsizetype(edit.end_ - edit.begin_), QByteArray::fromStdString(edit.replacement_));
        const auto prefix = QString::fromUtf8("수동😀\r\n").toUtf8(); model.TextChanged(0, 0, prefix.size()); work.text_.prepend(prefix); work.state_ = model.State();
        const auto json = EncodeMergeWork(r, session, work, {}); auto restored = DecodeMergeWork(r, session, json, {});
        QCOMPARE(restored.text_, work.text_); QCOMPARE(restored.state_, work.state_); QVERIFY(!restored.reviewRequired_);
        // An unmapped block has no usable offset, even after later text deletion.
        work.state_[1] = {9999, 99999, Resolution::Manual, false}; work.reviewRequired_ = true;
        restored = DecodeMergeWork(r, session, EncodeMergeWork(r, session, work, {}), {});
        QCOMPARE(restored.state_[1].begin_, std::size_t(0)); QVERIFY(!restored.state_[1].mapped_); QVERIFY(restored.reviewRequired_);
        // Binary chunk boundaries may split a UTF-8 sequence; the joined RESULT is validated.
        work.text_ = QByteArray(512 * 1024 - 1, 'x') + prefix + QByteArray(1024 * 1024, 'y');
        for (auto& state : work.state_) state = {0, 0, Resolution::Manual, false};
        restored = DecodeMergeWork(r, session, EncodeMergeWork(r, session, work, {}), {}); QCOMPARE(restored.text_, work.text_);
        r.base_ = dir.filePath("base"); write(r.base_, "head\na\r\nkeep\r\nz");
        auto three = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY(!three.plan_->blocks_.empty()); MergeWork automatic{three.output_, three.plan_->initial_, false};
        QCOMPARE(DecodeMergeWork(r, three, EncodeMergeWork(r, three, automatic, {}), {}).text_, three.output_);
        write(r.base_, "head\nbase\r\nkeep\r\nbase"); three = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY(!three.plan_->blocks_.empty()); MergeWork conflicts{three.output_, three.plan_->initial_, false};
        QCOMPARE(DecodeMergeWork(r, three, EncodeMergeWork(r, three, conflicts, {}), {}).state_, conflicts.state_);
    }
    void legacyMergeWorkPreservesTextForReview()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "a\nkeep\nz\n"); write(r.file2_, "A\nkeep\nZ\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto session = Execute(r, cancel, false);
        MergeWork work{QByteArray("manually edited result\n"), std::vector<BlockState>(session.plan_->blocks_.size(), {0, 0, Resolution::Manual, false}), false};
        for (const auto& engine : {"myers-bounded-1", "myers-bounded-2", "myers-bounded-3"})
        {
            auto json = QJsonDocument::fromJson(EncodeMergeWork(r, session, work, {})).object(); auto identity = json["identity"].toObject();
            identity.remove("generation"); identity["engineVersion"] = engine;
            identity["generation"] = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
            json["identity"] = identity; json["blocks"] = QJsonArray{}; // Legacy block count may differ.
            const auto restored = DecodeMergeWork(r, session, QJsonDocument(json).toJson(), {});
            QCOMPARE(restored.text_, work.text_); QVERIFY(restored.reviewRequired_); QCOMPARE(restored.state_.size(), session.plan_->blocks_.size());
            for (const auto& state : restored.state_) { QVERIFY(!state.mapped_); QCOMPARE(state.resolution_, Resolution::Unresolved); }
            auto bad = json; auto badIdentity = identity; badIdentity["generation"] = "wrong"; bad["identity"] = badIdentity;
            QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, session, QJsonDocument(bad).toJson(), {}), Failure);
            bad = json; bad["resultSha256"] = "wrong"; QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, session, QJsonDocument(bad).toJson(), {}), Failure);
            write(r.file2_, "changed\n"); const auto changed = Execute(r, cancel, false);
            QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, changed, QJsonDocument(json).toJson(), {}), Failure); write(r.file2_, "A\nkeep\nZ\n");
        }
    }
    void changedInputWorkTextRecovery()
    {
        for (bool threeWay : {false, true})
        {
            QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
            write(r.file1_, "left\n"); write(r.file2_, "right\n");
            if (threeWay) { r.base_ = dir.filePath("base"); write(r.base_, "base\n"); }
            const auto cancel = std::make_shared<std::atomic_bool>(false); const auto old = Execute(r, cancel, false);
            MergeWork work{QString::fromUtf8("수동😀\r\n결과\n").toUtf8(), std::vector<BlockState>(old.plan_->blocks_.size(), {0, 0, Resolution::Manual, false}), false};
            const auto json = EncodeMergeWork(r, old, work, {});
            write(r.file1_, "new\nkeep\nleft\n"); write(r.file2_, "NEW\nkeep\nRIGHT\n");
            if (threeWay) write(r.base_, "base\nkeep\nBASE\n");
            const auto current = Execute(r, cancel, false);
            QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, current, json, {}), Failure);
            const auto restored = DecodeMergeWork(r, current, json, {}, true);
            QCOMPARE(restored.text_, work.text_); QVERIFY(restored.reviewRequired_); QCOMPARE(restored.state_.size(), current.plan_->blocks_.size());
            for (const auto& state : restored.state_) { QVERIFY(!state.mapped_); QCOMPARE(state.resolution_, Resolution::Unresolved); }
            const auto rewriteIdentity = [](QJsonObject& Object, QJsonObject Identity) {
                Identity.remove("generation"); Identity["generation"] = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(Identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex()); Object["identity"] = Identity;
            };
            const auto original = QJsonDocument::fromJson(json).object();
            for (const auto& key : {"path", "role", "encoding", "sha256", "extra"})
            {
                auto bad = original; auto identity = bad["identity"].toObject(); auto inputs = identity["inputs"].toArray(); auto first = inputs[0].toObject();
                first[key] = (QByteArray(key) == "encoding" ? QJsonValue(7) : QJsonValue("invalid")); inputs[0] = first; identity["inputs"] = inputs; rewriteIdentity(bad, identity);
                QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, current, QJsonDocument(bad).toJson(), {}, true), Failure);
            }
            for (const auto& key : {"policyDigest", "engineVersion", "generation"})
            {
                auto bad = original; auto identity = bad["identity"].toObject(); identity[key] = "invalid";
                if (QByteArray(key) == "generation") bad["identity"] = identity; else rewriteIdentity(bad, identity);
                QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, current, QJsonDocument(bad).toJson(), {}, true), Failure);
            }
            auto bad = original; bad["resultSha256"] = "invalid";
            QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, current, QJsonDocument(bad).toJson(), {}, true), Failure);
            std::atomic_bool canceled{true}; Budget limits; limits.canceled_ = &canceled;
            QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, current, json, limits, true), Failure);
            const auto path = dir.filePath("work.hcmerge"); write(path, json);
            QCOMPARE(LoadMergeWorkFile(path, r, current, {}, true).work_.text_, work.text_);
            write(r.file1_, "changed again"); QVERIFY_EXCEPTION_THROWN(LoadMergeWorkFile(path, r, current, {}, true), Failure);
        }
    }
    void mergeWorkStrictValidation()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, QString::fromUtf8("가\r\nkeep\r\nz").toUtf8()); write(r.file2_, "A\r\nkeep\r\nZ");
        const auto session = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        MergeWork work{session.inputs_[0].utf8_, session.plan_->initial_, false};
        const auto json = EncodeMergeWork(r, session, work, {}); const auto original = QJsonDocument::fromJson(json).object();
        QVector<QByteArray> invalid; auto duplicate = json; duplicate.insert(1, "\"reviewRequired\":false,"); invalid.push_back(duplicate);
        auto legacy = original; auto identity = legacy["identity"].toObject(); identity["engineVersion"] = "myers-bounded-2"; legacy["identity"] = identity; invalid.push_back(QJsonDocument(legacy).toJson());
        for (const auto& key : {QString("schemaVersion"), QString("kind"), QString("identity"), QString("takeAll"), QString("resultBytes"),
            QString("resultSha256"), QString("resultChunks"), QString("blocks"), QString("reviewRequired"), QString("unknown")})
        { auto changed = original; changed[key] = "invalid"; invalid.push_back(QJsonDocument(changed).toJson()); }
        for (const auto& pair : {std::pair{QString("begin"), QJsonValue(1)}, {QString("end"), QJsonValue(9999)},
            {QString("begin"), QJsonValue(0.5)}, {QString("id"), QJsonValue(99)}, {QString("resolution"), QJsonValue(2)},
            {QString("resolution"), QJsonValue(3)}, {QString("resolution"), QJsonValue(7)}, {QString("mapped"), QJsonValue("true")}})
        {
            auto changed = original; auto blocks = changed["blocks"].toArray(); auto block = blocks[0].toObject(); block[pair.first] = pair.second;
            blocks[0] = block; changed["blocks"] = blocks; invalid.push_back(QJsonDocument(changed).toJson());
        }
        auto changed = original; auto chunks = changed["resultChunks"].toArray(); chunks[0] = chunks[0].toString() + "!";
        changed["resultChunks"] = chunks; invalid.push_back(QJsonDocument(changed).toJson());
        for (const auto& bytes : invalid) QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, session, bytes, {}), Failure);
        r.takeAll_ = "right"; QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, session, json, {}), Failure); r.takeAll_.clear();
        std::atomic_bool canceled{true}; Budget limits; limits.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(DecodeMergeWork(r, session, json, limits), Failure);
        work.text_ = QByteArray(1, char(0xff)); QVERIFY_EXCEPTION_THROWN(EncodeMergeWork(r, session, work, {}), Failure);
        work.text_ = QByteArray("a\0b", 3); QVERIFY_EXCEPTION_THROWN(EncodeMergeWork(r, session, work, {}), Failure);
        work.text_ = QByteArray(32 * 1024 * 1024 + 1, 'a'); QVERIFY_EXCEPTION_THROWN(EncodeMergeWork(r, session, work, {}), Failure);
    }
    void mergeWorkStorageGuards()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto session = Execute(r, cancel, false); const MergeWork work{session.inputs_[0].utf8_, session.plan_->initial_, false};
        const auto path = dir.filePath("작업.hcmerge"); auto saved = SaveMergeWorkFile(path, r, session, work, {}, false, {});
        QVERIFY(saved.expected_.exists_); QVERIFY(saved.warnings_.isEmpty());
        auto loaded = LoadMergeWorkFile(path, r, session, {}); QCOMPARE(loaded.work_.text_, work.text_); QVERIFY(!QFile::exists(r.output_));
        QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(path, r, session, work, {}, false, {}), Failure);
        saved = SaveMergeWorkFile(path, r, session, work, saved.expected_, false, {}); QVERIFY(saved.expected_.exists_);
        const auto original = read(path); write(path, "external change");
        QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(path, r, session, work, saved.expected_, true, {}), Failure); QCOMPARE(read(path), QByteArray("external change"));
        for (const auto& alias : {r.file1_, r.file2_, r.output_})
            QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(alias, r, session, work, {}, true, {}), Failure);
        const auto hardlink = dir.filePath("alias.hcmerge");
        QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(hardlink.utf16()), reinterpret_cast<LPCWSTR>(r.file1_.utf16()), nullptr));
        QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(hardlink, r, session, work, {}, true, {}), Failure); QCOMPARE(read(r.file1_), QByteArray("left\n"));
        write(path, original); write(r.file2_, "changed right\n");
        QVERIFY_EXCEPTION_THROWN(LoadMergeWorkFile(path, r, session, {}), Failure);
        const auto fresh = Execute(r, cancel, false); QVERIFY_EXCEPTION_THROWN(LoadMergeWorkFile(path, r, fresh, {}), Failure);
        // Preserve old unsaved work even when original files have changed.
        saved = SaveMergeWorkFile(dir.filePath("rescue.hcmerge"), r, session, work, {}, false, {}); QVERIFY(saved.expected_.exists_);
        std::atomic_bool stop{true}; Budget limits; limits.canceled_ = &stop;
        QVERIFY_EXCEPTION_THROWN(SaveMergeWorkFile(dir.filePath("canceled.hcmerge"), r, session, work, {}, false, limits), Failure);
        QVERIFY(!QFile::exists(dir.filePath("canceled.hcmerge")));
    }
    void decisionWorkConversionAndGuards()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "head\na\nkeep\nz\n"); write(r.file2_, "head\nA\nkeep\nZ\n");
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        for (bool three : {false, true})
        {
            if (three) { r.base_ = dir.filePath("base"); write(r.base_, "head\nb\nkeep\nx\n"); }
            const auto session = Execute(r, cancel, false); QVERIFY(session.plan_); QCOMPARE(session.plan_->blocks_.size(), std::size_t(2));
            for (const auto resolution : {Resolution::Unresolved, Resolution::Left, Resolution::Right, Resolution::Base,
                Resolution::LeftThenRight, Resolution::RightThenLeft, Resolution::Manual, Resolution::Omit})
            {
                if (!three && resolution == Resolution::Base) continue;
                MergeModel model(session.plan_); MergeWork work{three ? session.output_ : session.inputs_[0].utf8_, model.State(), false};
                if (resolution != Resolution::Unresolved)
                {
                    const auto edit = model.Prepare(1, model.Revision(), resolution); model.Apply(edit);
                    if (resolution != Resolution::Manual) work.text_.replace(qsizetype(edit.begin_), qsizetype(edit.end_ - edit.begin_), QByteArray::fromStdString(edit.replacement_));
                    work.state_ = model.State();
                    if (resolution == Resolution::Manual)
                    {
                        const auto manual = QString::fromUtf8("수동😀\r\n").toUtf8(); const auto old = work.state_[0];
                        work.text_.replace(qsizetype(old.begin_), qsizetype(old.end_ - old.begin_), manual);
                        const auto delta = manual.size() - qsizetype(old.end_ - old.begin_); work.state_[0].end_ = old.begin_ + manual.size();
                        work.state_[1].begin_ += delta; work.state_[1].end_ += delta;
                    }
                }
                const auto bytes = EncodeDecisionWork(r, session, work, {}); const auto decoded = DecodeDecisionWork(r, session, bytes, {});
                QCOMPARE(decoded.text_, work.text_); QCOMPARE(decoded.state_, work.state_);
                auto cli = session; ApplyDecisionPlan(r, cli, bytes, {}); QCOMPARE(cli.output_, work.text_);
            }
            MergeWork work{three ? session.output_ : session.inputs_[0].utf8_, session.plan_->initial_, false};
            work.reviewRequired_ = true; QVERIFY_EXCEPTION_THROWN(EncodeDecisionWork(r, session, work, {}), Failure); work.reviewRequired_ = false;
            work.text_.prepend("outside\n"); for (auto& state : work.state_) { state.begin_ += 8; state.end_ += 8; }
            QVERIFY_EXCEPTION_THROWN(EncodeDecisionWork(r, session, work, {}), Failure);
            work.state_[0] = {0, 0, Resolution::Manual, false}; QVERIFY_EXCEPTION_THROWN(EncodeDecisionWork(r, session, work, {}), Failure);
        }
    }
    void decisionWorkStorageAndCli()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto session = Execute(r, cancel, false); MergeModel model(session.plan_); model.Apply(model.Prepare(1, model.Revision(), Resolution::Right));
        const MergeWork work{QByteArray("right\n"), model.State(), false}; const auto path = dir.filePath("decisions.json");
        SaveDecisionWorkFile(path, r, session, work, false, {}); QCOMPARE(LoadDecisionWorkFile(path, r, session, {}).work_.text_, work.text_);
        QVERIFY_EXCEPTION_THROWN(SaveDecisionWorkFile(path, r, session, work, false, {}), Failure);
        SaveDecisionWorkFile(path, r, session, work, true, {}); const auto original = read(path);
        for (const auto& alias : {r.file1_, r.file2_, r.output_})
            QVERIFY_EXCEPTION_THROWN(SaveDecisionWorkFile(alias, r, session, work, true, {}), Failure);
        const auto hardlink = dir.filePath("alias.json");
        QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(hardlink.utf16()), reinterpret_cast<LPCWSTR>(r.file1_.utf16()), nullptr));
        QVERIFY_EXCEPTION_THROWN(SaveDecisionWorkFile(hardlink, r, session, work, true, {}), Failure);
        auto cli = r; cli.headless_ = true; cli.decisions_ = path; const auto merged = Execute(cli, cancel, true);
        QCOMPARE(merged.exitCode_, 0); QCOMPARE(read(r.output_), work.text_);
        auto invalid = work; invalid.text_.prepend("outside"); invalid.state_[0].begin_ += 7; invalid.state_[0].end_ += 7;
        QVERIFY_EXCEPTION_THROWN(SaveDecisionWorkFile(path, r, session, invalid, true, {}), Failure); QCOMPARE(read(path), original);
        std::atomic_bool stop{true}; Budget limits; limits.canceled_ = &stop;
        QVERIFY_EXCEPTION_THROWN(LoadDecisionWorkFile(path, r, session, limits), Failure);
        QVERIFY_EXCEPTION_THROWN(SaveDecisionWorkFile(dir.filePath("canceled.json"), r, session, work, false, limits), Failure);
        QVERIFY(!QFile::exists(dir.filePath("canceled.json")));
        write(r.file2_, "changed\n"); QVERIFY_EXCEPTION_THROWN(LoadDecisionWorkFile(path, r, session, {}), Failure);
        const auto fresh = Execute(r, cancel, false); QVERIFY_EXCEPTION_THROWN(LoadDecisionWorkFile(path, r, fresh, {}), Failure);
    }
    void decisionPlanRoundTrip()
    {
        QTemporaryDir dir; Request r; r.headless_ = true; r.mode_ = "merge"; r.file1_ = dir.filePath("왼쪽.cpp");
        r.file2_ = dir.filePath("오른쪽.cpp"); r.output_ = dir.filePath("결과.cpp"); r.planOut_ = dir.filePath("선택.json");
        const auto left = QString::fromUtf8("가\r\n유지\r\n끝").toUtf8(), right = QString::fromUtf8("나\r\n추가\r\n유지\r\n마침").toUtf8();
        write(r.file1_, QByteArray::fromHex("efbbbf") + left); write(r.file2_, right);
        const auto cancel = std::make_shared<std::atomic_bool>(false); r.dryRun_ = true;
        auto result = Execute(r, cancel, true); QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.exitCode_, 1);
        QVERIFY(!QFile::exists(r.output_)); QCOMPARE(result.planWritten_, r.planOut_);
        auto plan = QJsonDocument::fromJson(read(r.planOut_)).object(); auto blocks = plan["blocks"].toArray(); QCOMPARE(blocks.size(), 2);
        auto first = blocks[0].toObject(); first["choice"] = "right"; blocks[0] = first;
        auto second = blocks[1].toObject(); second["choice"] = "manual"; second["replacement"] = QString::fromUtf8("수동😀"); blocks[1] = second;
        plan["blocks"] = blocks; r.decisions_ = r.planOut_; r.planOut_.clear(); write(r.decisions_, QJsonDocument(plan).toJson());
        const auto expected = QString::fromUtf8("나\r\n추가\r\n유지\r\n수동😀").toUtf8();
        result = Execute(r, cancel, true); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.output_, expected); QVERIFY(!QFile::exists(r.output_));
        r.dryRun_ = false; result = Execute(r, cancel, true); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.commit_, QString("Committed"));
        QCOMPARE(read(r.output_), QByteArray::fromHex("efbbbf") + expected); QCOMPARE(result.Json()["unresolvedCount"].toInt(), 0);
        r.overwrite_ = true; write(r.file1_, "changed input");
        result = Execute(r, cancel, true); QCOMPARE(result.error_, QString("StalePlan"));
        QCOMPARE(read(r.output_), QByteArray::fromHex("efbbbf") + expected);
    }
    void decisionPlanThreeWayChoices()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left");
        r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        write(r.base_, "a\nb\nc\n"); write(r.file1_, "L\nb\nlc\n"); write(r.file2_, "R\nrb\nc\n");
        const auto initial = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        QCOMPARE(initial.completion_, QString("Complete")); QCOMPARE(initial.plan_->blocks_.size(), std::size_t(2));
        const auto templatePlan = MakeDecisionPlan(r, initial, {});
        const std::vector<std::pair<QString, QByteArray>> cases{{"left", "L\nb\nlc\n"}, {"right", "R\nrb\nlc\n"},
            {"base", "a\nb\nlc\n"}, {"leftThenRight", "L\nb\nR\nrb\nlc\n"}, {"rightThenLeft", "R\nrb\nL\nb\nlc\n"}, {"manual", "lc\n"}, {"omit", "lc\n"}};
        for (const auto& [name, expected] : cases)
        {
            auto plan = templatePlan; auto blocks = plan["blocks"].toArray(); auto block = blocks[0].toObject(); block["choice"] = name;
            blocks[0] = block; plan["blocks"] = blocks; auto result = initial;
            ApplyDecisionPlan(r, result, QJsonDocument(plan).toJson(), {});
            QCOMPARE(result.exitCode_, 0); QCOMPARE(result.output_, expected);
            const auto report = result.Json(); QCOMPARE(report["resolutions"].toArray()[0].toObject()["choice"].toString(), name);
            QCOMPARE(report["engineVersion"].toString(), QString(textEngineVersion)); QVERIFY(report["extension"].toObject().isEmpty());
        }
        auto partial = initial; ApplyDecisionPlan(r, partial, QJsonDocument(templatePlan).toJson(), {});
        QCOMPARE(partial.exitCode_, 1); QVERIFY(!QFile::exists(r.output_));
    }
    void decisionPlanStrictValidation()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "a\nkeep\nz\n"); write(r.file2_, "A\nkeep\nZ\n");
        const auto initial = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        const auto plan = MakeDecisionPlan(r, initial, {}); const auto json = QJsonDocument(plan).toJson(QJsonDocument::Compact);
        QVector<QByteArray> invalid;
        auto duplicate = json; duplicate.insert(1, "\"schemaVersion\":1,"); invalid.push_back(duplicate);
        duplicate = json; duplicate.insert(1, "\"schem\\u0061Version\":1,"); invalid.push_back(duplicate);
        auto mutated = plan; mutated["schemaVersion"] = 2; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["engineVersion"] = "myers-bounded-1"; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["engineVersion"] = "myers-bounded-2"; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["policyDigest"] = "wrong"; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["generation"] = "old"; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["unknown"] = true; invalid.push_back(QJsonDocument(mutated).toJson());
        mutated = plan; mutated["blocks"] = QJsonArray{}; invalid.push_back(QJsonDocument(mutated).toJson());
        for (const auto& field : {QString("choice"), QString("expectedSpanDigest"), QString("changeId"), QString("unknown")})
        {
            mutated = plan; auto blocks = mutated["blocks"].toArray(); auto block = blocks[1].toObject(); block[field] = "invalid";
            blocks[1] = block; mutated["blocks"] = blocks; invalid.push_back(QJsonDocument(mutated).toJson());
        }
        for (const auto& value : {QByteArray("\\ud800"), QByteArray("\\udc00"), QByteArray("\\u0000"), QByteArray(1, char(0xff))})
        {
            auto bytes = json; bytes.replace("\"choice\":\"unresolved\"", "\"choice\":\"manual\"");
            bytes.replace("\"replacement\":\"\"", "\"replacement\":\"" + value + '"'); invalid.push_back(bytes);
        }
        mutated = plan; auto blocks = mutated["blocks"].toArray(); auto block = blocks[0].toObject(); block["choice"] = "base";
        blocks[0] = block; mutated["blocks"] = blocks; invalid.push_back(QJsonDocument(mutated).toJson());
        block["choice"] = "manual"; block["replacement"] = QString(1048577, 'x'); blocks[0] = block; mutated["blocks"] = blocks;
        invalid.push_back(QJsonDocument(mutated).toJson());
        invalid.push_back("{\"x\":" + QByteArray(12, '[') + '0' + QByteArray(12, ']') + '}');
        for (const auto& bytes : invalid)
        {
            auto result = initial; QVERIFY_EXCEPTION_THROWN(ApplyDecisionPlan(r, result, bytes, {}), Failure);
            QCOMPARE(result.output_, initial.output_); QCOMPARE(result.plan_, initial.plan_);
        }
        auto result = initial; Budget canceled; std::atomic_bool stop{true}; canceled.canceled_ = &stop;
        QVERIFY_EXCEPTION_THROWN(ApplyDecisionPlan(r, result, json, canceled), Failure);
        QVERIFY_EXCEPTION_THROWN(ApplyDecisionPlan(r, result, QByteArray(decisionPlanBytes + 1, ' '), {}), Failure);
    }
    void decisionPlanManyBlocks()
    {
        Request r; r.mode_ = "merge"; Result initial; std::string left, right; std::vector<Edit> edits;
        for (std::size_t i = 0; i < 5000; ++i)
        {
            left += "a\nkeep\n"; right += "B\nkeep\n";
            edits.push_back({i * 2, i * 2 + 1, i * 2, i * 2 + 1, "B\n"});
        }
        Snapshot l, rr; l.path_ = "left"; rr.path_ = "right"; l.encoding_ = rr.encoding_ = "UTF-8";
        l.raw_ = l.utf8_ = QByteArray::fromStdString(left); rr.raw_ = rr.utf8_ = QByteArray::fromStdString(right); initial.inputs_ = {l, rr};
        initial.plan_ = std::make_shared<MergePlan>(TwoWayPlan(left, right, edits));
        auto plan = MakeDecisionPlan(r, initial, {}); auto blocks = plan["blocks"].toArray();
        for (qsizetype i = 0; i < blocks.size(); ++i) { auto block = blocks[i].toObject(); block["choice"] = "right"; blocks[i] = block; }
        plan["blocks"] = blocks; const auto json = QJsonDocument(plan).toJson(QJsonDocument::Compact);
        QElapsedTimer timer; timer.start(); ApplyDecisionPlan(r, initial, json, {});
        qInfo("5000 decisions: %lld ms, JSON %lld bytes", qlonglong(timer.elapsed()), qlonglong(json.size()));
        QCOMPARE(initial.output_, QByteArray::fromStdString(right)); QCOMPARE(initial.exitCode_, 0);
        for (const auto& state : initial.plan_->initial_) QCOMPARE(state.resolution_, Resolution::Right);
    }
    void decisionPlanArtifactProtection()
    {
        QTemporaryDir dir; Request r; r.headless_ = true; r.mode_ = "merge"; r.file1_ = dir.filePath("left");
        r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json"); r.dryRun_ = true;
        write(r.file1_, "a\n"); write(r.file2_, "b\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        QCOMPARE(Execute(r, cancel, true).exitCode_, 1); const auto original = read(r.planOut_);
        r.overwrite_ = true; QCOMPARE(Execute(r, cancel, true).error_, QString("PlanAlreadyExists")); QCOMPARE(read(r.planOut_), original);
        const auto alias = dir.filePath("input-link"); QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(alias.utf16()), reinterpret_cast<LPCWSTR>(r.file1_.utf16()), nullptr));
        const auto planPath = r.planOut_; r.planOut_ = alias;
        QCOMPARE(Execute(r, cancel, true).error_, QString("ArtifactPathAlias")); QCOMPARE(read(r.file1_), QByteArray("a\n"));
        r.planOut_.clear(); r.decisions_ = planPath; r.dryRun_ = false;
        // Unresolved decisions must not replace an existing RESULT.
        write(r.output_, "keep output"); QCOMPARE(Execute(r, cancel, true).exitCode_, 1); QCOMPARE(read(r.output_), QByteArray("keep output"));
        auto plan = QJsonDocument::fromJson(original).object(); auto blocks = plan["blocks"].toArray(); auto block = blocks[0].toObject();
        block["choice"] = "right"; blocks[0] = block; plan["blocks"] = blocks; write(planPath, QJsonDocument(plan).toJson());
        auto result = Execute(r, cancel, false); QCOMPARE(result.exitCode_, 0);
        write(planPath, "changed decision file"); QVERIFY_EXCEPTION_THROWN(SaveResult(r, result, result.output_), Failure);
        QCOMPARE(read(r.output_), QByteArray("keep output"));
        const auto report = dir.filePath("report-link"); QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(report.utf16()), reinterpret_cast<LPCWSTR>(planPath.utf16()), nullptr));
        r.report_ = report; result = Execute(r, cancel, true); QCOMPARE(result.error_, QString("ArtifactPathAlias"));
        QCOMPARE(WriteReport(r, result), 2); QCOMPARE(read(planPath), QByteArray("changed decision file"));
    }
    void decisionPlanProcesses()
    {
        QTemporaryDir dir; const auto a = dir.filePath("왼쪽 a"), b = dir.filePath("오른쪽 b"), out = dir.filePath("결과"), plan = dir.filePath("결정.json");
        write(a, "left\n"); write(b, "right\n");
        const QStringList args{"-mode", "merge", "-file1", a, "-file2", b, "-output", out, "-format", "json"};
        QProcess process; const auto cli = QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe";
        process.start(cli, args + QStringList{"-planout", plan, "-dryrun"}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 1);
        QCOMPARE(QJsonDocument::fromJson(process.readAllStandardOutput()).object()["planWritten"].toString(), plan); QVERIFY(!QFile::exists(out));
        auto doc = QJsonDocument::fromJson(read(plan)).object(); auto blocks = doc["blocks"].toArray(); auto block = blocks[0].toObject();
        block["choice"] = "right"; blocks[0] = block; doc["blocks"] = blocks; write(plan, QJsonDocument(doc).toJson());
        process.start(cli, args + QStringList{"-decisions", plan}); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        QCOMPARE(read(out), QByteArray("right\n")); QCOMPARE(QJsonDocument::fromJson(process.readAllStandardOutput()).object()["unresolvedCount"].toInt(), 0);
        process.start(QCoreApplication::applicationDirPath() + "/HyperCompare.exe", args + QStringList{"-headless", "-decisions", plan, "-overwrite"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0); QCOMPARE(read(out), QByteArray("right\n"));
        QVERIFY(process.readAllStandardError().isEmpty());
    }
    void recompareDecisionsAndDestination()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp");
        const QByteArray middle = QByteArray("unchanged line\n").repeated(20);
        const auto left = "a\n" + middle + "z\n", right = "A\n" + middle + "Z\n";
        write(r.file1_, left); write(r.file2_, right); const auto cancel = std::make_shared<std::atomic_bool>(false);
        auto previous = Execute(r, cancel, false); QCOMPARE(previous.completion_, QString("Complete"));
        MergeModel model(previous.plan_); model.SelectAll(Resolution::Right);
        SaveResult(r, previous, right); QVERIFY(previous.expected_.exists_);
        const auto same = Recompare(r, previous, model.State(), std::size_t(right.size()), cancel);
        QCOMPARE(same.completion_, QString("Complete")); QVERIFY(!same.inputsChanged_); QCOMPARE(same.plan_, previous.plan_);
        write(r.file1_, "a\n" + middle + "new tail\n");
        auto changed = Recompare(r, previous, model.State(), std::size_t(right.size()), cancel);
        QCOMPARE(changed.completion_, QString("Complete")); QVERIFY(changed.inputsChanged_);
        QCOMPARE(changed.plan_->initial_.size(), std::size_t(2));
        QCOMPARE(changed.plan_->initial_[0], model.State()[0]); QVERIFY(!changed.plan_->initial_[1].mapped_);
        QCOMPARE(changed.expected_.revision_, previous.expected_.revision_);
        // An external output must never become an implicitly approved overwrite on refresh.
        write(r.output_, "external output\n");
        changed = Recompare(r, previous, model.State(), std::size_t(right.size()), cancel);
        QCOMPARE(changed.completion_, QString("Complete")); QCOMPARE(changed.expected_.revision_, previous.expected_.revision_);
        QVERIFY_EXCEPTION_THROWN(SaveResult(r, changed, right), Failure); QCOMPARE(read(r.output_), QByteArray("external output\n"));
        cancel->store(true); QCOMPARE(Recompare(r, previous, model.State(), std::size_t(right.size()), cancel).completion_, QString("Canceled"));
    }
    void reintegrateManualAndNewSources()
    {
        for (bool threeWay : {false, true})
        {
            QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
            const QByteArray original = "a\r\nkeep\r\nz\r\n", manual = QString::fromUtf8("수동😀\r\nkeep\r\nz\r\n").toUtf8();
            write(r.file1_, original); write(r.file2_, original);
            if (threeWay) { r.base_ = dir.filePath("base"); write(r.base_, original); }
            const auto cancel = std::make_shared<std::atomic_bool>(false); const auto previous = Execute(r, cancel, false);
            write(r.file1_, "a\r\nkeep\r\nnew\r\n"); write(r.file2_, "a\r\nkeep\r\nnew\r\n");
            auto refreshed = Recompare(r, previous, previous.plan_->initial_, manual.size(), cancel);
            QCOMPARE(refreshed.completion_, QString("Complete")); QVERIFY(refreshed.integrationSeed_.has_value());
            auto result = Recompare(r, refreshed, refreshed.plan_->initial_, manual.size(), cancel, manual);
            QCOMPARE(result.completion_, QString("Complete")); QVERIFY(result.reintegratedText_.has_value());
            auto expected = manual; expected.replace("z\r\n", "new\r\n"); QCOMPARE(*result.reintegratedText_, expected);
            for (const auto& state : result.plan_->initial_) { QVERIFY(!state.mapped_); QCOMPARE(state.resolution_, Resolution::Unresolved); }
            const auto again = Recompare(r, result, result.plan_->initial_, expected.size(), cancel, expected);
            QCOMPARE(again.completion_, QString("Complete")); QCOMPARE(*again.reintegratedText_, expected);
            write(r.output_, "external"); QVERIFY_EXCEPTION_THROWN(SaveResult(r, result, expected), Failure); QCOMPARE(read(r.output_), QByteArray("external"));
            write(r.file1_, "changed\r\nkeep\r\nnew\r\n"); write(r.file2_, "changed\r\nkeep\r\nnew\r\n");
            const auto conflict = Recompare(r, result, result.plan_->initial_, expected.size(), cancel, expected);
            QCOMPARE(conflict.completion_, QString("Failed")); QCOMPARE(conflict.error_, QString("ReintegrationConflict")); QVERIFY(!conflict.reintegratedText_);
            const QByteArray invalid(1, char(0xff));
            QCOMPARE(Recompare(r, result, result.plan_->initial_, invalid.size(), cancel, invalid).error_, QString("InvalidReintegrationText"));
            if (!threeWay)
            {
                write(r.file2_, "different right\r\n");
                QCOMPARE(Recompare(r, result, result.plan_->initial_, expected.size(), cancel, expected).error_, QString("ReintegrationRequiresBase"));
            }
            cancel->store(true); QCOMPARE(Recompare(r, result, result.plan_->initial_, expected.size(), cancel, expected).completion_, QString("Canceled"));
        }
    }
    void recompareDuplicateContexts()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left");
        r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        const auto padding = QByteArray("padding\n").repeated(20);
        const auto left = padding + "a\n" + padding + "a\n" + padding;
        const auto right = padding + "A\n" + padding + "A\n" + padding;
        write(r.file1_, left); write(r.file2_, right); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto previous = Execute(r, cancel, false); MergeModel model(previous.plan_); model.SelectAll(Resolution::Right);
        write(r.file1_, left + "new common tail\n"); write(r.file2_, right + "new common tail\n");
        const auto result = Recompare(r, previous, model.State(), std::size_t(right.size()), cancel);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.plan_->initial_.size(), std::size_t(2));
        for (const auto& state : result.plan_->initial_) { QVERIFY(!state.mapped_); QCOMPARE(state.resolution_, Resolution::Unresolved); }
    }
    void recompareReorderedBlocks()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left");
        r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        const auto padding = QByteArray("padding\n").repeated(20);
        const auto leftA = padding + "a\n" + padding, leftB = padding + "b\n" + padding;
        const auto rightA = padding + "A\n" + padding, rightB = padding + "B\n" + padding;
        write(r.file1_, leftA + leftB); write(r.file2_, rightA + rightB);
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto previous = Execute(r, cancel, false); MergeModel model(previous.plan_); model.SelectAll(Resolution::Right);
        write(r.file1_, leftB + leftA); write(r.file2_, rightB + rightA);
        const auto result = Recompare(r, previous, model.State(), std::size_t(rightA.size() + rightB.size()), cancel);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.plan_->initial_.size(), std::size_t(2));
        for (const auto& state : result.plan_->initial_) QVERIFY(!state.mapped_);
    }
    void randomizedReconstruction()
    {
        std::mt19937 rng(17021);
        for (int trial = 0; trial < 4000; ++trial)
        {
            std::string a, b;
            for (int i = 0, n = int(rng() % 45); i < n; ++i) { a += char('a' + rng() % 5); a += rng() % 2 ? "\n" : "\r\n"; }
            for (int i = 0, n = int(rng() % 45); i < n; ++i) { b += char('a' + rng() % 5); b += rng() % 2 ? "\n" : "\r\n"; }
            if (rng() % 2 && !a.empty()) a.pop_back(); if (rng() % 2 && !b.empty()) b.pop_back();
            const auto edits = Diff(a, b); QCOMPARE(Apply(a, edits), b);
            const auto al = SplitLines(a), bl = SplitLines(b); std::size_t length = 0;
            for (const auto& edit : edits) length += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            QCOMPARE(length, al.size() + bl.size() - 2 * lcs(al, bl));
        }
    }
    void linearDiffMatchesOptimalEdits()
    {
        std::mt19937 random(74532);
        for (int sample = 0; sample < 3000; ++sample)
        {
            std::array<std::string, 2> texts;
            for (auto& text : texts)
            {
                for (int i = 0, n = int(random() % 70); i < n; ++i) { text += char('a' + random() % 6); text += random() % 2 ? "\n" : "\r\n"; }
                if (random() % 2 && !text.empty()) text.pop_back();
            }
            const auto a = SplitLines(texts[0]), b = SplitLines(texts[1]); std::uint64_t steps = 0;
            const auto edits = LinearDiff(a, b, 0, 0, {}, steps); QCOMPARE(Apply(texts[0], edits), texts[1]);
            std::size_t cost = 0; for (const auto& edit : edits) cost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            QCOMPARE(cost, a.size() + b.size() - 2 * lcs(a, b));
            steps = 0; QCOMPARE(LinearDiff(a, b, 0, 0, {}, steps), edits);
        }
    }
    void sparseDiffExactnessAndBounds()
    {
        std::mt19937 random(735991);
        for (int sample = 0; sample < 2500; ++sample)
        {
            std::array<std::string, 2> texts;
            for (auto& text : texts)
            {
                for (unsigned i = 0, count = random() % 50; i < count; ++i) { text += char('a' + random() % 12); text += random() % 2 ? "\r\n" : "\n"; }
                if (!text.empty() && random() % 3 == 0) text.pop_back();
            }
            const auto a = SplitLines(texts[0]), b = SplitLines(texts[1]); std::uint64_t steps = 0;
            const auto edits = SparseDiff(a, b, 0, 0, {}, steps); QVERIFY(edits); QCOMPARE(Apply(texts[0], *edits), texts[1]);
            std::size_t cost = 0; for (const auto& edit : *edits) cost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            QCOMPARE(cost, a.size() + b.size() - 2 * lcs(a, b));
            steps = 0; QCOMPARE(*SparseDiff(a, b, 0, 0, {}, steps), *edits);
        }
        const std::string repeated(2000, '\n'); const auto dense = SplitLines(repeated); std::uint64_t steps = 0;
        QVERIFY(!SparseDiff(dense, dense, 0, 0, {}, steps)); // More than one million matches: bounded fallback.
        Budget low; low.traceBytes_ = 8; steps = 0; QVERIFY(!SparseDiff(dense, dense, 0, 0, low, steps));
        low = {}; low.steps_ = 1; steps = 1; QVERIFY_EXCEPTION_THROWN(SparseDiff(dense, dense, 0, 0, low, steps), Failure);
        std::atomic_bool stop{true}; low = {}; low.canceled_ = &stop; steps = 0; QVERIFY_EXCEPTION_THROWN(SparseDiff(dense, dense, 0, 0, low, steps), Failure);
        low = {}; low.deadline_ = std::chrono::steady_clock::now(); QVERIFY_EXCEPTION_THROWN(SparseDiff(dense, dense, 0, 0, low, steps), Failure);
        for (int copies : {1, 2})
        {
            std::string a, b; const int groups = 20000 / copies;
            for (int i = 0; i < groups; ++i) for (int j = 0; j < copies; ++j)
            { a += "line-" + std::to_string(i) + "\n"; b += "line-" + std::to_string(groups - i - 1) + "\n"; }
            QElapsedTimer timer; timer.start(); const auto edits = Diff(a, b); QCOMPARE(Apply(a, edits), b);
            std::size_t cost = 0; for (const auto& edit : edits) cost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
            QCOMPARE(cost, std::size_t(40000 - copies * 2)); qInfo("Sparse LCS: 20000 reversed lines, multiplicity %d, %lld ms", copies, timer.elapsed());
            QCOMPARE(Apply("head\n" + a + "tail\n", Diff("head\n" + a + "tail\n", "head\n" + b + "tail\n")), "head\n" + b + "tail\n");
            const auto merged = Merge(a, a, b); QVERIFY(merged.conflicts_.empty()); QCOMPARE(merged.text_, b);
        }
    }
    void linearDiffFallbackAndLimits()
    {
        std::string a, b;
        for (int i = 0; i < 3000; ++i) { a += std::to_string(i) + "\n"; b += std::to_string(2999 - i) + "\n"; }
        QElapsedTimer timer; timer.start(); const auto edits = Diff(a, b); QCOMPARE(Apply(a, edits), b);
        std::size_t cost = 0; for (const auto& edit : edits) cost += edit.end_ - edit.begin_ + edit.otherEnd_ - edit.otherBegin_;
        QCOMPARE(cost, std::size_t(5998)); qInfo("Linear diff fallback: 3000 reversed lines in %lld ms", timer.elapsed());
        const auto al = SplitLines(a), bl = SplitLines(b); std::uint64_t steps = 0; Budget limits; limits.traceBytes_ = 8;
        QVERIFY_EXCEPTION_THROWN(LinearDiff(al, bl, 0, 0, limits, steps), Failure);
        limits = {}; limits.steps_ = 10; steps = 9; QVERIFY_EXCEPTION_THROWN(LinearDiff(al, bl, 0, 0, limits, steps), Failure);
        std::atomic_bool canceled{true}; limits = {}; limits.canceled_ = &canceled; steps = 0;
        QVERIFY_EXCEPTION_THROWN(LinearDiff(al, bl, 0, 0, limits, steps), Failure);
        limits = {}; limits.deadline_ = std::chrono::steady_clock::now(); QVERIFY_EXCEPTION_THROWN(LinearDiff(al, bl, 0, 0, limits, steps), Failure);
        const auto merged = Merge(a, a, b); QCOMPARE(merged.text_, b); QVERIFY(merged.conflicts_.empty());
        const auto paddedA = std::string("head\n") + a + "tail\n", paddedB = std::string("head\n") + b + "tail\n";
        QCOMPARE(Apply(paddedA, Diff(paddedA, paddedB)), paddedB);
        steps = 0; limits = {}; limits.traceBytes_ = LinearDiffWorkspaceBytes(al.size() + bl.size());
        QCOMPARE(Apply(a, LinearDiff(al, bl, 0, 0, limits, steps)), b);
        --limits.traceBytes_; steps = 0; QVERIFY_EXCEPTION_THROWN(LinearDiff(al, bl, 0, 0, limits, steps), Failure);
        // A long mostly equal input needs little history even if two full vectors cannot fit.
        std::string sparseA = "a\n", sparseB = "b\n";
        for (int i = 0; i < 20000; ++i) { sparseA += "same\n"; sparseB += "same\n"; }
        sparseA += "c\n"; sparseB += "d\n"; limits = {}; limits.traceBytes_ = 1024;
        QCOMPARE(Apply(sparseA, Diff(sparseA, sparseB, limits)), sparseB);
    }
    void mergeIdentities()
    {
        const std::vector<std::string> samples{"", "x", "x\n", "x\r\n", "a\nb\nc\n", "c\na\nb\n", "a\na\na\n"};
        for (const auto& base : samples) for (const auto& changed : samples)
        {
            const auto a = Merge(base, base, changed), b = Merge(base, changed, base), c = Merge(base, changed, changed);
            QCOMPARE(a.text_, changed); QVERIFY(a.conflicts_.empty());
            QCOMPARE(b.text_, changed); QVERIFY(b.conflicts_.empty());
            QCOMPARE(c.text_, changed); QVERIFY(c.conflicts_.empty());
        }
    }
    void mergeConflicts()
    {
        const auto disjoint = Merge("a\nb\nc\n", "A\nb\nc\n", "a\nb\nC\n");
        QCOMPARE(disjoint.text_, std::string("A\nb\nC\n")); QVERIFY(disjoint.conflicts_.empty());
        const auto sameGap = Merge("a\n", "x\na\n", "y\na\n"); QCOMPARE(sameGap.conflicts_.size(), std::size_t(1));
        QCOMPARE(sameGap.conflicts_[0].left_, std::string("x\n")); QCOMPARE(sameGap.conflicts_[0].right_, std::string("y\n"));
        const auto boundary = Merge("a\nb\n", "x\na\nb\n", "b\n");
        QCOMPARE(boundary.text_, std::string("x\nb\n")); QVERIFY(boundary.conflicts_.empty());
        const auto deleteModify = Merge("a\nb\nc\n", "a\n", "a\nB\nc\n"); QCOMPARE(deleteModify.conflicts_.size(), std::size_t(1));
        const auto swapped = Merge("a\nb\nc\n", "a\nB\nc\n", "a\n"); QCOMPARE(swapped.conflicts_.size(), deleteModify.conflicts_.size());
    }
    void budgets()
    {
        Budget budget; budget.traceBytes_ = 8; QVERIFY_EXCEPTION_THROWN(Diff("a\nb\n", "x\ny\n", budget), Failure);
        std::atomic_bool cancel(true); budget.canceled_ = &cancel; QVERIFY_EXCEPTION_THROWN(Diff("a", "b", budget), Failure);
        budget.canceled_ = nullptr; budget.deadline_ = std::chrono::steady_clock::now(); QVERIFY_EXCEPTION_THROWN(Diff("a", "a", budget), Failure);
    }
    void blockDecisions()
    {
        const std::string left = "a\nkeep\nlast\n", right = "A\nextra\nkeep\nLAST\n";
        auto plan = std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right)));
        MergeModel model(plan); QCOMPARE(model.UnresolvedCount(), std::size_t(2));
        std::string text = left;
        const auto old = model.Prepare(2, model.Revision(), Resolution::Right);
        MergeModel anotherSession(plan); QVERIFY_EXCEPTION_THROWN(anotherSession.Apply(old), Failure);
        auto change = model.Prepare(1, model.Revision(), Resolution::Right);
        text.replace(change.begin_, change.end_ - change.begin_, change.replacement_); model.Apply(change);
        QVERIFY_EXCEPTION_THROWN(model.Apply(old), Failure);
        change = model.Prepare(2, model.Revision(), Resolution::Right);
        text.replace(change.begin_, change.end_ - change.begin_, change.replacement_); model.Apply(change);
        QCOMPARE(text, right); QCOMPARE(model.UnresolvedCount(), std::size_t(0));
        const auto state = model.State(); const auto revision = model.Revision();
        model.TextChanged(0, 0, 3); QCOMPARE(model.UnresolvedCount(), std::size_t(1));
        model.Restore(state); QCOMPARE(model.State(), state); QVERIFY(model.Revision() > revision);
        QVERIFY_EXCEPTION_THROWN(model.Prepare(1, revision, Resolution::Left), Failure);
        QVERIFY_EXCEPTION_THROWN(model.Prepare(1, model.Revision(), Resolution::Base), Failure);
        QVERIFY_EXCEPTION_THROWN(model.Prepare(999, model.Revision(), Resolution::Right), Failure);
    }
    void threeWayBlockLocations()
    {
        std::mt19937 random(88117);
        for (int trial = 0; trial < 2000; ++trial)
        {
            const auto sample = [&] {
                std::string value;
                for (int i = 0, count = int(random() % 18); i < count; ++i)
                { value += char('a' + random() % 6); value += random() % 2 ? "\r\n" : "\n"; }
                if (!value.empty() && random() % 3 == 0) value.pop_back();
                return value;
            };
            const auto base = sample(), left = sample(), right = sample();
            const auto merged = Merge(base, left, right);
            auto plan = std::make_shared<MergePlan>(ThreeWayPlan(base, left, right, merged));
            MergeModel model(plan); auto text = merged.text_;
            for (const auto& block : plan->blocks_)
            {
                const auto change = model.Prepare(block.id_, model.Revision(), Resolution::Right);
                text.replace(change.begin_, change.end_ - change.begin_, change.replacement_); model.Apply(change);
            }
            for (std::size_t i = 0; i < plan->blocks_.size(); ++i)
            {
                const auto& at = model.State()[i];
                QCOMPARE(text.substr(at.begin_, at.end_ - at.begin_), plan->blocks_[i].right_);
            }
            QCOMPARE(model.UnresolvedCount(), std::size_t(0));
            QCOMPARE(text, right);
            for (const auto choice : {Resolution::Left, Resolution::Base})
            {
                for (const auto& block : plan->blocks_)
                {
                    const auto change = model.Prepare(block.id_, model.Revision(), choice);
                    text.replace(change.begin_, change.end_ - change.begin_, change.replacement_); model.Apply(change);
                }
                QCOMPARE(text, choice == Resolution::Left ? left : base);
            }
        }
    }
    void automaticThreeWayDecisionRoundTrip()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        write(r.base_, "a\nkeep\nz\n"); write(r.file1_, "L\nkeep\nz\n"); write(r.file2_, "a\nkeep\nR\n");
        auto result = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        QCOMPARE(result.exitCode_, 0); QCOMPARE(result.plan_->blocks_.size(), std::size_t(2));
        const auto original = result.output_; auto plan = MakeDecisionPlan(r, result, {}); auto blocks = plan["blocks"].toArray();
        QCOMPARE(blocks[0].toObject()["choice"].toString(), "left"); QCOMPARE(blocks[1].toObject()["choice"].toString(), "right");
        ApplyDecisionPlan(r, result, QJsonDocument(plan).toJson(), {}); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.output_, original);
        auto first = blocks[0].toObject(); first["choice"] = "base"; blocks[0] = first; plan["blocks"] = blocks;
        ApplyDecisionPlan(r, result, QJsonDocument(plan).toJson(), {}); QCOMPARE(result.output_, QByteArray("a\nkeep\nR\n"));
    }
    void multiPaneSimilarLineSlots()
    {
        const std::vector<std::string_view> texts{
            "head\nalpha_value = 1;\nomega_counter = 2;\ntail\n",
            "head\n// left\nalpha_value = 9;\nomega_counter = 8;\ntail\n",
            "head\nalpha_value = 3;\n// right\nomega_counter = 4;\ntail\n",
            "head\n// result\nalpha_value = 5;\n// keep\nomega_counter = 6;\ntail\n"};
        const auto original = MultiAlignmentMap::Build(texts);
        const auto map = original.WithSimilarLines(texts); QCOMPARE(map.RowCount(), std::size_t(6));
        for (std::size_t side = 0; side < texts.size(); ++side)
        {
            const auto pair = map.Pair(side, (side + 1) % texts.size());
            const auto lines = SplitLines(texts[side]); std::string rebuilt;
            for (std::size_t i = 0; i < lines.size(); ++i)
            {
                QCOMPARE(pair.LineAtRow(0, pair.DisplayRow(0, i)), std::optional<std::size_t>(i));
                if (lines[i].starts_with("alpha")) QCOMPARE(pair.DisplayRow(0, i), std::size_t(2));
                if (lines[i].starts_with("omega")) QCOMPARE(pair.DisplayRow(0, i), std::size_t(4));
            }
            for (const auto& run : map.Runs()) for (auto i = run.begin_[side]; i < run.end_[side]; ++i) rebuilt += lines[i];
            QCOMPARE(rebuilt, std::string(texts[side]));
        }
        Budget low; low.steps_ = 0; QCOMPARE(original.WithSimilarLines(texts, low).RowCount(), original.RowCount());
        low.deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        QCOMPARE(original.WithSimilarLines(texts, low).RowCount(), original.RowCount());
        std::atomic_bool canceled{true}; low = {}; low.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(original.WithSimilarLines(texts, low), Failure);
        QVERIFY_EXCEPTION_THROWN(original.WithSimilarLines({"bad"}), Failure);
        auto invalid = texts; invalid[1] = "bad";
        QVERIFY_EXCEPTION_THROWN(original.WithSimilarLines(invalid), Failure);
        const auto identical = MultiAlignmentMap::Build({texts[0], texts[0], texts[3]}).WithSimilarLines({texts[0], texts[0], texts[3]}).Pair(0, 1);
        for (const auto& run : identical.Runs()) QVERIFY(!run.changed_);
    }
    void multiPaneAlignmentSharedRows()
    {
        const std::vector<std::string_view> texts{"a\nb\n", "x\na\nb\n", "a\ny\nb\n", "x\na\ny\nb\n"};
        auto map = MultiAlignmentMap::Build(texts); QCOMPARE(map.RowCount(), std::size_t(4));
        const auto pair = map.Pair(0, 3); QCOMPARE(pair.DisplayRow(0, 0), std::size_t(1)); QCOMPARE(pair.DisplayRow(1, 1), std::size_t(1));
        QCOMPARE(pair.DisplayRow(0, 1), std::size_t(3)); QCOMPARE(pair.DisplayRow(1, 3), std::size_t(3));
        const auto identicalPair = MultiAlignmentMap::Build({"a\n", "a\n", "only third\na\n"}).Pair(0, 1);
        for (const auto& run : identicalPair.Runs()) QVERIFY(!run.changed_);
        std::mt19937 random(99172);
        for (int trial = 0; trial < 500; ++trial)
        {
            std::vector<std::string> data(4); std::vector<std::string_view> inputs;
            for (auto& text : data)
            {
                for (unsigned i = 0, n = random() % 20; i < n; ++i) { text += char('a' + random() % 5); text += random() % 2 ? "\r\n" : "\n"; }
                if (!text.empty() && random() % 3 == 0) text.pop_back(); inputs.push_back(text);
            }
            map = MultiAlignmentMap::Build(inputs).WithSimilarLines(inputs);
            for (std::size_t side = 0; side < inputs.size(); ++side)
            {
                const auto projection = map.Pair(side, (side + 1) % inputs.size());
                for (std::size_t line = 0; line < map.LineCount(side); ++line)
                    QCOMPARE(projection.LineAtRow(0, projection.DisplayRow(0, line)), std::optional<std::size_t>(line));
                std::string rebuilt; const auto lines = SplitLines(inputs[side]);
                for (const auto& run : map.Runs()) for (auto i = run.begin_[side]; i < run.end_[side]; ++i) rebuilt += lines[i];
                QCOMPARE(rebuilt, data[side]);
            }
        }
        std::atomic_bool canceled{true}; Budget budget; budget.canceled_ = &canceled;
        QVERIFY_EXCEPTION_THROWN(MultiAlignmentMap::Build(texts, budget), Failure);
    }
    void commandLine()
    {
        const auto parse = [](QStringList Args) { Args.prepend("HyperCompare.exe"); return Parse(Args, true); };
        const auto valid = parse({"-file1", "D:\\한글 경로\\a.cpp", "-file2", "C:\\b.cpp"}); QVERIFY(valid.error_.isEmpty());
        QVERIFY(!parse({"-file1", "a", "-file1", "b", "-file2", "c"}).error_.isEmpty());
        QVERIFY(!parse({"-file1", "a", "-file2", "b", "-file3", "c", "-base", "d"}).error_.isEmpty());
        QVERIFY(!parse({"-file1", "a", "-file2", "b", "-output", "c"}).error_.isEmpty());
        QVERIFY(!parse({"-file1", "a", "-file2"}).error_.isEmpty());
        QVERIFY(!parse({"-file1", "a", "-file2", "b", "-mode", "directory-merge"}).error_.isEmpty());
        QVERIFY(parse({"-file1", "a", "-file2", "b", "-file3", "c"}).error_.isEmpty());
        const auto invalidHeadless = Parse({"HyperCompare.exe", "-headless", "-unknown"}, false);
        QVERIFY(invalidHeadless.request_.headless_); QVERIFY(!invalidHeadless.error_.isEmpty());
        const QStringList merge{"-file1", "a", "-file2", "b", "-mode", "merge", "-output", "out"};
        QVERIFY(parse(merge + QStringList{"-planout", "plan", "-dryrun"}).error_.isEmpty());
        QVERIFY(parse(merge + QStringList{"-decisions", "plan"}).error_.isEmpty());
        for (const auto& extra : {QStringList{"-decisions", "plan", "-takeall", "right"}, QStringList{"-planout", "plan", "-decisions", "plan2"},
            QStringList{"-planout", "out"}, QStringList{"-planout", "a"}, QStringList{"-decisions", "plan", "-report", "plan"},
            QStringList{"-planout", ""}, QStringList{"-planout", "-"}, QStringList{"-planout", "plan", "-gui"}})
            QVERIFY(!parse(merge + extra).error_.isEmpty());
    }
    void sessionAndSave()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto a = dir.filePath("a.cpp"), b = dir.filePath("b.cpp"), base = dir.filePath("base.cpp"), out = dir.filePath("out.cpp");
        write(a, "A\nb\nc\n"); write(b, "a\nb\nC\n"); write(base, "a\nb\nc\n");
        Request request; request.file1_ = a; request.file2_ = b;
        auto result = Execute(request, cancel, true); QCOMPARE(result.exitCode_, 1); QCOMPARE(result.completion_, QString("Complete"));
        request.mode_ = "merge"; request.base_ = base; request.output_ = out;
        result = Execute(request, cancel, true); QCOMPARE(result.error_, QString{}); QCOMPARE(result.exitCode_, 0); QCOMPARE(read(out), QByteArray("A\nb\nC\n"));
        QCOMPARE(Execute(request, cancel, true).exitCode_, 2); QCOMPARE(read(out), QByteArray("A\nb\nC\n"));
        request.overwrite_ = true; result = Execute(request, cancel, false); QCOMPARE(result.exitCode_, 0);
        write(out, "external change"); QVERIFY_EXCEPTION_THROWN(SaveResult(request, result, result.output_), Failure); QCOMPARE(read(out), QByteArray("external change"));
        write(a, "a\nL\n"); write(b, "a\nR\n"); write(base, "a\n");
        result = Execute(request, cancel, true); QCOMPARE(result.exitCode_, 1); QCOMPARE(read(out), QByteArray("external change"));
        request.base_.clear(); request.takeAll_ = "right";
        result = Execute(request, cancel, true); QCOMPARE(result.exitCode_, 0); QCOMPARE(read(out), QByteArray("a\nR\n"));
        request.output_ = a; result = Execute(request, cancel, true); QCOMPARE(result.exitCode_, 2); QCOMPARE(read(a), QByteArray("a\nL\n"));
        request.output_ = out; result = Execute(request, cancel, false); QCOMPARE(result.exitCode_, 0);
        write(b, "changed after comparison");
        QVERIFY_EXCEPTION_THROWN(SaveResult(request, result, result.output_), Failure); QCOMPARE(read(out), QByteArray("a\nR\n"));
        request.dryRun_ = true; result = Execute(request, cancel, true); QCOMPARE(result.commit_, QString("NotRequested"));
        QVERIFY_EXCEPTION_THROWN(SaveResult(request, result, result.output_), Failure); QCOMPARE(read(out), QByteArray("a\nR\n"));
    }
    void threePairViewsAndHeadlessContract()
    {
        QTemporaryDir dir; auto cancel = std::make_shared<std::atomic_bool>(false); Request r;
        r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b"); r.file3_ = dir.filePath("c");
        const std::array<std::string, 3> text{"head\none A\r\n한글😀\nend", "head\none B\r\n한굴😃\nend", "prefix\nhead\none A\r\n한글😀\nend\ntail"};
        write(r.file1_, QByteArray::fromStdString(text[0])); write(r.file2_, QByteArray::fromStdString(text[1])); write(r.file3_, QByteArray::fromStdString(text[2]));
        const auto gui = Execute(r, cancel, false); QCOMPARE(gui.completion_, QString("Complete"));
        const std::array<std::array<int, 2>, 3> pairs{{{0, 1}, {0, 2}, {1, 2}}};
        for (std::size_t slot = 0; slot < pairs.size(); ++slot)
        {
            const auto& item = gui.pairViews_[slot]; QVERIFY(item); QCOMPARE(item->inputs_, pairs[slot]);
            const auto first = pairs[slot][0], second = pairs[slot][1]; const auto changes = Diff(text[first], text[second]);
            QCOMPARE(item->changes_.size(), changes.size());
            for (std::size_t i = 0; i < changes.size(); ++i)
            {
                QCOMPARE(item->changes_[i].begin_, changes[i].begin_); QCOMPARE(item->changes_[i].end_, changes[i].end_);
                QCOMPARE(item->changes_[i].otherBegin_, changes[i].otherBegin_); QCOMPARE(item->changes_[i].otherEnd_, changes[i].otherEnd_);
            }
            QCOMPARE(item->alignment_->LineCount(0), SplitLines(text[first]).size());
            QCOMPARE(item->alignment_->LineCount(1), SplitLines(text[second]).size());
            QCOMPARE(item->inline_.ranges_, BuildInlineDiff(text[first], text[second], changes).ranges_);
        }
        r.headless_ = true; const auto cli = Execute(r, cancel, false); QCOMPARE(cli.Json(), gui.Json());
        for (const auto& item : cli.pairViews_) QVERIFY(!item);
        // Captured metadata and decoded inputs remain tied to their original snapshot.
        write(r.file3_, "external change"); QCOMPARE(gui.inputs_[2].utf8_, QByteArray::fromStdString(text[2]));
        r.headless_ = false; r.base_ = r.file3_; r.file3_.clear(); r.mode_ = "merge"; r.output_ = dir.filePath("out");
        const auto merge = Execute(r, cancel, false); QCOMPARE(merge.completion_, QString("Complete"));
        QVERIFY(merge.pairViews_[0]); QVERIFY(!merge.pairViews_[1]); QVERIFY(!merge.pairViews_[2]);
    }
    void threePairBudgetsAndEmptyInputs()
    {
        QTemporaryDir dir; auto cancel = std::make_shared<std::atomic_bool>(false); Request r;
        r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b"); r.file3_ = dir.filePath("c");
        write(r.file1_, ""); write(r.file2_, "x"); write(r.file3_, "");
        auto result = Execute(r, cancel, false); QCOMPARE(result.completion_, QString("Complete"));
        QCOMPARE(result.exitCode_, 1); QVERIFY(result.pairViews_[1]->changes_.empty());
        QCOMPARE(result.pairViews_[1]->alignment_->RowCount(), std::size_t(0));
        QByteArray a, b, c;
        for (int i = 0; i < 20; ++i)
        { a += QByteArray(400, 'a') + '\n'; b += QByteArray(400, 'b') + '\n'; c += QByteArray(400, 'c') + '\n'; }
        write(r.file1_, a); write(r.file2_, b); write(r.file3_, c);
        result = Execute(r, cancel, false); QCOMPARE(result.completion_, QString("Complete"));
        std::uint64_t total = 0; std::size_t skipped = 0;
        for (const auto& item : result.pairViews_) { QVERIFY(item); total += item->inline_.cells_; skipped += item->inline_.skippedLines_; }
        QVERIFY(total <= 4'000'000); QVERIFY(skipped > 0);
        cancel->store(true); QCOMPARE(Execute(r, cancel, false).completion_, QString("Canceled"));
    }
    void threeFilesAreNotAncestors()
    {
        QTemporaryDir dir; auto cancel = std::make_shared<std::atomic_bool>(false); Request r;
        r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b"); r.file3_ = dir.filePath("c");
        write(r.file1_, "a\n"); write(r.file2_, "b\n"); write(r.file3_, "c\n");
        const auto result = Execute(r, cancel, false); QCOMPARE(result.operation_, QString("compare3"));
        QCOMPARE(result.comparisons_.size(), qsizetype(3)); QVERIFY(result.merged_.conflicts_.empty());
    }
    void encodingAndMissingInput()
    {
        QTemporaryDir dir; auto cancel = std::make_shared<std::atomic_bool>(false); Request r;
        r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b");
        write(r.file1_, QByteArray::fromHex("efbbbf61")); write(r.file2_, "a");
        auto result = Execute(r, cancel, false); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.outcome_, "Equivalent"); QVERIFY(result.edits_.empty());
        QVERIFY(result.Json()["inputs"].toArray()[0].toObject()["bom"].toBool());
        QVERIFY(result.textComparison_["encodingOnly"].toBool());
        r.textEquality_ = "bytes"; QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        write(r.file1_, QByteArray::fromHex("ff00")); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        write(r.file1_, QByteArray("a\0b", 3)); QCOMPARE(Execute(r, cancel, false).operation_, QString("compare-binary"));
        r.file1_ = dir.filePath("missing"); QCOMPARE(Execute(r, cancel, false).exitCode_, 2);
    }
    void automaticSubtitleEncoding()
    {
        QTemporaryDir Dir; Request Input; Input.file1_ = Dir.filePath("left.smi"); Input.file2_ = Dir.filePath("right.smi");
        write(Input.file1_, QByteArray::fromHex("b0a10d0a")); write(Input.file2_, QString::fromUtf8("가\r\n").toUtf8());
        const auto Result = Execute(Input, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_)); QCOMPARE(Result.exitCode_, 0); QCOMPARE(Result.outcome_, QString("Equivalent"));
        QCOMPARE(Result.inputs_[0].encoding_, QString("CP949"));
    }
    void streamedBinaryComparison()
    {
        QTemporaryDir Dir; Request Input; Input.file1_ = Dir.filePath("left.mkv"); Input.file2_ = Dir.filePath("right.mkv");
        QByteArray Left(17 * 1024 * 1024 + 3, '\0'); Left.replace(0, 4, QByteArray::fromHex("1a45dfa3"));
        auto Right = Left; Right[1024 * 1024 - 1] = 1; Right[1024 * 1024] = 2; Right += "tail";
        write(Input.file1_, Left); write(Input.file2_, Right);
        const auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto Result = Execute(Input, Cancel, false); QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_));
        QCOMPARE(Result.operation_, QString("compare-binary")); QCOMPARE(Result.exitCode_, 1); QVERIFY(!Result.largeText_);
        QCOMPARE(Result.extension_["differentBytes"].toString(), QString("6"));
        const auto Ranges = Result.extension_["ranges"].toArray(); QCOMPARE(Ranges.size(), 2);
        QCOMPARE(Ranges[0].toObject()["offset"].toString().toULongLong(), 1024 * 1024 - 1ULL);
        QCOMPARE(Ranges[0].toObject()["length"].toString(), QString("2"));
        QCOMPARE(Result.Json()["inputs"].toArray()[0].toObject()["sha256"].toString(), QString::fromLatin1(QCryptographicHash::hash(Left, QCryptographicHash::Sha256).toHex()));
        write(Input.file2_, Left); Result = Execute(Input, Cancel, false); QCOMPARE(Result.exitCode_, 0);
        Input.mode_ = "probe"; QVERIFY(Execute(Input, Cancel, false).engineProbe_["available"].toBool());
        Input.mode_ = "merge"; Input.output_ = Dir.filePath("out"); QCOMPARE(Execute(Input, Cancel, false).error_, QString("BinaryMergeUnsupported"));
        Input.mode_ = "auto"; Input.output_.clear(); Cancel->store(true); QCOMPARE(Execute(Input, Cancel, false).exitCode_, 3);
    }
    void smbInputComparison()
    {
        const auto Root = qEnvironmentVariable("HC_COMPARE_SMB_ROOT"); if (Root.isEmpty()) QSKIP("An owned SMB fixture root is required");
        QTemporaryDir Dir(QDir(Root).filePath("compare-XXXXXX")); QVERIFY(Dir.isValid());
        Request Input; Input.file1_ = Dir.filePath("left.smi"); Input.file2_ = Dir.filePath("right.smi");
        write(Input.file1_, QByteArray::fromHex("b0a10d0a")); write(Input.file2_, QString::fromUtf8("가\r\n").toUtf8());
        const auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto Result = Execute(Input, Cancel, false); QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_)); QCOMPARE(Result.exitCode_, 0);
        QCOMPARE(Result.inputs_[0].entry_.locator_.kind_, hc::storage::LocatorKind::Smb);
        write(Input.file1_, QByteArray::fromHex("1a45dfa300010203")); write(Input.file2_, QByteArray::fromHex("1a45dfa300010204"));
        Result = Execute(Input, Cancel, false); QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_));
        QCOMPARE(Result.operation_, QString("compare-binary")); QCOMPARE(Result.exitCode_, 1);
        QCOMPARE(Result.extension_["differentBytes"].toString(), QString("1"));
    }
    void mixedEncodingEquality()
    {
        QTemporaryDir dir; auto cancel = std::make_shared<std::atomic_bool>(false);
        Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.file3_ = dir.filePath("third");
        write(r.file1_, QByteArray::fromHex("fffe00ac0a00")); // UTF-16LE: 가 + LF
        write(r.file2_, QByteArray::fromHex("feffac00000a"));
        write(r.file3_, QString::fromUtf8("가\n").toUtf8());
        auto value = Execute(r, cancel, false); QCOMPARE(value.exitCode_, 0); QCOMPARE(value.outcome_, "Equivalent");
        QCOMPARE(value.textComparison_["pairs"].toArray().size(), 3);
        r.inputEncodings_[0] = "UTF-8"; QCOMPARE(Execute(r, cancel, false).error_, "EncodingBomMismatch");
        r.inputEncodings_[0] = "auto"; r.textEquality_ = "bytes"; QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        r.textEquality_ = "content"; write(r.file3_, QString::fromUtf8("가\r\n").toUtf8()); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        r.file3_.clear(); write(r.file1_, QByteArray::fromHex("b0a10a")); r.inputEncodings_[0] = "CP949";
        value = Execute(r, cancel, false); QCOMPARE(value.exitCode_, 0); QCOMPARE(value.outcome_, "Equivalent");
        r.mode_ = "merge"; r.output_ = dir.filePath("out");
        value = Execute(r, cancel, false); SaveResult(r, value, QString::fromUtf8("가\n").toUtf8());
        QCOMPARE(value.exitCode_, 0); QCOMPARE(read(r.output_), QByteArray::fromHex("b0a10a"));
        auto parsed = Parse({"app", "-file1", r.file1_, "-file2", r.file2_, "-encoding1", "CP949", "-encoding2", "auto", "-text-equality", "bytes"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QCOMPARE(InputEncoding(parsed.request_, 0), "CP949"); QVERIFY(InputEncoding(parsed.request_, 1).isEmpty());
    }
    void directoryTextAutoMergeAndEncoding()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.base_ = dir.filePath("b"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        for (const auto& root : {r.file1_, r.file2_, r.base_}) QVERIFY(QDir().mkpath(root));
        write(r.file1_ + "/a", "LEFT\r\nkeep\r\nend"); write(r.file2_ + "/a", "start\r\nkeep\r\nRIGHT"); write(r.base_ + "/a", "start\r\nkeep\r\nend");
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, true);
        QCOMPARE(result.exitCode_, 0); QCOMPARE(result.directoryPlan_["actions"].toArray()[0].toObject()["choice"].toString(), QString("merge"));
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        const auto originalPlan = read(r.planOut_); auto oldPlan = result.directoryPlan_; auto oldPolicy = oldPlan["textMerge"].toObject(); oldPolicy["engine"] = "myers-bounded-1"; oldPlan["textMerge"] = oldPolicy;
        write(r.planOut_, QJsonDocument(oldPlan).toJson()); QCOMPARE(Execute(apply, cancel, true).error_, "DirectoryTextPlanEngineChanged"); QVERIFY(!QFileInfo::exists(r.output_)); write(r.planOut_, originalPlan);
        oldPolicy["engine"] = "myers-bounded-2"; oldPlan["textMerge"] = oldPolicy;
        write(r.planOut_, QJsonDocument(oldPlan).toJson()); QCOMPARE(Execute(apply, cancel, true).error_, "DirectoryTextPlanEngineChanged"); QVERIFY(!QFileInfo::exists(r.output_)); write(r.planOut_, originalPlan);
        result = Execute(apply, cancel, true); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QCOMPARE(read(r.output_ + "/a"), QByteArray("LEFT\r\nkeep\r\nRIGHT")); apply.resume_ = true; QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
        // Mixed encodings preserve LEFT's UTF-16LE BOM and byte-level newline policy.
        write(r.file1_ + "/a", QByteArray::fromHex("fffe4c000a0062000a006300")); write(r.file2_ + "/a", "a\nb\nR"); write(r.base_ + "/a", "a\nb\nc");
        r.output_ = dir.filePath("utf16"); r.planOut_ = dir.filePath("utf16.json"); result = Execute(r, cancel, true); QCOMPARE(result.exitCode_, 0);
        apply.applyPlan_ = r.planOut_; apply.resume_ = false; QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
        QCOMPARE(read(r.output_ + "/a"), QByteArray::fromHex("fffe4c000a0062000a005200"));
    }
    void directoryTextConflictsFallbackAndLegacyPlan()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.base_ = dir.filePath("b"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        for (const auto& root : {r.file1_, r.file2_, r.base_}) QVERIFY(QDir().mkpath(root));
        write(r.file1_ + "/a", "left"); write(r.file2_ + "/a", "right"); write(r.base_ + "/a", "base");
        write(r.file1_ + "/binary", QByteArray::fromHex("004c")); write(r.file2_ + "/binary", QByteArray::fromHex("0052")); write(r.base_ + "/binary", QByteArray::fromHex("0042"));
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, true); QCOMPARE(result.Json()["unresolvedCount"].toInt(), 2);
        auto plan = result.directoryPlan_; auto actions = plan["actions"].toArray(); auto item = actions[0].toObject(); item["choice"] = "merge"; actions[0] = item; plan["actions"] = actions; write(r.planOut_, QJsonDocument(plan).toJson());
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectoryTextMergeUnavailable")); QVERIFY(!QFileInfo::exists(r.output_));
        // Schema 1 plans without the newer text policy remain executable.
        plan.remove("textMerge"); plan["schemaVersion"] = 1;
        for (qsizetype i = 0; i < actions.size(); ++i) { auto action = actions[i].toObject(); action["choice"] = "left"; actions[i] = action; }
        plan["actions"] = actions; write(r.planOut_, QJsonDocument(plan).toJson()); QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
        QCOMPARE(read(r.output_ + "/a"), QByteArray("left")); QCOMPARE(read(r.output_ + "/binary"), QByteArray::fromHex("004c"));
    }
    void directoryCopyMetadataStreamsAclAndResume()
    {
        for (const bool acl : {false, true})
        {
            QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left"; r.overwrite_ = true;
            r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json"); r.directoryCopy_ = {true, true, acl, true};
            for (const auto& root : {r.file1_, r.file2_, r.output_}) QVERIFY(QDir().mkpath(root));
            write(r.file1_ + "/a", "same"); write(r.file1_ + "/a:info", "source stream"); write(r.file1_ + "/z", "last"); write(r.file1_ + "/z:info", "last stream");
            write(r.output_ + "/a", "same"); write(r.output_ + "/a:info", "old stream");
            { QFile file(r.file1_ + "/a"); QVERIFY(file.open(QIODevice::ReadWrite)); QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1700000000000LL), QFileDevice::FileModificationTime)); }
            QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>((r.file1_ + "/a").utf16()), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
            if (acl)
            {
                PSECURITY_DESCRIPTOR descriptor = nullptr; QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr));
                const auto release = qScopeGuard([&] { LocalFree(descriptor); });
                for (const auto& name : {QString("a"), QString("z")}) QVERIFY(SetFileSecurityW(reinterpret_cast<LPCWSTR>((r.file1_ + '/' + name).utf16()), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, descriptor));
            }
            auto cancel = std::make_shared<std::atomic_bool>(false); auto planned = Execute(r, cancel, true);
            QVERIFY2(planned.error_.isEmpty(), qPrintable(planned.error_)); QCOMPARE(planned.directoryPlan_["schemaVersion"].toInt(), 4);
            Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_; apply.dryRun_ = true;
            QCOMPARE(Execute(apply, cancel, true).exitCode_, 0); QCOMPARE(read(r.output_ + "/a:info"), QByteArray("old stream"));
            apply.dryRun_ = false; Result result; Budget limits; limits.canceled_ = cancel.get();
            QVERIFY_EXCEPTION_THROWN(ApplyDirectoryPlan(apply, result, limits, [&](std::size_t Count) { if (Count == 1) cancel->store(true); }), Failure);
            QCOMPARE(result.commit_, QString("Partial")); QCOMPARE(read(r.output_ + "/a:info"), QByteArray("source stream")); QVERIFY(!QFileInfo::exists(r.output_ + "/z"));
            cancel->store(false); apply.resume_ = true; result = Execute(apply, cancel, true); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.commit_, QString("Committed"));
            const auto source = CaptureDirectory(r.file1_, {}, {}), output = CaptureDirectory(r.output_, {}, {});
            QCOMPARE(DirectoryCopyEvidence(source.Expand(source.entries_["a"]), {}, r.directoryCopy_), DirectoryCopyEvidence(output.Expand(output.entries_["a"]), {}, r.directoryCopy_));
            QCOMPARE(read(r.output_ + "/z:info"), QByteArray("last stream")); QCOMPARE(Execute(apply, cancel, true).exitCode_, 0); ValidateDirectory(output, {}, {});
            const auto journalPath = r.planOut_ + ".journal"; const auto original = read(journalPath); auto torn = original;
            torn.truncate(torn.lastIndexOf('\n', torn.size() - 2) + 1); write(journalPath, torn);
            result = Execute(apply, cancel, true);
            if (acl) { QCOMPARE(result.error_, QString("DirectoryRecoveryRequired")); QCOMPARE(result.commit_, QString("Partial")); QVERIFY(result.recovery_.contains(journalPath)); write(journalPath, original); }
            else QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
            ValidateDirectory(output, {}, {});
            write(r.output_ + "/a:info", "external change"); QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch"));
        }
        const auto parsed = Parse({"app", "-mode", "directory-merge", "-file1", "D:/left", "-file2", "D:/right", "-output", "D:/out", "-planout", "D:/plan.json", "-copy-metadata", "-copy-acl", "-copy-streams"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QVERIFY(parsed.request_.directoryCopy_.metadata_); QVERIFY(parsed.request_.directoryCopy_.acl_); QVERIFY(parsed.request_.directoryCopy_.streams_);
        QVERIFY(!Parse({"app", "-mode", "compare", "-file1", "D:/a", "-file2", "D:/b", "-copy-streams"}, true).error_.isEmpty());
    }
    void directoryLongPathAclAndStreams()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto deep = dir.path();
        while (deep.size() < 340) deep += '/' + QString(45, QChar(0xAC00));
        Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left";
        r.file1_ = deep + "/left"; r.file2_ = deep + "/right"; r.output_ = deep + "/out";
        r.planOut_ = dir.filePath("plan.json"); r.directoryCopy_ = {true, true, true, true};
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_));
        write(r.file1_ + "/data", "payload"); write(r.file1_ + "/data:info", "alternate stream");
        auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto planned = Execute(r, cancel, true);
        QVERIFY2(planned.error_.isEmpty(), qPrintable(planned.error_)); QCOMPARE(planned.exitCode_, 0);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        const auto applied = Execute(apply, cancel, true);
        QVERIFY2(applied.error_.isEmpty(), qPrintable(applied.error_)); QCOMPARE(applied.exitCode_, 0);
        QCOMPARE(read(r.output_ + "/data"), QByteArray("payload"));
        QCOMPARE(read(r.output_ + "/data:info"), QByteArray("alternate stream"));
        const auto source = CaptureDirectory(r.file1_, {}, {}), output = CaptureDirectory(r.output_, {}, {});
        QCOMPARE(DirectoryCopyEvidence(source.Expand(source.entries_["data"]), {}, r.directoryCopy_), DirectoryCopyEvidence(output.Expand(output.entries_["data"]), {}, r.directoryCopy_));
    }
    void directoryCopyOptionsRejectChangedSource()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left"; r.directoryCopy_.streams_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "data"); write(r.file1_ + "/a:info", "captured");
        auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        write(r.file1_ + "/a:info", "changed stream"); Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch")); QVERIFY(!QFileInfo::exists(r.output_));
    }
    void directoryRenameIdentityAndCollision()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_ + "/folder")); QVERIFY(QDir().mkpath(r.file2_));
        write(r.file1_ + "/a.txt", "original"); write(r.file1_ + "/collision", "preserve"); write(r.file1_ + "/folder/child", "nested");
        auto cancel = std::make_shared<std::atomic_bool>(false); auto comparison = Execute(r, cancel, false);
        for (const auto& name : {QString("../escape"), QString("CON"), QString("a:stream"), QString("bad."), QString(""), QString("x/y")})
            QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(r, comparison, 0, "a.txt", name, {}), Failure);
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(r, comparison, 0, "a.txt", "collision", {}), Failure);
        QCOMPARE(read(r.file1_ + "/collision"), QByteArray("preserve")); QCOMPARE(read(r.file1_ + "/a.txt"), QByteArray("original"));
        auto protectedRequest = r; protectedRequest.protectedInputs_.append(r.file1_ + "/a.txt");
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(protectedRequest, comparison, 0, "a.txt", "blocked", {}), Failure);
        std::atomic_bool stopped{true}; Budget limits; limits.canceled_ = &stopped;
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(r, comparison, 0, "a.txt", "canceled", limits), Failure);
        QCOMPARE(RenameDirectoryEntry(r, comparison, 0, "a.txt", "한글.txt", {}).commit_, QString("Committed"));
        QVERIFY(!QFileInfo::exists(r.file1_ + "/a.txt")); QCOMPARE(read(r.file1_ + "/한글.txt"), QByteArray("original"));
        comparison = Execute(r, cancel, false);
        QCOMPARE(RenameDirectoryEntry(r, comparison, 0, "folder", "Folder", {}).exitCode_, 0);
        QVERIFY(QDir(r.file1_).entryList(QDir::Dirs).contains("Folder")); QCOMPARE(read(r.file1_ + "/Folder/child"), QByteArray("nested"));
        comparison = Execute(r, cancel, false); write(r.file1_ + "/한글.txt", "changed after comparison");
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(r, comparison, 0, "한글.txt", "stale", {}), Failure);
        QCOMPARE(read(r.file1_ + "/한글.txt"), QByteArray("changed after comparison"));
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(r, comparison, 1, "한글.txt", "missing", {}), Failure);
    }
    void directoryRenamePreservesMetadataAclAndStreams()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(request.file1_)); QVERIFY(QDir().mkpath(request.file2_));
        const auto source = request.file1_ + "/source.txt";
        write(source, "original content"); write(source + ":info", "stream content"); write(request.file1_ + "/occupied.txt", "preserve target");
        { QFile file(source); QVERIFY(file.open(QIODevice::ReadWrite)); QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1700000000000LL), QFileDevice::FileModificationTime)); }
        QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(source.utf16()), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
        PSECURITY_DESCRIPTOR descriptor = nullptr; QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr));
        const auto release = qScopeGuard([&] { LocalFree(descriptor); });
        QVERIFY(SetFileSecurityW(reinterpret_cast<LPCWSTR>(source.utf16()), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, descriptor));
        const hc::storage::CopyOptions options{true, true, true, true};
        const auto initial = CaptureDirectory(request.file1_, {}, {});
        const auto evidence = DirectoryCopyEvidence(initial.Expand(initial.entries_["source.txt"]), {}, options);
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        auto comparison = Execute(request, cancel, false);
        QCOMPARE(RenameDirectoryEntry(request, comparison, 0, "source.txt", "한글.txt", {}).commit_, QString("Committed"));
        QVERIFY(!QFileInfo::exists(source)); QCOMPARE(read(request.file1_ + "/한글.txt"), QByteArray("original content"));
        QCOMPARE(read(request.file1_ + "/한글.txt:info"), QByteArray("stream content"));
        const auto renamed = CaptureDirectory(request.file1_, {}, {});
        QCOMPARE(DirectoryCopyEvidence(renamed.Expand(renamed.entries_[QString::fromUtf8("한글.txt")]), {}, options), evidence);
        comparison = Execute(request, cancel, false);
        QVERIFY_EXCEPTION_THROWN(RenameDirectoryEntry(request, comparison, 0, "한글.txt", "occupied.txt", {}), Failure);
        QCOMPARE(read(request.file1_ + "/occupied.txt"), QByteArray("preserve target"));
        const auto rejected = CaptureDirectory(request.file1_, {}, {});
        QCOMPARE(DirectoryCopyEvidence(rejected.Expand(rejected.entries_[QString::fromUtf8("한글.txt")]), {}, options), evidence);
        QCOMPARE(read(request.file1_ + "/한글.txt:info"), QByteArray("stream content"));
    }
    void directoryTransferSelectionAndResume()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_ + "/folder")); QVERIFY(QDir().mkpath(r.file2_ + "/folder"));
        write(r.file1_ + "/folder/a", "new a"); write(r.file1_ + "/folder/b", "new b"); write(r.file1_ + "/outside", "source outside");
        write(r.file2_ + "/folder/a", "old a"); write(r.file2_ + "/folder/keep", "target only"); write(r.file2_ + "/outside", "target outside");
        auto cancel = std::make_shared<std::atomic_bool>(false); const auto compared = Execute(r, cancel, false); QCOMPARE(compared.exitCode_, 1);
        const auto plan = MakeDirectoryTransferPlan(r, compared, 0, "folder", {}); QCOMPARE(plan["schemaVersion"].toInt(), 5);
        QVERIFY(!QJsonDocument(plan).toJson().contains("outside"));
        write(r.file1_ + "/outside", "unrelated edit after planning");
        Result result; const auto path = dir.filePath("transfer.json"); SaveDirectoryPlan(plan, path, result, {});
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = path; apply.dryRun_ = true;
        QCOMPARE(Execute(apply, cancel, true).exitCode_, 0); QCOMPARE(read(r.file2_ + "/folder/a"), QByteArray("old a"));
        apply.dryRun_ = false; Budget limits; limits.canceled_ = cancel.get();
        QVERIFY_EXCEPTION_THROWN(ApplyDirectoryPlan(apply, result, limits, [&](std::size_t Count) { if (Count == 1) cancel->store(true); }), Failure);
        QCOMPARE(read(r.file2_ + "/folder/a"), QByteArray("new a")); QVERIFY(!QFileInfo::exists(r.file2_ + "/folder/b"));
        cancel->store(false); apply.resume_ = true; result = Execute(apply, cancel, true); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QCOMPARE(read(r.file2_ + "/folder/b"), QByteArray("new b")); QCOMPARE(read(r.file2_ + "/folder/keep"), QByteArray("target only"));
        QCOMPARE(read(r.file2_ + "/outside"), QByteArray("target outside")); QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
        const auto refreshed = Execute(r, cancel, false); const auto reverse = MakeDirectoryTransferPlan(r, refreshed, 1, "folder/keep", {});
        SaveDirectoryPlan(reverse, dir.filePath("reverse.json"), result, {}); apply.applyPlan_ = dir.filePath("reverse.json"); apply.resume_ = false;
        result = Execute(apply, cancel, true); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(read(r.file1_ + "/folder/keep"), QByteArray("target only"));
        write(r.file1_ + "/folder/keep", "external"); apply.resume_ = true; QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch"));
        auto tampered = reverse; auto actions = tampered["actions"].toArray(); auto action = actions[0].toObject(); action["choice"] = "omit"; actions[0] = action; tampered["actions"] = actions;
        write(dir.filePath("bad.json"), QJsonDocument(tampered).toJson()); apply.applyPlan_ = dir.filePath("bad.json"); apply.resume_ = false;
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectoryChoiceInvalid"));
    }
    void directoryApplyCopyAndResume()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left";
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_ + "/sub")); QVERIFY(QDir().mkpath(r.file2_));
        write(r.file1_ + "/sub/a", QByteArray(2000000, 'a')); write(r.file1_ + "/z", "last");
        auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_; apply.dryRun_ = true;
        auto result = Execute(apply, cancel, true); QCOMPARE(result.exitCode_, 0); QVERIFY(!QFileInfo::exists(r.output_));
        QVERIFY(!QFileInfo::exists(r.planOut_ + ".journal"));
        apply.dryRun_ = false; Budget limits; limits.canceled_ = cancel.get();
        QVERIFY_EXCEPTION_THROWN(ApplyDirectoryPlan(apply, result, limits, [&](std::size_t Count) { if (Count == 3) cancel->store(true); }), Failure);
        QCOMPARE(result.commit_, QString("Partial")); QCOMPARE(read(r.output_ + "/sub/a"), QByteArray(2000000, 'a')); QVERIFY(!QFileInfo::exists(r.output_ + "/z"));
        cancel->store(false); apply.resume_ = true; result = Execute(apply, cancel, true);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.commit_, QString("Committed")); QCOMPARE(read(r.output_ + "/z"), QByteArray("last"));
        const auto before = CaptureDirectory(r.output_, {}, {}); result = Execute(apply, cancel, true); QCOMPARE(result.exitCode_, 0);
        ValidateDirectory(before, {}, {}); // completed work is verified without copying again
        write(r.output_ + "/z", "external"); QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch"));
    }
    void directoryApplyPreconditionsAndDelete()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left"; r.overwrite_ = true; r.mirror_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        for (const auto& root : {r.file1_, r.file2_, r.output_}) QVERIFY(QDir().mkpath(root));
        write(r.file1_ + "/a", "new"); write(r.output_ + "/a", "old"); QVERIFY(QDir().mkpath(r.output_ + "/extra/sub")); write(r.output_ + "/extra/sub/remove", "extra");
        auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectoryDeletionAuthorizationRequired")); QCOMPARE(read(r.output_ + "/a"), QByteArray("old"));
        apply.allowDelete_ = true; auto result = Execute(apply, cancel, true); QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_));
        QCOMPARE(result.exitCode_, 0); QCOMPARE(read(r.output_ + "/a"), QByteArray("new")); QVERIFY(!QFileInfo::exists(r.output_ + "/extra"));
        QCOMPARE(read(r.file1_ + "/a"), QByteArray("new"));
        apply.resume_ = true; write(r.file1_ + "/a", "changed source"); QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch"));
    }
    void directoryApplyRejectsPlanTampering()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left";
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_ + "/sub")); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/sub/a", "data");
        auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        const auto original = QJsonDocument::fromJson(read(r.planOut_)).object(); Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        auto changed = original; changed["schemaVersion"] = 999; write(r.planOut_, QJsonDocument(changed).toJson());
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySchemaInvalid"));
        changed = original; auto actions = changed["actions"].toArray(); auto action = actions[0].toObject(); action["path"] = "../escape"; actions[0] = action; changed["actions"] = actions;
        write(r.planOut_, QJsonDocument(changed).toJson()); QCOMPARE(Execute(apply, cancel, true).exitCode_, 2); QVERIFY(!QFileInfo::exists(r.output_));
        changed = original; actions = changed["actions"].toArray(); action = actions[0].toObject(); action["choice"] = "omit"; actions[0] = action; changed["actions"] = actions;
        write(r.planOut_, QJsonDocument(changed).toJson()); QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectoryParentChoiceConflict"));
        write(r.planOut_, QJsonDocument(original).toJson()); write(r.file1_ + "/added", "not captured");
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectorySnapshotMismatch")); QVERIFY(!QFileInfo::exists(r.output_));
        const auto parsed = Parse({"app", "-mode", "apply", "-plan", r.planOut_, "-resume", "-allowdelete", "-dryrun"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QVERIFY(parsed.request_.resume_); QVERIFY(parsed.request_.allowDelete_);
    }
    void directoryApplyLostCompletionAndConsole()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left";
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "complete bytes");
        auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_;
        QCOMPARE(Execute(apply, cancel, false).outcome_, QString("Validated")); QVERIFY(!QFileInfo::exists(r.output_));
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-mode", "apply", "-plan", r.planOut_, "-format", "json"});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        QCOMPARE(QJsonDocument::fromJson(process.readAllStandardOutput()).object()["commit"].toString(), QString("Committed"));
        const auto snapshot = CaptureDirectory(r.output_, {}, {});
        // Simulate power loss after commit: durable pending record, torn completion suffix.
        const auto journalPath = r.planOut_ + ".journal"; auto journal = read(journalPath);
        const auto finalLine = journal.lastIndexOf('\n', journal.size() - 2) + 1; QVERIFY(finalLine > 0);
        journal.truncate(finalLine); journal += "{\"index\":"; write(journalPath, journal);
        apply.resume_ = true; const auto result = Execute(apply, cancel, true);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(result.commit_, QString("Committed"));
        ValidateDirectory(snapshot, {}, {}); QCOMPARE(read(r.output_ + "/a"), QByteArray("complete bytes"));
        QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
    }
    void directoryApplyTypeReplacementAndEmptyFile()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true; r.takeAll_ = "left";
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); QVERIFY(QDir().mkpath(r.output_ + "/item/sub"));
        write(r.file1_ + "/empty", ""); write(r.file1_ + "/item", "replacement"); write(r.output_ + "/item/sub/keep", "existing");
        r.overwrite_ = true; auto cancel = std::make_shared<std::atomic_bool>(false); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        Request apply; apply.mode_ = "apply"; apply.headless_ = true; apply.applyPlan_ = r.planOut_; apply.allowDelete_ = true;
        QCOMPARE(Execute(apply, cancel, true).error_, QString("DirectoryPreservedChildConflict"));
        QCOMPARE(read(r.output_ + "/item/sub/keep"), QByteArray("existing"));
        r.mirror_ = true; r.planOut_ = dir.filePath("mirror.json"); QCOMPARE(Execute(r, cancel, true).exitCode_, 0);
        apply.applyPlan_ = r.planOut_; const auto result = Execute(apply, cancel, true);
        QVERIFY2(result.error_.isEmpty(), qPrintable(result.error_)); QCOMPARE(read(r.output_ + "/item"), QByteArray("replacement"));
        QVERIFY(QFileInfo(r.output_ + "/empty").isFile()); QCOMPARE(QFileInfo(r.output_ + "/empty").size(), qint64(0));
        apply.resume_ = true; QCOMPARE(Execute(apply, cancel, true).exitCode_, 0);
    }
    void directoryPlanExportAndChoices()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_));
        write(r.file1_ + "/equal", "same"); write(r.file2_ + "/equal", "same"); write(r.file1_ + "/one", "left"); write(r.file2_ + "/one", "right");
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, true);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.outcome_, QString("Planned"));
        QCOMPARE(result.exitCode_, 1); QCOMPARE(result.Json()["unresolvedCount"].toInt(), 1); QVERIFY(!QFileInfo::exists(r.output_));
        auto plan = QJsonDocument::fromJson(read(r.planOut_)).object(); QCOMPARE(plan["kind"].toString(), QString("HyperCompareDirectoryPlan"));
        const auto roots = plan["roots"].toArray(); QCOMPARE(roots.size(), qsizetype(2));
        QCOMPARE(roots[0].toObject()["entries"].toArray()[0].toObject()["sha256"].toString().size(), qsizetype(64));
        QCOMPARE(plan["actions"].toArray()[0].toObject()["choice"].toString(), QString("left"));
        QCOMPARE(Execute(r, cancel, true).error_, QString("PlanAlreadyExists"));
        r.planOut_ = dir.filePath("selected.json"); r.takeAll_ = "right";
        result = Execute(r, cancel, true); QCOMPARE(result.exitCode_, 0);
        for (const auto& action : result.directoryPlan_["actions"].toArray()) QCOMPARE(action.toObject()["choice"].toString(), QString("right"));
        const auto parsed = Parse({"app", "-mode", "directory-merge", "-file1", r.file1_, "-file2", r.file2_, "-output", r.output_, "-planout", dir.filePath("cli.json"), "-takeall", "left"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_));
    }
    void directoryMergeGuiRequestDoesNotWrite()
    {
        QTemporaryDir dir; const auto left = dir.filePath("left"), right = dir.filePath("right"), output = dir.filePath("output");
        QVERIFY(QDir().mkpath(left)); QVERIFY(QDir().mkpath(right)); write(left + "/a", "left");
        const auto parsed = Parse({"app", "-mode", "directory-merge", "-file1", left, "-file2", right, "-output", output}, false);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_));
        const auto result = Execute(parsed.request_, std::make_shared<std::atomic_bool>(false), false);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.operation_, QString("directory2")); QVERIFY(!QFileInfo::exists(output));
    }
    void directoryPlanBaseMirrorAndBoundaries()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory-merge"; r.headless_ = true;
        r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.base_ = dir.filePath("b"); r.output_ = dir.filePath("out"); r.planOut_ = dir.filePath("plan.json");
        for (const auto& root : {r.file1_, r.file2_, r.base_, r.output_}) QVERIFY(QDir().mkpath(root));
        write(r.file1_ + "/a", "new"); write(r.file2_ + "/a", "old"); write(r.base_ + "/a", "old");
        write(r.output_ + "/extra", "preserve");
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, true);
        QCOMPARE(result.exitCode_, 0); QCOMPARE(result.directoryPlan_["actions"].toArray().size(), qsizetype(1));
        QCOMPARE(result.directoryPlan_["actions"].toArray()[0].toObject()["choice"].toString(), QString("left"));
        r.planOut_ = dir.filePath("mirror.json"); r.mirror_ = true; result = Execute(r, cancel, true);
        QCOMPARE(result.directoryPlan_["actions"].toArray().size(), qsizetype(2)); QCOMPARE(read(r.output_ + "/extra"), QByteArray("preserve"));
        r.output_ = r.file1_ + "/inside"; QCOMPARE(Execute(r, cancel, true).error_, QString("DirectoryOutputOverlapsInput"));
        r.output_ = dir.path(); QCOMPARE(Execute(r, cancel, true).error_, QString("DirectoryArtifactOverlapsRoot"));
        r.output_ = dir.filePath("out"); r.planOut_ = r.file1_ + "/plan.json";
        QCOMPARE(Execute(r, cancel, true).error_, QString("DirectoryArtifactOverlapsRoot"));
        for (const auto& suffix : {"../escape", "NUL", "name.", "name ", "file:stream"})
            QVERIFY_EXCEPTION_THROWN(CheckedDirectoryPath(dir.path() + '/' + suffix), Failure);
        QVERIFY(!DirectoryPathsOverlap(dir.path() + "/a", dir.path() + "/abc"));
    }
    void directoryRejectsUnqualifiedUncRoots()
    {
        for (const auto& path : {"//", "//server", "//server/", "//?/UNC/server/share", "//./server/share"})
        {
            try { CheckedDirectoryPath(QString::fromLatin1(path)); QFAIL("Unqualified/device path accepted"); }
            catch (const Failure& error) { QVERIFY2(error.code_ == "InvalidDirectoryPath", qPrintable(QString::fromLatin1(path) + ": " + QString::fromUtf8(error.what()))); }
        }
    }
    void directoryThreeWayStates()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); r.base_ = dir.filePath("b");
        for (const auto& root : {r.file1_, r.file2_, r.base_}) QVERIFY(QDir().mkpath(root));
        struct Case { const char* name; const char* left; const char* right; const char* base; const char* status; };
        const std::vector<Case> cases{
            {"same", "a", "a", "a", "Equal"}, {"left", "b", "a", "a", "LeftChanged"},
            {"right", "a", "b", "a", "RightChanged"}, {"both", "b", "b", "a", "BothSame"},
            {"conflict", "b", "c", "a", "Conflict"}, {"left-add", "a", nullptr, nullptr, "LeftAdded"},
            {"right-add", nullptr, "a", nullptr, "RightAdded"}, {"both-add", "a", "a", nullptr, "BothSame"},
            {"add-conflict", "a", "b", nullptr, "Conflict"}, {"delete-left", nullptr, "a", "a", "LeftDeleted"},
            {"delete-right", "a", nullptr, "a", "RightDeleted"}, {"delete-both", nullptr, nullptr, "a", "BothDeleted"},
            {"delete-modify", nullptr, "b", "a", "Conflict"}, {"modify-delete", "b", nullptr, "a", "Conflict"}};
        for (const auto& item : cases)
        {
            if (item.left) write(r.file1_ + '/' + item.name, item.left);
            if (item.right) write(r.file2_ + '/' + item.name, item.right);
            if (item.base) write(r.base_ + '/' + item.name, item.base);
        }
        auto cancel = std::make_shared<std::atomic_bool>(false); const auto result = Execute(r, cancel, false);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.operation_, QString("directory3"));
        QCOMPARE(result.outcome_, QString("Conflict")); QCOMPARE(result.entries_.size(), qsizetype(cases.size()));
        for (const auto& item : cases)
        {
            bool found = false;
            for (const auto& row : result.entries_) if (row.toObject()["path"] == item.name)
            { QCOMPARE(row.toObject()["status"].toString(), QString(item.status)); found = true; }
            QVERIFY(found);
        }
        r.file3_ = r.base_; r.base_.clear(); const auto independent = Execute(r, cancel, false); QCOMPARE(independent.operation_, QString("directory-compare3")); QCOMPARE(independent.completion_, QString("Complete"));
        for (const auto& row : independent.entries_) QVERIFY(row.Status() == "Equal" || row.Status() == "Different");
    }
    void directoryIndependentThreePairPlansAndRename()
    {
        QTemporaryDir dir; Request request; request.mode_ = "directory"; request.file1_ = dir.filePath("a"); request.file2_ = dir.filePath("b"); request.file3_ = dir.filePath("c");
        for (const auto& root : {request.file1_, request.file2_, request.file3_}) { QVERIFY(QDir().mkpath(root + "/sub")); write(root + "/sub/same.txt", "equal"); }
        write(request.file1_ + "/first.txt", "one"); write(request.file3_ + "/third.txt", "three");
        auto cancel = std::make_shared<std::atomic_bool>(false); const auto compared = Execute(request, cancel, false); QVERIFY2(compared.directoryComplete_, qPrintable(compared.error_)); QCOMPARE(compared.operation_, QString("directory-compare3")); QCOMPARE(compared.Json(false)["coverage"].toObject()["directoryThirdRole"].toString(), QString("FILE3"));
        request.directoryPair_ = {0, 2}; Request pair; Result projected; ProjectDirectoryPair(request, compared, pair, projected, {}); QCOMPARE(pair.file2_, request.file3_); QVERIFY(pair.file3_.isEmpty()); QCOMPARE(projected.directories_->size(), std::size_t(2));
        const auto transfer = MakeDirectoryTransferPlan(request, compared, 1, "third.txt", {}); QCOMPARE(transfer["roots"].toArray()[0].toObject()["path"].toString(), request.file3_); QCOMPARE(transfer["output"].toObject()["path"].toString(), request.file1_);
        request.output_ = request.file2_; QVERIFY_EXCEPTION_THROWN(MakeDirectoryPlan(request, compared, {}), Failure);
        request.output_ = dir.filePath("output"); request.takeAll_ = "right"; const auto plan = MakeDirectoryPlan(request, compared, {}); QCOMPARE(plan["roots"].toArray().size(), 2); QCOMPARE(plan["roots"].toArray()[1].toObject()["path"].toString(), request.file3_);
        Result saved; const auto path = dir.filePath("plan.json"); SaveDirectoryPlan(plan, path, saved, {}); Request apply; apply.mode_ = "apply"; apply.applyPlan_ = path; const auto result = Execute(apply, cancel, true); QCOMPARE(result.exitCode_, 0); QCOMPARE(read(request.output_ + "/third.txt"), QByteArray("three")); QVERIFY(!QFileInfo::exists(request.output_ + "/first.txt"));
        const auto renamed = RenameDirectoryEntry(request, compared, 2, "third.txt", "renamed.txt", {}); QCOMPARE(renamed.exitCode_, 0); QVERIFY(QFileInfo::exists(request.file3_ + "/renamed.txt")); QCOMPARE(read(request.file1_ + "/first.txt"), QByteArray("one"));
        const auto parsed = Parse({"hc", "-mode", "directory-merge", "-file1", request.file1_, "-file2", request.file2_, "-file3", request.file3_, "-directory-pair", "2:3", "-output", dir.filePath("cli-output"), "-planout", dir.filePath("cli-plan.json")}, true); QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QCOMPARE(parsed.request_.directoryPair_, (std::array{1, 2}));
    }
    void directorySymbolicFilesCompareLiteralTargets()
    {
        QTemporaryDir dir; Request input; input.mode_ = "directory"; input.file1_ = dir.filePath("left"); input.file2_ = dir.filePath("right"); QVERIFY(QDir().mkpath(input.file1_)); QVERIFY(QDir().mkpath(input.file2_)); QVERIFY(QDir().mkpath(dir.filePath("outside"))); write(dir.filePath("outside/file.txt"), "outside");
        const auto create = [](const QString& Path, const QString& Target) { const auto native = QDir::toNativeSeparators(Path); const auto target = QDir::toNativeSeparators(Target); return CreateSymbolicLinkW(reinterpret_cast<const wchar_t*>(native.utf16()), reinterpret_cast<const wchar_t*>(target.utf16()), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) || CreateSymbolicLinkW(reinterpret_cast<const wchar_t*>(native.utf16()), reinterpret_cast<const wchar_t*>(target.utf16()), 0); };
        const auto left = input.file1_ + "/relative.txt", right = input.file2_ + "/relative.txt";
        if (!create(left, "../outside/file.txt")) QSKIP("File symbolic link privilege/developer mode unavailable; junction tests cover non-traversal separately");
        const auto cleanup = qScopeGuard([&] { for (const auto& path : {left, right}) { const auto native = QDir::toNativeSeparators(path); DeleteFileW(reinterpret_cast<const wchar_t*>(native.utf16())); } }); QVERIFY(create(right, "../outside/file.txt"));
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto same = Execute(input, cancel, false); QVERIFY2(same.directoryComplete_, qPrintable(same.error_)); QCOMPARE(same.entries_.size(), 1); QCOMPARE(same.exitCode_, 0); QVERIFY(same.entries_[0].sides_[0].reparse_); QCOMPARE(same.entries_[0].sides_[0].link_->target_, QString("..\\outside\\file.txt"));
        const auto native = QDir::toNativeSeparators(right); QVERIFY(DeleteFileW(reinterpret_cast<const wchar_t*>(native.utf16()))); write(right, "outside"); const auto different = Execute(input, cancel, false); QCOMPARE(different.entries_[0].Status(), QString("TypeConflict"));
    }
    void directoryLinksCompareObjectsWithoutTraversal()
    {
        QTemporaryDir dir; Request request; request.mode_ = "directory"; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right"); const auto outside = dir.filePath("outside"); const auto elsewhere = dir.filePath("elsewhere");
        for (const auto& root : {request.file1_, request.file2_, outside, elsewhere}) QVERIFY(QDir().mkpath(root)); write(outside + "/not-traversed.txt", "private");
        QStringList links;
        const auto add = [&](const QString& At, const QString& To) { junction(At, To); links.append(At); };
        const auto cleanup = qScopeGuard([&] { for (const auto& path : links) { const auto native = QDir::toNativeSeparators(path); RemoveDirectoryW(reinterpret_cast<const wchar_t*>(native.utf16())); } });
        add(request.file1_ + "/shared", outside); add(request.file2_ + "/shared", outside); add(request.file1_ + "/loop", request.file1_); add(request.file2_ + "/loop", request.file2_); add(request.file1_ + "/broken", dir.filePath("absent")); add(request.file2_ + "/broken", dir.filePath("absent"));
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto compared = Execute(request, cancel, false); QVERIFY2(compared.directoryComplete_, qPrintable(compared.error_)); QCOMPARE(compared.entries_.size(), 3); QCOMPARE(compared.exitCode_, 1);
        for (const auto& row : compared.entries_) { QVERIFY(row.sides_[0].reparse_); QVERIFY(row.sides_[0].link_); QVERIFY(!row.sides_[0].link_->target_.isEmpty()); QCOMPARE(row.Status(), row.path_ == "loop" ? QString("Different") : QString("Equal")); QVERIFY(!row.path_.contains('/')); }
        request.output_ = dir.filePath("output"); QVERIFY_EXCEPTION_THROWN(MakeDirectoryPlan(request, compared, {}), Failure); QVERIFY_EXCEPTION_THROWN(CaptureDirectory(request.file1_, {}, {}), Failure);
        auto roots = request; roots.file1_ += "/shared"; roots.file2_ += "/shared"; const auto rootLinks = Execute(roots, cancel, false); QVERIFY2(rootLinks.directoryComplete_, qPrintable(rootLinks.error_)); QCOMPARE(rootLinks.entries_.size(), 1); QCOMPARE(rootLinks.entries_[0].path_, QString(".")); QCOMPARE(rootLinks.exitCode_, 0);
        const auto captured = CaptureDirectory(request.file1_, {}, {}, true); const auto native = QDir::toNativeSeparators(request.file1_ + "/shared"); QVERIFY(RemoveDirectoryW(reinterpret_cast<const wchar_t*>(native.utf16()))); junction(request.file1_ + "/shared", elsewhere); QVERIFY_EXCEPTION_THROWN(ValidateDirectory(captured, {}, {}), Failure);
        request.directory_.exclude_ = {"shared", "loop", "broken"}; const auto excluded = Execute(request, cancel, false); QVERIFY(excluded.directoryComplete_); QVERIFY(MakeDirectoryPlan(request, excluded, {}).contains("actions"));
    }
    void directoryInterleavedScanAndPriority()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        for (const auto& root : {r.file1_, r.file2_})
        {
            QVERIFY(QDir().mkpath(root + "/ztarget/deep/child")); write(root + "/ztarget/deep/child/first.txt", "target");
            for (int i = 0; i < 80; ++i)
            { const auto folder = root + QString("/a%1/sub").arg(i, 3, 10, QChar('0')); QVERIFY(QDir().mkpath(folder)); write(folder + "/other.txt", "other"); }
        }
        r.directoryProgress_ = std::make_shared<DirectoryProgressChannel>();
        r.directoryProgress_->Prioritize("ztarget/deep/child/first.txt");
        r.directoryProgress_->SetVisible({"a001/sub/other.txt"});
        r.directoryProgress_->SetVisible({"A079/sub/other.txt", "a078/sub/other.txt", "a077/sub/other.txt"});
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        auto task = std::async(std::launch::async, [&] { return Execute(r, cancel, false); });
        QStringList scanned[2], compared; bool bothRootsBeforeChildren = true; bool roots[2]{};
        QElapsedTimer timer; timer.start();
        const auto consume = [&](const DirectoryProgress& Progress) {
            for (const auto& row : Progress.rows_)
            {
                if (Progress.phase_ == "scan") { for (int side = 0; side < 2; ++side) if (row.sides_[side].present_)
                {
                    if (!row.path_.contains('/')) roots[side] = true;
                    else bothRootsBeforeChildren &= roots[0] && roots[1];
                    scanned[side] << row.path_;
                } }
                else if (Progress.phase_ == "compare") compared << row.path_;
            }
        };
        while (task.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
        {
            if (auto progress = r.directoryProgress_->Take()) consume(*progress);
            else QTest::qSleep(1);
            if (timer.elapsed() > 15000) cancel->store(true);
        }
        while (auto progress = r.directoryProgress_->Take()) consume(*progress);
        const auto result = task.get(); QCOMPARE(result.completion_, QString("Complete")); QVERIFY(bothRootsBeforeChildren);
        for (int side = 0; side < 2; ++side)
        {
            QVERIFY(scanned[side].indexOf("ztarget/deep/child/first.txt") >= 0);
            QVERIFY(scanned[side].indexOf("ztarget/deep/child/first.txt") < scanned[side].indexOf("a000/sub/other.txt"));
        }
        QVERIFY(!compared.isEmpty()); QCOMPARE(compared.first(), QString("ztarget/deep/child/first.txt"));
        QCOMPARE(compared.at(1), QString("a079/sub/other.txt"));
        QCOMPARE(compared.at(2), QString("a078/sub/other.txt"));
        QCOMPARE(compared.at(3), QString("a000"));
        QCOMPARE(compared.at(4), QString("a077/sub/other.txt"));
        r.directoryProgress_.reset(); const auto ordinary = Execute(r, cancel, false);
        QCOMPARE(result.entries_.Json(), ordinary.entries_.Json());
    }
    void directoryProgressSlices()
    {
        DirectoryProgressChannel Channel;
        int Notifications = 0;
        Channel.ready_ = [&] { ++Notifications; };
        DirectoryProgress Batch; Batch.phase_ = "compare"; Batch.processed_ = 300;
        for (int I = 0; I < 300; ++I) { DirectoryRow Row; Row.path_ = QString::number(I); Batch.rows_.append(Row); }
        Channel.Push(Batch, {}); Channel.Push({}, {});
        QCOMPARE(Notifications, 1);
        int Count = 0;
        while (auto Part = Channel.Take(128)) {
            QVERIFY(Part->rows_.size() <= 128);
            for (const auto& Row : Part->rows_) QCOMPARE(Row.path_, QString::number(Count++));
            if (!Part->rows_.isEmpty()) QCOMPARE(Part->processed_, Count);
        }
        QCOMPARE(Count, 300); Channel.Push({}, {}); QCOMPARE(Notifications, 2);
        Channel.Prioritize("a"); Channel.Prioritize("b"); Channel.Prioritize("A");
        QCOMPARE(Channel.TakePriorities(), QStringList({"a", "b"}));
        Channel.caseSensitive_ = true;
        Channel.Prioritize("a"); Channel.Prioritize("A");
        QCOMPARE(Channel.TakePriorities(), QStringList({"A", "a"}));
    }
    void directoryProgressQueueCancellation()
    {
        DirectoryProgressChannel channel; std::atomic_bool canceled{false}; Budget limits; limits.canceled_ = &canceled;
        for (int i = 0; i < 4; ++i) channel.Push({}, limits);
        auto waiting = std::async(std::launch::async, [&] { try { channel.Push({}, limits); return std::string{}; } catch (const Failure& error) { return error.code_; } });
        QVERIFY(waiting.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout);
        canceled.store(true); QVERIFY(waiting.wait_for(std::chrono::seconds(2)) == std::future_status::ready); QCOMPARE(waiting.get(), std::string("Canceled"));
        for (int i = 0; i < 4; ++i) QVERIFY(channel.Take()); QVERIFY(!channel.Take());
    }
    void directoryWorkerParity()
    {
        const auto Old = qgetenv("HC_COMPARE_DIRECTORY_JOBS");
        const auto Restore = qScopeGuard([&] {
            if (Old.isNull()) qunsetenv("HC_COMPARE_DIRECTORY_JOBS"); else qputenv("HC_COMPARE_DIRECTORY_JOBS", Old);
        });
        QTemporaryDir Dir;
        Request Input; Input.mode_ = "directory"; Input.directory_.level_ = "text";
        Input.file1_ = Dir.filePath("left"); Input.file2_ = Dir.filePath("right");
        const auto Cancel = std::make_shared<std::atomic_bool>(false);
        for (const auto& Root : {Input.file1_, Input.file2_}) {
            QVERIFY(QDir().mkpath(Root + "/sub"));
            const bool Left = Root == Input.file1_;
            write(Root + "/a", QByteArray(1024 * 1024, 'x') + (Left ? "L" : "R"));
            write(Root + "/b", (Left ? QByteArray("L") : QByteArray("R")) + QByteArray(1024 * 1024, 'x'));
            write(Root + "/sub/binary", QByteArray(Left ? "a\0b" : "a\0c", 3));
            write(Root + "/sub/bom", QByteArray::fromHex(Left ? "fffe00ac" : "feffac00"));
            write(Root + "/sub/empty", {});
            write(Root + "/sub/size", Left ? "x" : "xyz");
            for (int I = 0; I < 80; ++I)
                write(Root + QString("/sub/%1").arg(I), Left || I % 3 ? "aaa" : "aab");
        }
        write(Input.file1_ + "/only", "left");
        for (const auto& Third : {QString{}, Input.file1_ + "_third"}) {
            if (!Third.isEmpty()) {
                QVERIFY(QDir().mkpath(Third + "/sub"));
                write(Third + "/sub/bom", QByteArray::fromHex("fffe00ac"));
            }
            Input.base_ = Third;
            QJsonArray Expected;
            for (int Jobs : {1, 2, 4}) {
                qputenv("HC_COMPARE_DIRECTORY_JOBS", QByteArray::number(Jobs));
                const auto Value = Execute(Input, Cancel, false);
                QCOMPARE(Value.exitCode_, 1); QVERIFY(Value.directoryComplete_);
                const auto Rows = Value.entries_.Json();
                if (Jobs == 1) Expected = Rows; else QCOMPARE(Rows, Expected);
                QCOMPARE(DirectoryEntries(Rows).Json(), Rows);
                for (const auto& Row : Value.entries_) {
                    if (Row.path_ == "sub/bom") QCOMPARE(Row.Status(1), QString("Equivalent"));
                    if (Row.path_ == "a" || Row.path_ == "b" || Row.path_ == "sub/binary") QCOMPARE(Row.Status(1), QString("Different"));
                }
            }
        }
    }
    void directoryWorkerBenchmark()
    {
        if (!qEnvironmentVariableIsSet("HC_COMPARE_UX_BENCH")) QSKIP("Opt-in directory throughput measurement");
        const auto Old = qgetenv("HC_COMPARE_DIRECTORY_JOBS");
        const auto Restore = qScopeGuard([&] {
            if (Old.isNull()) qunsetenv("HC_COMPARE_DIRECTORY_JOBS"); else qputenv("HC_COMPARE_DIRECTORY_JOBS", Old);
        });
        for (const auto& Root : {QDir::tempPath(), qEnvironmentVariable("HC_COMPARE_SMB_ROOT")}) {
            if (Root.isEmpty()) continue;
            const bool Remote = QDir::fromNativeSeparators(Root).startsWith("//");
            QTemporaryDir Dir(QDir(Root).filePath("workers-XXXXXX")); QVERIFY(Dir.isValid());
            Request Input; Input.mode_ = "directory"; Input.file1_ = Dir.filePath("l"); Input.file2_ = Dir.filePath("r");
            QVERIFY(QDir().mkpath(Input.file1_) && QDir().mkpath(Input.file2_));
            const auto Count = Remote ? 128 : 512;
            for (int I = 0; I < Count; ++I) {
                const auto Path = QString("/%1.txt").arg(I);
                write(Input.file1_ + Path, "abc"); write(Input.file2_ + Path, I % 16 ? "abc" : "abd");
            }
            QJsonArray Expected;
            const auto Cancel = std::make_shared<std::atomic_bool>(false);
            std::array<QList<qint64>, 3> Times;
            for (int Run = 0; Run <= 20; ++Run) {
                for (int Offset = 0; Offset < 3; ++Offset) {
                    const auto Index = (Run + Offset) % 3;
                    qputenv("HC_COMPARE_DIRECTORY_JOBS", QByteArray::number(1 << Index));
                    QElapsedTimer Time; Time.start();
                    const auto Value = Execute(Input, Cancel, false);
                    Times[Index].append(Time.elapsed());
                    QCOMPARE(Value.exitCode_, 1);
                    if (Expected.isEmpty()) Expected = Value.entries_.Json();
                    else QCOMPARE(Value.entries_.Json(), Expected);
                }
            }
            for (int I = 0; I < 3; ++I) {
                auto& Samples = Times[I]; const auto First = Samples.takeFirst();
                std::sort(Samples.begin(), Samples.end());
                qInfo("rows=%d remote=%d jobs=%d cold=%lld median=%lld p95=%lld", Count, int(Remote), 1 << I,
                    First, (Samples[9] + Samples[10]) / 2, Samples[18]);
            }
        }
    }
    void directoryTextEquivalenceAndPlan()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.directory_.level_ = "text";
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto utf8 = QString("가\r\n").toUtf8(); write(r.file1_ + "/a.txt", utf8);
        for (const auto& encoded : {QByteArray::fromHex("efbbbf") + utf8, QByteArray::fromHex("fffe00ac0d000a00"), QByteArray::fromHex("feffac00000d000a")})
        {
            write(r.file2_ + "/a.txt", encoded); const auto result = Execute(r, cancel, false);
            QVERIFY2(result.completion_ == "Complete", qPrintable(result.error_)); QCOMPARE(result.exitCode_, 0);
            QCOMPARE(result.entries_.first().Status(), QString("Equivalent")); QCOMPARE(result.Json()["entries"].toArray()[0].toObject()["status"].toString(), QString("Equivalent"));
            auto bytes = r; bytes.directory_.level_ = "bytes"; QCOMPARE(Execute(bytes, cancel, false).exitCode_, 1);
        }
        write(r.file2_ + "/a.txt", QByteArray::fromHex("b0a10d0a")); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        r.inputEncodings_[1] = "CP949"; QCOMPARE(Execute(r, cancel, false).entries_.first().Status(), QString("Equivalent"));
        r.inputEncodings_[1].clear(); write(r.file2_ + "/a.txt", QString("가\n").toUtf8());
        const auto Equivalent = Execute(r, cancel, false);
        QCOMPARE(Equivalent.exitCode_, 0);
        QCOMPARE(Equivalent.entries_.first().Status(), QString("Equivalent"));
        QVERIFY(Equivalent.entries_.first().lineEndingsOnly_);
        auto Bytes = r; Bytes.directory_.level_ = "bytes"; QCOMPARE(Execute(Bytes, cancel, false).exitCode_, 1);
        write(r.file2_ + "/a.txt", QString("가").toUtf8()); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        write(r.file1_ + "/a.txt", QByteArray("a\0b", 3)); write(r.file2_ + "/a.txt", QByteArray("a\0c", 3)); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        write(r.file1_ + "/a.txt", "AB"); write(r.file2_ + "/a.txt", "AB"); r.inputEncodings_[1] = "UTF-16LE";
        QCOMPARE(Execute(r, cancel, false).exitCode_, 1); r.inputEncodings_[1].clear();
        r.base_ = dir.filePath("base"); QVERIFY(QDir().mkpath(r.base_)); write(r.base_ + "/a.txt", utf8);
        write(r.file1_ + "/a.txt", QByteArray::fromHex("fffe00ac0d000a00")); write(r.file2_ + "/a.txt", "changed\r\n");
        auto result = Execute(r, cancel, false); QCOMPARE(result.entries_.first().Status(), QString("RightChanged"));
        r.output_ = dir.filePath("out"); const auto plan = MakeDirectoryPlan(r, result, {});
        QCOMPARE(plan["actions"].toArray()[0].toObject()["choice"].toString(), QString("right"));
        r.base_.clear(); write(r.file2_ + "/a.txt", utf8); result = Execute(r, cancel, false);
        const auto equivalentPlan = MakeDirectoryPlan(r, result, {}); QCOMPARE(equivalentPlan["actions"].toArray()[0].toObject()["choice"].toString(), QString("left"));
        r.planOut_ = dir.filePath("plan.json"); SaveDirectoryPlan(equivalentPlan, r.planOut_, result, {});
        Request apply; apply.mode_ = "apply"; apply.applyPlan_ = r.planOut_;
        const auto applied = Execute(apply, cancel, true); QVERIFY2(applied.exitCode_ == 0, qPrintable(applied.error_));
        QCOMPARE(read(r.output_ + "/a.txt"), read(r.file1_ + "/a.txt"));
        const auto parsed = Parse({"app", "-mode", "directory", "-file1", r.file1_, "-file2", r.file2_, "-directory-level", "text", "-encoding2", "CP949"}, true);
        QVERIFY2(parsed.error_.isEmpty(), qPrintable(parsed.error_)); QCOMPARE(parsed.request_.directory_.level_, QString("text"));
    }
    void compactDirectoryRowsPreserveEvidence()
    {
        const QJsonObject side{{"present", true}, {"path", "소스/File.cpp"}, {"directory", false}, {"size", "9007199254740993"}, {"modifiedUtcMs", "1792751958687"}};
        QJsonObject other = side; other["path"] = "소스/file.cpp";
        const QJsonObject row{{"path", "소스/File.cpp"}, {"status", "NameDifferent"}, {"leftRight", "NameDifferent"}, {"leftBase", "LeftOnly"}, {"rightBase", "LeftOnly"},
            {"left", side}, {"right", other}, {"base", QJsonObject{{"present", false}}}, {"errors", QJsonArray{}}};
        DirectoryEntries entries(QJsonArray{row}); QCOMPARE(entries.Json(), QJsonArray{row});
        auto copy = entries; copy.append(row); QCOMPARE(entries.size(), 1); QCOMPARE(copy.size(), 2);
        QCOMPARE(entries.first().sides_[0].size_, std::uint64_t(9007199254740993));
    }
    void missingDirectoryFileCreatesOnSaveOnly()
    {
        QTemporaryDir dir; Request r; r.mode_ = "compare"; r.file1_ = dir.filePath("absent/nested/new.txt"); r.file2_ = dir.filePath("existing.txt");
        write(r.file2_, "whole file\n"); const auto cancel = std::make_shared<std::atomic_bool>(false);
        QCOMPARE(Execute(r, cancel, false).completion_, QString("Failed"));
        r.allowMissingInputs_[0] = true; auto result = Execute(r, cancel, false);
        QVERIFY2(result.completion_ == "Complete", qPrintable(result.error_)); QCOMPARE(result.edits_.size(), 1);
        QVERIFY(!result.inputs_[0].exists_); QVERIFY(result.inputs_[0].utf8_.isEmpty()); QVERIFY(!QFileInfo::exists(dir.filePath("absent")));
        auto saved = SaveInputBuffer(result.inputs_[0], result.inputs_[1].utf8_, {});
        QVERIFY2(saved.error_.isEmpty(), qPrintable(saved.error_)); QVERIFY(saved.snapshot_.exists_); QCOMPARE(read(r.file1_), read(r.file2_));
        saved = SaveInputBuffer(result.inputs_[0], "racing overwrite", {});
        QVERIFY(!saved.error_.isEmpty()); QCOMPARE(read(r.file1_), QByteArray("whole file\n"));
        r.file1_ = dir.filePath("missing.txt"); r.allowMissingInputs_ = {true, false};
        result = Execute(r, cancel, false); QVERIFY(!result.inputs_[0].exists_);
        std::swap(r.file1_, r.file2_); r.allowMissingInputs_ = {false, true};
        result = Execute(r, cancel, false); QCOMPARE(result.completion_, QString("Complete")); QVERIFY(!result.inputs_[1].exists_);
        saved = SaveInputBuffer(result.inputs_[1], {}, {}); QVERIFY2(saved.error_.isEmpty(), qPrintable(saved.error_)); QVERIFY(QFileInfo::exists(r.file2_));
    }
    void directoryAccessFailuresPreserveKnownResults()
    {
        QTemporaryDir dir; const auto left = dir.filePath("left"), right = dir.filePath("right");
        QVERIFY(QDir().mkpath(left + "/blocked")); QVERIFY(QDir().mkpath(right + "/blocked"));
        write(left + "/known.txt", "left\n"); write(right + "/known.txt", "right\n");
        write(left + "/blocked/child", "same"); write(right + "/blocked/child", "same");
        write(left + "/locked.txt", "locked"); write(right + "/locked.txt", "locked");
        struct Acl { QString path_; QByteArray original_; }; QVector<Acl> changed;
        const auto restore = qScopeGuard([&] {
            for (const auto& acl : changed) SetFileSecurityW(reinterpret_cast<LPCWSTR>(acl.path_.utf16()), DACL_SECURITY_INFORMATION,
                reinterpret_cast<PSECURITY_DESCRIPTOR>(const_cast<char*>(acl.original_.constData())));
        });
        for (const auto& item : {qMakePair(left + "/blocked", QString("0x1")), qMakePair(left + "/locked.txt", QString("0x1"))})
        {
            DWORD size = 0; GetFileSecurityW(reinterpret_cast<LPCWSTR>(item.first.utf16()), DACL_SECURITY_INFORMATION, nullptr, 0, &size); QVERIFY(size > 0);
            QByteArray original(qsizetype(size), '\0'); QVERIFY(GetFileSecurityW(reinterpret_cast<LPCWSTR>(item.first.utf16()), DACL_SECURITY_INFORMATION, original.data(), size, &size));
            changed.push_back({item.first, original}); PSECURITY_DESCRIPTOR restricted = nullptr;
            const auto sddl = ("D:(D;;" + item.second + ";;;WD)(A;;FA;;;WD)").toStdWString();
            QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &restricted, nullptr));
            const auto free = qScopeGuard([&] { LocalFree(restricted); });
            QVERIFY(SetFileSecurityW(reinterpret_cast<LPCWSTR>(item.first.utf16()), DACL_SECURITY_INFORMATION, restricted));
        }
        Request r; r.mode_ = "directory"; r.file1_ = left; r.file2_ = right; r.output_ = dir.filePath("out");
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        for (const auto& base : {QString{}, right})
        {
            r.base_ = base; const auto result = Execute(r, cancel, false);
            QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.outcome_, QString("Partial")); QCOMPARE(result.exitCode_, 2);
            QVERIFY(!result.directoryComplete_); QVERIFY(!result.Json()["coverage"].toObject()["scopeComplete"].toBool());
            QMap<QString, QJsonObject> rows; for (const auto& entry : result.entries_) rows.insert(entry.toObject()["path"].toString(), entry.toObject());
            QVERIFY(rows.contains("known.txt")); QVERIFY(rows["known.txt"]["status"] != "Error");
            for (const auto& path : {"blocked", "blocked/child", "locked.txt"})
            { QVERIFY2(rows[path]["status"] == "Error", qPrintable(QString(path) + ": " + QString::fromUtf8(QJsonDocument(rows[path]).toJson()))); QVERIFY(!rows[path]["errors"].toArray().isEmpty()); }
            QVERIFY_EXCEPTION_THROWN(MakeDirectoryPlan(r, result, {}), Failure);
            QVERIFY_EXCEPTION_THROWN(ValidateDirectory(result.directories_->front(), r.directory_, {}), Failure);
        }
        QVERIFY_EXCEPTION_THROWN(CaptureDirectory(left, {}, {}), Failure); // Mutation capture remains strict.
        r.base_.clear(); r.directory_.exclude_ = {"blocked", "locked.txt"};
        const auto filtered = Execute(r, cancel, false); QCOMPARE(filtered.completion_, QString("Complete")); QVERIFY(filtered.directoryComplete_); QCOMPARE(filtered.entries_.size(), 1);
    }
    void directoryFiltersAndMetadata()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r");
        for (const auto& root : {r.file1_, r.file2_}) { QVERIFY(QDir().mkpath(root + "/nested")); QVERIFY(QDir().mkpath(root + "/build")); }
        write(r.file1_ + "/nested/a.cpp", "left"); write(r.file2_ + "/nested/a.cpp", "same");
        write(r.file1_ + "/skip.txt", "excluded"); write(r.file1_ + "/build/only.cpp", "excluded subtree");
        r.directory_.include_ = {"*.cpp"}; r.directory_.exclude_ = {"build"};
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, false);
        QCOMPARE(result.completion_, QString("Complete")); QCOMPARE(result.entries_.size(), qsizetype(2));
        QCOMPARE(result.exitCode_, 1); QVERIFY(result.Json()["coverage"].toObject()["filtered"].toBool());
        const auto stamp = QDateTime::fromMSecsSinceEpoch(1700000000000LL);
        for (const auto& root : {r.file1_, r.file2_})
        { QFile f(root + "/nested/a.cpp"); QVERIFY(f.open(QIODevice::ReadWrite)); QVERIFY(f.setFileTime(stamp, QFileDevice::FileModificationTime)); }
        r.directory_.level_ = "metadata"; result = Execute(r, cancel, false);
        QCOMPARE(result.exitCode_, 0); QCOMPARE(result.Json()["coverage"].toObject()["comparisonLevel"].toString(), QString("metadata"));
        r.directory_.level_ = "bytes"; QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        r.directory_.include_ = {"nested/*.cpp"}; QCOMPARE(Execute(r, cancel, false).entries_.size(), qsizetype(2));
        r.directory_.include_ = {QString(257, 'a')}; QCOMPARE(Execute(r, cancel, false).error_, QString("InvalidDirectoryFilter"));
        const auto parsed = Parse({"app", "-file1", r.file1_, "-file2", r.file2_, "-exclude", "build;*.txt", "-directory-level", "metadata"}, true);
        QVERIFY(parsed.error_.isEmpty()); QCOMPARE(parsed.request_.directory_.exclude_.size(), qsizetype(2));
        QVERIFY(!Parse({"app", "-file1", "a", "-file2", "b", "-include", ""}, true).error_.isEmpty());
    }
    void directorySnapshotMutationAndKinds()
    {
        QTemporaryDir dir; const auto root = dir.filePath("root"); QVERIFY(QDir().mkpath(root)); write(root + "/a", "one");
        const auto first = CaptureDirectory(root, {}, {}); ValidateDirectory(first, {}, {});
        write(root + "/a", "changed"); QVERIFY_EXCEPTION_THROWN(ValidateDirectory(first, {}, {}), Failure);
        const auto second = CaptureDirectory(root, {}, {}); write(root + "/new", "one");
        QVERIFY_EXCEPTION_THROWN(ValidateDirectory(second, {}, {}), Failure);
        const auto third = CaptureDirectory(root, {}, {}); QVERIFY(QFile::remove(root + "/new"));
        QVERIFY_EXCEPTION_THROWN(ValidateDirectory(third, {}, {}), Failure);
        Request r; r.file1_ = root; r.file2_ = dir.filePath("right"); QVERIFY(QDir().mkpath(r.file2_ + "/a"));
        auto cancel = std::make_shared<std::atomic_bool>(false); auto result = Execute(r, cancel, false);
        QCOMPARE(result.entries_[0].toObject()["status"].toString(), QString("TypeConflict"));
        r.base_ = root + "/a"; QCOMPARE(Execute(r, cancel, false).error_, QString("ExpectedDirectory"));
        cancel->store(true); QCOMPARE(Execute(r, cancel, false).completion_, QString("Canceled"));
    }
    void directoryComparison()
    {
        QTemporaryDir dir; QDir root(dir.path()); QVERIFY(root.mkdir("l")); QVERIFY(root.mkdir("r"));
        write(dir.filePath("l/a"), "same"); write(dir.filePath("r/a"), "same");
        Request r; r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r"); auto cancel = std::make_shared<std::atomic_bool>(false);
        auto result = Execute(r, cancel, false); QCOMPARE(result.exitCode_, 0); QCOMPARE(result.operation_, QString("directory2"));
        write(dir.filePath("r/a"), "change"); QCOMPARE(Execute(r, cancel, false).exitCode_, 1);
        write(dir.filePath("l/b"), "new"); result = Execute(r, cancel, false); QCOMPARE(result.entries_.size(), qsizetype(2));
    }
    void consoleProcess()
    {
        QTemporaryDir dir; const auto a = dir.filePath("한글 a.cpp"), b = dir.filePath("공백 b.cpp"); write(a, "a\n"); write(b, "b\n");
        QProcess process; process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe", {"-file1", a, "-file2", b, "-format", "json"});
        QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 1);
        QJsonParseError error; const auto doc = QJsonDocument::fromJson(process.readAllStandardOutput(), &error);
        QCOMPARE(error.error, QJsonParseError::NoError); QCOMPARE(doc.object()["exitCode"].toInt(), 1); QVERIFY(process.readAllStandardError().isEmpty());
        process.start(QCoreApplication::applicationDirPath() + "/HyperCompare.exe", {"-headless", "-unknown"});
        QVERIFY(process.waitForFinished(5000)); QCOMPARE(process.exitCode(), 2);
        QVERIFY(!process.readAllStandardError().isEmpty());
    }
};
QTEST_GUILESS_MAIN(CompareTests)
#include "tstCompare.moc"
