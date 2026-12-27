#include "HyperCommanderUpdater/stdafx.h"
#include "HyperCommanderUpdater/updateArchive.hpp"
#include "commonLibs/layout/tagPackage.hpp"
#include "HyperCommanderUpdater/updateIndexService.hpp"
#include "HyperCommanderUpdater/updatePromotion.hpp"
#include "HyperCommanderUpdater/updateTransaction.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <iostream>
#include <map>
#include <thread>

namespace {
void ProcessPolicy(const QString& Directory) {
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("process-policy-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("process-fixture-directory");
    const Path Root(Fixture.path().toStdWString());
    const auto Check = [&](bool Expected, ProductProcessCheck Policy) {
        if (OtherProductProcesses(Root, 0, Policy) != Expected) throw std::runtime_error("process-policy-mismatch");
    };
    Check(false, ProductProcessCheck::Strict);
    unsigned Passed = 1;
    for (const auto& Mode : {QString("hidden"), QString("visible"), QString("embedded"), QString("editor")}) {
        const auto Image = QDir(Fixture.path()).filePath(Mode == "editor" ? "HyperEditor.exe" : "hc-plugin-host-x64.exe");
        if (QFile::exists(Image) && !QFile::remove(Image)) throw std::runtime_error("process-fixture-remove");
        if (!QFile::copy(QCoreApplication::applicationFilePath(), Image)) throw std::runtime_error("process-fixture-copy");
        HWND Parent = nullptr;
        if (Mode == "embedded") {
            Parent = CreateWindowExW(0, L"STATIC", L"Update embedded viewer test", WS_OVERLAPPEDWINDOW,
                0, 0, 120, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!Parent) throw std::runtime_error("process-fixture-parent");
            ShowWindow(Parent, SW_SHOWNOACTIVATE);
        }
        const auto CloseParent = qScopeGuard([&] { if (Parent) DestroyWindow(Parent); });
        QProcess Child;
        const auto Reap = qScopeGuard([&] { if (Child.state() != QProcess::NotRunning) { Child.kill(); Child.waitForFinished(5000); } });
        auto Environment = QProcessEnvironment::systemEnvironment();
        Environment.insert("PATH", QCoreApplication::applicationDirPath() + ";" + Environment.value("PATH"));
        Child.setProcessEnvironment(Environment);
        Child.start(Image, {"process-fixture", Mode, QString::number(reinterpret_cast<quintptr>(Parent))});
        if (!Child.waitForStarted(5000)) throw std::runtime_error("process-fixture-start");
        // Creating an embedded native child sends messages to its owner thread.
        // Keep that thread pumping while waiting for the fixture's ready signal.
        QByteArray Ready; const auto Until = GetTickCount64() + 5000;
        while (!Ready.contains("ready") && Child.state() != QProcess::NotRunning && GetTickCount64() < Until) {
            Child.waitForReadyRead(10); Ready += Child.readAllStandardOutput(); QCoreApplication::processEvents();
        }
        if (!Ready.contains("ready")) throw std::runtime_error("process-fixture-ready: " + Mode.toStdString() + ": " + Child.readAllStandardError().toStdString());
        Check(true, ProductProcessCheck::Strict);
        Check(Mode != "hidden", ProductProcessCheck::BeforeRestart);
        if (OtherProductProcesses(Root, unsigned(Child.processId()))) throw std::runtime_error("process-ignore-pid");
        Child.kill(); if (!Child.waitForFinished(5000)) throw std::runtime_error("process-fixture-exit");
        Check(false, ProductProcessCheck::Strict); ++Passed;
    }
    std::cout << "Process policy: " << Passed << " passed (strict, owned background, visible, embedded, other product)\n";
}
// The fixture must live on a local NTFS/ReFS volume and run without elevation.
void Transactions(const QString& Directory) {
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("update-transactions-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("transactions-fixture-directory");
    const auto Root = std::filesystem::weakly_canonical(Path(Fixture.path().toStdWString()));
    unsigned Passed = 0;
    const auto Reject = [&](const auto& Action, std::string_view Code) {
        try { Action(); } catch (const std::runtime_error& Error) { if (std::string_view(Error.what()).starts_with(Code)) { ++Passed; return; } throw; }
        throw std::runtime_error("negative-case-accepted: " + std::string(Code));
    };
    // Launch spellings that differ only in letter case or separators name the stored root.
    auto Lower = Root.wstring(); CharLowerBuffW(Lower.data(), DWORD(Lower.size()));
    if (Lower == Root.wstring()) throw std::runtime_error("transactions-fixture-case");
    Reject([&] { CheckInstallRoot(Path(Lower)); }, "update-install-root");
    if (InstallRoot(Path(Lower)) != Root || InstallRoot(Path(Root.generic_wstring())) != Root) throw std::runtime_error("install-root-spelling"); ++Passed;
    CheckInstallRoot(InstallRoot(Path(Lower))); ++Passed;
    std::wstring Short(32768, L'\0'); Short.resize(GetShortPathNameW(Root.c_str(), Short.data(), DWORD(Short.size())));
    if (!Short.empty() && !Short.starts_with(Root.wstring())) { if (InstallRoot(Path(Short)) != Root) throw std::runtime_error("install-root-short-name"); ++Passed; }
    // A junction keeps its own spelling and stays rejected.
    const auto Link = Root.parent_path() / (Root.filename().wstring() + L"-link");
    if (QProcess::execute("cmd.exe", {"/d", "/c", "mklink", "/J", QString::fromStdWString(Link.wstring()), QString::fromStdWString(Root.wstring())}) != 0)
        throw std::runtime_error("transactions-fixture-junction");
    { const auto Unlink = qScopeGuard([&] { RemoveDirectoryW(Link.c_str()); });
      if (InstallRoot(Link) != Link) throw std::runtime_error("install-root-junction"); ++Passed;
      Reject([&] { CheckInstallRoot(InstallRoot(Link)); }, "update-path-linked: " + Utf8(Link.wstring())); }
    // Failures name the file they concern.
    Reject([&] { ReadBounded(Root / L"missing.json", 16); }, "update-file-open: " + Utf8((Root / L"missing.json").wstring()));
    std::filesystem::create_directories(Root / L"Licenses"); std::ofstream(Root / L"Licenses/a.txt", std::ios::binary) << "notice";
    Reject([&] { VerifyProductFile(Root / L"Licenses/a.txt", "Licenses/a.txt", std::string(64, '0'), 6); }, "update-file-hash: Licenses/a.txt");
    Reject([&] { VerifyProductFile(Root / L"Licenses/a.txt", "Licenses/a.txt", std::string(64, '0'), 7); }, "update-file-size: Licenses/a.txt");
    // Unapplied transactions: the caller's own at any age, others after an hour.
    const auto Update = Root / L".update";
    const auto Make = [&](std::wstring_view Name, std::initializer_list<std::wstring_view> Files, bool Old) {
        const auto Tx = Update / Name; std::filesystem::create_directories(Tx);
        for (const auto File : Files) { std::filesystem::create_directories((Tx / File).parent_path()); std::ofstream(Tx / File, std::ios::binary) << "x"; }
        if (Old) {
            const auto Time = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
            for (const auto& Entry : std::filesystem::recursive_directory_iterator(Tx)) std::filesystem::last_write_time(Entry.path(), Time);
            std::filesystem::last_write_time(Tx, Time);
        }
        return Tx;
    };
    const auto Own = Make(L"00000000-0000-4000-8000-000000000001", {L"update-manifest.json", L"update-manifest.cat", L"portable.zip", L"portable.zip.AbC123", L"staging/Libs/a.dll"}, false);
    const auto Orphan = Make(L"00000000-0000-4000-8000-000000000002", {L"update-manifest.json", L"update-manifest.cat"}, true);
    const auto Empty = Make(L"00000000-0000-4000-8000-000000000003", {}, true);
    const auto Recent = Make(L"00000000-0000-4000-8000-000000000004", {L"update-manifest.json", L"portable.zip"}, false);
    const auto Ready = Make(L"00000000-0000-4000-8000-000000000005", {L"update-manifest.json", L"staging/HyperCommander.exe"}, true);
    const auto Applied = Make(L"00000000-0000-4000-8000-000000000006", {L"journal.json", L"update-manifest.json"}, true);
    const auto Unknown = Make(L"00000000-0000-4000-8000-000000000007", {L"update-manifest.json", L"notes.txt"}, true);
    const auto Other = Make(L"keep-me", {L"update-manifest.json"}, true);
    std::ofstream(Update / L"ready.json", std::ios::binary) << "{\"transaction\":\"00000000-0000-4000-8000-000000000005\"}";
    PruneTransactions(Root, Own, std::chrono::hours(1));
    for (const auto& Gone : {Own, Orphan, Empty}) { if (std::filesystem::exists(Gone)) throw std::runtime_error("prune-kept: " + Utf8(Gone.filename().wstring())); ++Passed; }
    for (const auto& Kept : {Recent / L"portable.zip", Ready / L"staging/HyperCommander.exe", Applied / L"journal.json", Unknown / L"notes.txt", Unknown / L"update-manifest.json", Other / L"update-manifest.json"}) {
        if (!std::filesystem::exists(Kept)) throw std::runtime_error("prune-removed: " + Utf8(Kept.lexically_relative(Update).wstring())); ++Passed;
    }
    // An unreadable reference may hide a prepared transaction: prune nothing.
    std::ofstream(Update / L"ready.json", std::ios::binary | std::ios::trunc) << "not json";
    const auto Hidden = Make(L"00000000-0000-4000-8000-000000000008", {L"update-manifest.json"}, true);
    Reject([&] { PruneTransactions(Root, {}, std::chrono::hours(1)); }, "update-json-invalid");
    if (!std::filesystem::exists(Hidden)) throw std::runtime_error("prune-unreadable-reference"); ++Passed;
    // A held root lock skips the optional cleanup at once but only delays a health check.
    const auto Held = CreateFileW((Update / L"lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (Held == INVALID_HANDLE_VALUE) throw std::runtime_error("transactions-fixture-lock");
    {   std::jthread Release([Held] { Sleep(300); CloseHandle(Held); });
        Reject([&] { PruneTransactions(Root, {}, std::chrono::hours(1)); }, "update-root-locked");
        const auto Started = GetTickCount64(); AcknowledgeTransaction(Root);
        if (GetTickCount64() - Started < 200) throw std::runtime_error("lock-wait-not-exercised"); ++Passed; }
    {   // Another account's indexer keeps hc-indexd.exe mapped: the image cannot be replaced, but it can be
        // renamed aside so the new file takes its place without waiting for that process.
        const auto Image = Root / L"held-image.exe", Prepared = Root / L"held-image.exe.hc-promote";
        wchar_t System[MAX_PATH]{}; GetSystemDirectoryW(System, MAX_PATH);
        if (!CopyFileW((Path(System) / L"PING.EXE").c_str(), Image.c_str(), FALSE)) throw std::runtime_error("aside-fixture-copy");
        std::wstring Command = L"\"" + Image.wstring() + L"\" -n 60 127.0.0.1";
        STARTUPINFOW Startup{sizeof(Startup)}; PROCESS_INFORMATION Running{};
        if (!CreateProcessW(Image.c_str(), Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &Startup, &Running))
            throw std::runtime_error("aside-fixture-start");
        const auto EndFixture = qScopeGuard([&] { TerminateProcess(Running.hProcess, 0); WaitForSingleObject(Running.hProcess, 5000);
            CloseHandle(Running.hThread); CloseHandle(Running.hProcess); });
        std::ofstream(Prepared, std::ios::binary | std::ios::trunc) << "new indexer image";
        if (MoveFileExW(Prepared.c_str(), Image.c_str(), MOVEFILE_REPLACE_EXISTING)) throw std::runtime_error("aside-running-image-replaced");
        if (!ImageRunning(Image, false) || !ImageRunning(Image)) throw std::runtime_error("aside-image-not-running"); ++Passed;
        MoveOverRunningImage(Prepared, Image);
        if (ReadBounded(Image, 64) != "new indexer image" || WaitForSingleObject(Running.hProcess, 0) != WAIT_TIMEOUT)
            throw std::runtime_error("aside-placement"); ++Passed;
        if (RemoveRetiredImages(Image) != 0) throw std::runtime_error("aside-removed-while-running");
        TerminateProcess(Running.hProcess, 0); WaitForSingleObject(Running.hProcess, 5000);
        if (RemoveRetiredImages(Image) != 1 || std::filesystem::exists(Prepared)) throw std::runtime_error("aside-cleanup"); ++Passed; }
    {   // A standard token that may not delete a carrier (protected installation) fails at once instead of waiting
        // the denial out for 5 s per file on every start; the elevated --promote retires there. A read-only
        // carrier gives the same ERROR_ACCESS_DENIED without an ACL fixture.
        const auto Carriers = Root / L"Libs/RootFiles"; std::filesystem::create_directories(Carriers);
        std::string Listed;
        for (const auto Name : {L"HyperCompare.exe", L"HyperCompareCli.exe"}) {
            const auto Bytes = "carried " + Utf8(Name);
            std::ofstream(Carriers / Name, std::ios::binary) << Bytes; std::ofstream(Root / Name, std::ios::binary) << Bytes;
            Listed += std::string(Listed.empty() ? "" : ",") + "{\"path\":\"Libs/RootFiles/" + Utf8(Name) + "\",\"sha256\":\"" + HashBytes(Bytes)
                + "\",\"size\":" + std::to_string(Bytes.size()) + '}';
        }
        std::ofstream(Root / L"product-inventory.json", std::ios::binary | std::ios::trunc) << "{\"files\":[" + Listed + "]}";
        const auto Locked = Carriers / L"HyperCompare.exe";
        if (!SetFileAttributesW(Locked.c_str(), FILE_ATTRIBUTE_READONLY)) throw std::runtime_error("retire-fixture-attributes");
        const auto Started = GetTickCount64(); const auto Denied = RetireCarriers(Root); const auto Elapsed = GetTickCount64() - Started;
        SetFileAttributesW(Locked.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (Elapsed >= 2000 || Denied.error_ != "update-retire-access-denied" || !std::filesystem::exists(Locked)
            || Denied.removed_ != std::vector<std::string>{"Libs/RootFiles/HyperCompareCli.exe"})
            throw std::runtime_error("retire-access-denied: " + std::to_string(Elapsed) + " ms, " + Denied.error_); ++Passed;
        const auto Retired = RetireCarriers(Root);
        if (!Retired.retired_ || !Retired.error_.empty() || Retired.removed_ != std::vector<std::string>{"Libs/RootFiles/HyperCompare.exe"}
            || std::filesystem::exists(Carriers)) throw std::runtime_error("retire-after-access-denied: " + Retired.error_); ++Passed; }
    std::cout << "Transactions: " << Passed << " passed (install root spelling, error paths, unapplied cleanup, lock wait, running image aside, carrier retirement without waiting on a denial)\n";
}
// 운반 파일의 설치와 정리만 검사한다. 임시 루트의 파일은 실행하지 않는다.
void SearchCarrier(const QString& Directory, const hc::update::Path& Source)
{
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("search-carrier-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("search-carrier-fixture");
    const auto Root = std::filesystem::weakly_canonical(Path(Fixture.path().toStdWString()));
    const auto Carrier = Root / L"Libs/RootFiles/HyperSearch.exe", Image = Root / L"HyperSearch.exe";
    std::filesystem::create_directories(Carrier.parent_path());
    std::filesystem::copy_file(Source, Carrier);
    const auto Hash = HashFile(Carrier);
    const auto Inventory = "{\"files\":[{\"path\":\"Libs/RootFiles/HyperSearch.exe\",\"sha256\":\"" + Hash
        + "\",\"size\":" + std::to_string(std::filesystem::file_size(Carrier)) + "}]}";
    DurableWrite(Root / L"product-inventory.json", Inventory);
    const auto Result = PromoteRootFiles(Root);
    if (Result.status_ != PromotionStatus::Done || Result.promoted_ != std::vector<std::string>{"HyperSearch.exe"}
        || HashFile(Image) != Hash || !PromoteRootFiles(Root).promoted_.empty())
        throw std::runtime_error("search-carrier-promotion: " + Result.error_);
    if (!RetireCarriers(Root).retired_ || std::filesystem::exists(Carrier) || HashFile(Image) != Hash)
        throw std::runtime_error("search-carrier-retirement");
    std::cout << "Search carrier: promotion, hash, repeat, retirement passed\n";
}

// The unsigned contract test starts with a current DLL. Package tests publish a signed DLL too.
void SshCarriers(const QString& Directory, const QString& SignedRoot = {})
{
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("ssh-promotion-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("ssh-fixture");
    const auto Root = std::filesystem::weakly_canonical(Path(Fixture.path().toStdWString()));
    const auto Package = Path(L"Addons/WFX/HyperSsh");
    const auto Final = Root / Package, Carrier = Root / L"Libs/RootFiles" / Package;
    const auto Active = Root / L".update/active.json", User = Root / L"Addons/WFX/Other/plugin.wfx64";
    std::filesystem::create_directories(Carrier);
    std::filesystem::create_directories(User.parent_path());
    std::filesystem::create_directories(Active.parent_path());
    std::ofstream(User) << "user";
    std::string Listed;
    const auto Inventory = [&](const std::string& Rows) {
        std::ofstream(Root / L"product-inventory.json", std::ios::binary) << "{\"files\":[" << Rows << "]}";
    };
    const auto Reject = [&](const std::string& Rows) {
        Inventory(Rows);
        if (PromoteRootFiles(Root).status_ != PromotionStatus::Failed || RetireCarriers(Root).retired_)
            throw std::runtime_error("ssh-inventory-accepted");
    };
    for (const auto Leaf : {"HyperSsh.json", "source-lock.json", "HyperSsh.dll"}) {
        const auto File = Carrier / Leaf;
        if (!SignedRoot.isEmpty() && File.extension() == L".dll")
            std::filesystem::copy_file(Path(SignedRoot.toStdWString()) / L"HyperCommanderUpdater.exe", File);
        else std::ofstream(File, std::ios::binary) << Leaf;
        if (!Listed.empty()) Listed += ',';
        Listed += std::string("{\"path\":\"Libs/RootFiles/Addons/WFX/HyperSsh/") + Leaf + "\",\"sha256\":\"" + HashFile(File)
            + "\",\"size\":" + std::to_string(std::filesystem::file_size(File)) + '}';
        if (File.extension() == L".json") Reject(Listed);
    }
    Reject("{\"path\":\"Libs/ssh.dll\"}");
    Reject(Listed + ",{\"path\":\"Addons/WFX/HyperSsh/HyperSsh.json\"}");
    Reject(Listed + ',' + Listed);
    Reject(Listed + ",{\"path\":\"Libs/RootFiles/Addons/WFX/HyperSsh/extra\"}");
    Reject(std::string(Listed).replace(Listed.find("HyperSsh"), 8, "hyperssh"));
    Inventory(Listed);
    const auto Activate = [&] { std::ofstream(Active) << "{\"transaction\":\"00000000-0000-4000-8000-0000000000a3\"}"; };
    Activate();
    if (PromoteRootFiles(Root).status_ != PromotionStatus::Done || RetireCarriers(Root).retired_ || std::filesystem::exists(Final))
        throw std::runtime_error("ssh-before-health");
    std::filesystem::remove(Active);
    std::filesystem::create_directories(Final);
    const auto Dll = Final / "HyperSsh.dll", Manifest = Final / "HyperSsh.json";
    std::ofstream(Dll) << "user";
    if (PromoteRootFiles(Root).status_ != PromotionStatus::Foreign || HashFile(Dll) != HashBytes("user"))
        throw std::runtime_error("ssh-foreign");
    std::filesystem::remove(Dll);
    if (SignedRoot.isEmpty()) std::filesystem::copy_file(Carrier / Dll.filename(), Dll);
    const auto Blocker = Final / "HyperSsh.json.hc-promote";
    std::filesystem::create_directory(Blocker);
    if (PromoteRootFiles(Root).status_ != PromotionStatus::Failed || std::filesystem::exists(Final / "source-lock.json")
        || std::filesystem::exists(Dll) != SignedRoot.isEmpty() || RetireCarriers(Root).retired_)
        throw std::runtime_error("ssh-placement-rollback");
    std::filesystem::remove(Blocker);
    const auto Result = PromoteRootFiles(Root);
    if (Result.promoted_.size() != (SignedRoot.isEmpty() ? 2 : 3) || !PromoteRootFiles(Root).promoted_.empty())
        throw std::runtime_error("ssh-retry: " + Result.error_);
    const auto Tx = Root / L".update/00000000-0000-4000-8000-0000000000a3";
    std::filesystem::create_directories(Tx / "backup");
    std::filesystem::rename(Manifest, Tx / "backup/0");
    std::ofstream(Manifest) << "new";
    const auto Index = Root / "product-inventory.json";
    std::ofstream(Tx / "journal.json") << "{\"schema\":1,\"state\":\"installed\",\"files\":["
        << "{\"path\":\"Addons/WFX/HyperSsh/HyperSsh.json\",\"existed\":true,\"original\":\"" << HashFile(Tx / "backup/0")
        << "\",\"replacement\":\"" << HashBytes("new") << "\",\"size\":3},"
        << "{\"path\":\"product-inventory.json\",\"existed\":true,\"original\":\"" << HashFile(Index)
        << "\",\"replacement\":\"" << HashFile(Index) << "\",\"size\":" << std::filesystem::file_size(Index) << "}]}";
    Activate();
    RecoverTransaction(Root);
    std::ofstream(Carrier / "source-lock.json") << "modified";
    if (HashFile(Manifest) != HashBytes("HyperSsh.json") || !RetireCarriers(Root).retired_
        || HashFile(Carrier / "source-lock.json") != HashBytes("modified") || HashFile(User) != HashBytes("user")
        || std::filesystem::exists(Carrier / "HyperSsh.dll")) throw std::runtime_error("ssh-recovery");
}

// Use an existing product-signed x64 image for the transport test. Real plugin
// admission and the embedded manifest are exercised by the separate tag smoke test.
void TagCarriers(const QString& Directory, const QString& SignedRoot)
{
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("tag-promotion-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("tag-promotion-fixture");
    const auto Root = std::filesystem::weakly_canonical(Path(Fixture.path().toStdWString()));
    const auto Ready = [&] { return hc::layout::TagPackageReady(QString::fromStdWString(Root.wstring())); };
    const auto Carrier = Root / L"Libs/RootFiles";
    const auto Package = Path(L"Addons/WDX/HyperTag");
    std::filesystem::create_directories(Carrier / Package);
    std::map<Path, std::string> Preserved;
    for (const auto Name : {L"meta/meta.db", L"Addons/WDX/User/other.wdx64", L"config/settings.json"}) {
        const auto File = Root / Name;
        std::filesystem::create_directories(File.parent_path());
        std::ofstream(File, std::ios::binary) << Utf8(Name);
        Preserved.emplace(File, HashFile(File));
    }
    const auto Verify = [&] {
        for (const auto& [File, Hash] : Preserved)
            if (HashFile(File) != Hash) throw std::runtime_error("tag-preservation: " + Utf8(File.wstring()));
    };
    std::string Listed;
    std::map<Path, std::string> Installed;
    for (const auto Leaf : {L"hc_tag_core.dll", L"hypertag.json", L"source-lock.json"}) {
        const auto Name = Package / Leaf, File = Carrier / Name;
        if (Name.extension() == L".dll") std::filesystem::copy_file(Path(SignedRoot.toStdWString()) / L"HyperCommanderUpdater.exe", File);
        else std::ofstream(File, std::ios::binary) << "{}";
        Installed.emplace(Name, HashFile(File));
        if (!Listed.empty()) Listed += ',';
        Listed += "{\"path\":\"Libs/RootFiles/" + Utf8(Name.generic_wstring()) + "\",\"sha256\":\"" + HashFile(File)
            + "\",\"size\":" + std::to_string(std::filesystem::file_size(File)) + '}';
    }
    const auto Inventory = "{\"files\":[" + Listed + "]}";
    std::ofstream(Root / L"product-inventory.json", std::ios::binary) << Inventory;
    const auto Tx = Root / L".update/00000000-0000-4000-8000-0000000000a2";
    std::filesystem::create_directories(Tx / L"backup");
    const auto Activate = [&] {
        std::ofstream(Root / L".update/active.json", std::ios::binary) << "{\"transaction\":\"00000000-0000-4000-8000-0000000000a2\"}";
    };
    Activate();
    if (Ready() || !PromoteRootFiles(Root).promoted_.empty() || RetireCarriers(Root).retired_ || std::filesystem::exists(Root / Package))
        throw std::runtime_error("tag-before-health");
    std::filesystem::remove(Root / L".update/active.json");
    // Block the second atomic placement. Kill only our own test process after it
    // has published the first file, leaving the other two for a fresh process.
    std::filesystem::create_directories(Root / Package);
    {
        const auto Blocker = Root / Package / L"source-lock.json.hc-promote";
        const auto Held = CreateFileW(Blocker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (Held == INVALID_HANDLE_VALUE) throw std::runtime_error("tag-blocker");
        const auto Unlock = qScopeGuard([&] { CloseHandle(Held); });
        QProcess Child;
        Child.start(QCoreApplication::applicationFilePath(), {"promote", QString::fromStdWString(Root.wstring())});
        if (!Child.waitForStarted()) throw std::runtime_error("tag-start");
        const auto Until = GetTickCount64() + 30000;
        while (!std::filesystem::exists(Root / Package / L"hc_tag_core.dll") && GetTickCount64() < Until)
            if (Child.waitForFinished(10)) throw std::runtime_error("tag-ended-before-interruption: " + Child.readAllStandardOutput().toStdString());
        Child.kill();
        if (!Child.waitForFinished(5000) || !std::filesystem::exists(Root / Package / L"hc_tag_core.dll")
            || std::filesystem::exists(Root / Package / L"hypertag.json")) throw std::runtime_error("tag-not-interrupted");
    }
    if (Ready() || RetireCarriers(Root).retired_) throw std::runtime_error("tag-premature-retirement");
    const auto Result = PromoteRootFiles(Root);
    if (!Ready() || Result.promoted_.size() != 2 || !PromoteRootFiles(Root).promoted_.empty() || !RetireCarriers(Root).retired_) throw std::runtime_error("tag-promotion: " + Result.error_);
    Verify();
    // Model a subsequent transaction after retirement. The original JSON is
    // restored from the backup, while the carried copy remains absent.
    const auto Json = Package / L"hypertag.json";
    for (const auto& [Name, Hash] : Installed)
        if (HashFile(Root / Name) != Hash || std::filesystem::exists(Carrier / Name)) throw std::runtime_error("tag-retirement");
    std::filesystem::rename(Root / Json, Tx / L"backup/0");
    std::ofstream(Root / Json, std::ios::binary) << "new";
    if (Ready()) throw std::runtime_error("tag-modified-json");
    std::ofstream(Tx / L"journal.json", std::ios::binary) << "{\"schema\":1,\"state\":\"installed\",\"files\":["
        << "{\"path\":\"Addons/WDX/HyperTag/hypertag.json\",\"existed\":true,\"original\":\"" << Installed.at(Json)
        << "\",\"replacement\":\"" << HashBytes("new") << "\",\"size\":2},"
        << "{\"path\":\"product-inventory.json\",\"existed\":true,\"original\":\"" << HashBytes(Inventory)
        << "\",\"replacement\":\"" << HashBytes(Inventory) << "\",\"size\":" << Inventory.size() << "}]}";
    Activate();
    RecoverTransaction(Root);
    if (!Ready()) throw std::runtime_error("tag-after-recovery");
    Verify();
    for (const auto& [Name, Hash] : Installed) {
        if (HashFile(Root / Name) != Hash) throw std::runtime_error("tag-rollback");
        std::filesystem::remove(Root / Name);
    }
    Verify();
    std::cout << "Tag carriers: promotion, retirement, recovery, removal and " << Preserved.size() << " user hashes passed\n";
}
// Copies of carried root files (HyperCompare) to ROOT. Signed holds a signed Release
// tree: its Libs/RootFiles carriers and HyperCommanderUpdater.exe as another product file.
void Promotion(const QString& Directory, const QString& SignedRoot) {
    SearchCarrier(Directory, hc::update::Path(SignedRoot.toStdWString()) / L"Libs/RootFiles/HyperSearch.exe");
    using namespace hc::update;
    QTemporaryDir Fixture(QDir(Directory).absoluteFilePath("update-promotion-XXXXXX"));
    if (!Fixture.isValid()) throw std::runtime_error("promotion-fixture-directory");
    const auto Root = std::filesystem::weakly_canonical(Path(Fixture.path().toStdWString())); const Path Signed(SignedRoot.toStdWString());
    const auto Gui = Root / L"HyperCompare.exe", Cli = Root / L"HyperCompareCli.exe", Carriers = Root / L"Libs/RootFiles";
    const auto Other = Signed / L"HyperCommanderUpdater.exe";
    std::filesystem::create_directories(Carriers); std::string Listed;
    for (const auto Name : {L"HyperCompare.exe", L"HyperCompareCli.exe"}) {
        std::filesystem::copy_file(Signed / L"Libs/RootFiles" / Name, Carriers / Name);
        Listed += std::string(Listed.empty() ? "" : ",") + "{\"path\":\"Libs/RootFiles/" + Utf8(Name) + "\",\"sha256\":\"" + HashFile(Carriers / Name)
            + "\",\"size\":" + std::to_string(std::filesystem::file_size(Carriers / Name)) + '}';
    }
    const auto InventoryBytes = "{\"files\":[" + Listed + "]}";
    std::ofstream(Root / L"product-inventory.json", std::ios::binary) << InventoryBytes;
    unsigned Passed = 0;
    const auto Expect = [&](PromotionStatus Status, std::size_t Copied, std::string_view Step) {
        const auto Result = PromoteRootFiles(Root);
        if (Result.status_ != Status || Result.promoted_.size() != Copied)
            throw std::runtime_error("promotion-" + std::string(Step) + ": " + PromotionStatusName(Result.status_) + " " + std::to_string(Result.promoted_.size()) + " " + Result.error_);
        ++Passed; return Result;
    };
    const auto Current = [&](const Path& Copy) { return std::filesystem::exists(Copy) && HashFile(Copy) == HashFile(Carriers / Copy.filename()); };
    const auto Require = [&](bool Value, const char* Step) { if (!Value) throw std::runtime_error(std::string("promotion-") + Step); ++Passed; };
    // A new folder gets both copies, the worker first; a second run changes nothing.
    const auto Fresh = Expect(PromotionStatus::Done, 2, "fresh");
    Require(Current(Gui) && Current(Cli) && Fresh.promoted_.front() == "HyperCompareCli.exe", "fresh-copies");
    Expect(PromotionStatus::Done, 0, "current");
    // An older product-signed copy is replaced and an interrupted temporary removed.
    std::filesystem::copy_file(Other, Gui, std::filesystem::copy_options::overwrite_existing);
    std::ofstream(Root / L"HyperCompare.exe.hc-promote", std::ios::binary) << "partial";
    Expect(PromotionStatus::Done, 1, "stale");
    Require(Current(Gui) && !std::filesystem::exists(Root / L"HyperCompare.exe.hc-promote"), "stale-replaced");
    // A file without the product signature is the user's: the bundle stays as it is.
    std::filesystem::copy_file(Path(QCoreApplication::applicationFilePath().toStdWString()), Cli, std::filesystem::copy_options::overwrite_existing);
    const auto UserHash = HashFile(Cli);
    std::filesystem::copy_file(Other, Gui, std::filesystem::copy_options::overwrite_existing); const auto OldGui = HashFile(Gui);
    Expect(PromotionStatus::Foreign, 0, "foreign");
    Require(HashFile(Cli) == UserHash && HashFile(Gui) == OldGui, "foreign-kept");
    // A running copy defers the whole bundle.
    std::filesystem::copy_file(Other, Cli, std::filesystem::copy_options::overwrite_existing);
    {   STARTUPINFOW Startup{sizeof(Startup)}; PROCESS_INFORMATION Process{}; std::wstring Command = L"\"" + Cli.wstring() + L"\"";
        if (!CreateProcessW(Cli.c_str(), Command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, Root.c_str(), &Startup, &Process))
            throw std::runtime_error("promotion-fixture-process");
        const auto Reap = qScopeGuard([&] { TerminateProcess(Process.hProcess, 0); WaitForSingleObject(Process.hProcess, 5000); CloseHandle(Process.hThread); CloseHandle(Process.hProcess); });
        Expect(PromotionStatus::Busy, 0, "busy");
        Require(HashFile(Gui) == OldGui && !Current(Cli), "busy-kept"); }
    Expect(PromotionStatus::Done, 2, "after-busy");
    // A changed carrier never reaches ROOT.
    std::filesystem::remove(Gui);
    const auto Flip = [&] { std::fstream File(Carriers / L"HyperCompare.exe", std::ios::binary | std::ios::in | std::ios::out); File.seekg(4096); char Byte = 0; File.read(&Byte, 1); File.seekp(4096); Byte ^= 1; File.write(&Byte, 1); };
    Flip();
    const auto Tampered = Expect(PromotionStatus::Failed, 0, "tampered");
    Require(!std::filesystem::exists(Gui) && Tampered.error_.starts_with("update-file-hash"), "tampered-rejected");
    Flip(); Expect(PromotionStatus::Done, 1, "restored");
    // Concurrent instances copy once.
    std::filesystem::remove(Gui); std::filesystem::remove(Cli);
    {   PromotionResult First, Second;
        { std::jthread A([&] { First = PromoteRootFiles(Root); }); std::jthread B([&] { Second = PromoteRootFiles(Root); }); }
        Require(First.status_ == PromotionStatus::Done && Second.status_ == PromotionStatus::Done && First.promoted_.size() + Second.promoted_.size() == 2
            && Current(Gui) && Current(Cli), "concurrent"); }
    // A folder this user cannot write fails with the access error the product turns into an elevation offer.
    std::filesystem::remove(Gui);
    const auto Account = QProcessEnvironment::systemEnvironment().value("USERNAME"); const auto Folder = QString::fromStdWString(Root.wstring());
    if (QProcess::execute("icacls.exe", {Folder, "/deny", Account + ":(WD,AD)"}) != 0) throw std::runtime_error("promotion-fixture-acl");
    {   const auto Allow = qScopeGuard([&] { QProcess::execute("icacls.exe", {Folder, "/remove:d", Account}); });
        const auto Denied = Expect(PromotionStatus::Failed, 0, "read-only");
        Require(Denied.win32_ == ERROR_ACCESS_DENIED && Denied.error_.starts_with("update-promote-access") && !std::filesystem::exists(Gui), "read-only-reported"); }
    Expect(PromotionStatus::Done, 1, "writable-again");
    // An applied update awaiting its health check takes the copies into its journal:
    // the listed GUI as its replacement, the unlisted worker in "promoted". Recovery
    // then restores the backed-up GUI and removes the worker.
    const auto Tx = Root / L".update/00000000-0000-4000-8000-0000000000a1"; std::filesystem::create_directories(Tx / L"backup");
    std::filesystem::copy_file(Other, Tx / L"backup/0"); const auto Previous = HashFile(Other);
    const std::string OldInventory = "{\"files\":[]}"; std::ofstream(Tx / L"backup/1", std::ios::binary) << OldInventory;
    const auto Journal = [&](std::string_view State, std::string_view Replacement) {
        std::ofstream(Tx / L"journal.json", std::ios::binary | std::ios::trunc) << "{\"schema\":1,\"state\":\"" << State << "\",\"files\":["
            << "{\"path\":\"HyperCompare.exe\",\"existed\":true,\"original\":\"" << Previous << "\",\"replacement\":\"" << Replacement << "\",\"size\":" << std::filesystem::file_size(Other) << "},"
            << "{\"path\":\"product-inventory.json\",\"existed\":true,\"original\":\"" << HashBytes(OldInventory) << "\",\"replacement\":\"" << HashBytes(InventoryBytes) << "\",\"size\":" << OldInventory.size() << "}]}";
    };
    std::filesystem::remove(Gui); std::filesystem::remove(Cli);
    std::ofstream(Root / L".update/active.json", std::ios::binary) << "{\"transaction\":\"00000000-0000-4000-8000-0000000000a1\"}";
    Journal("applying", ""); Expect(PromotionStatus::Pending, 0, "transaction-not-installed");
    Journal("installed", std::string(64, 'a')); Expect(PromotionStatus::Pending, 0, "transaction-other-replacement");
    Require(!std::filesystem::exists(Gui) && !std::filesystem::exists(Cli), "pending-untouched");
    Journal("installed", ""); Expect(PromotionStatus::Done, 2, "transaction");
    const auto Recorded = ParseJson(ReadBounded(Tx / L"journal.json", 65536));
    Require(Recorded.At("files", Json::Kind::Array).array_.front().At("replacement", Json::Kind::String).text_ == HashFile(Gui)
        && Recorded.At("promoted", Json::Kind::Array).array_.size() == 1
        && Recorded.At("promoted", Json::Kind::Array).array_.front().At("path", Json::Kind::String).text_ == "HyperCompareCli.exe", "transaction-journal");
    RecoverTransaction(Root);
    Require(HashFile(Gui) == Previous && !std::filesystem::exists(Cli) && ReadBounded(Root / L"product-inventory.json", 65536) == OldInventory
        && !std::filesystem::exists(Root / L".update/active.json"), "transaction-recovered");
    // The carriers stay while anything reads them: a ROOT copy that is not current is copied from
    // them, and an update awaiting its health check verifies them. Then they go. The recovery above
    // restored the empty inventory; list the carriers again.
    std::ofstream(Root / L"product-inventory.json", std::ios::binary | std::ios::trunc) << InventoryBytes;
    {   const auto Kept = RetireCarriers(Root);
        Require(!Kept.retired_ && Kept.removed_.empty() && std::filesystem::exists(Carriers / L"HyperCompare.exe"), "retire-stale-kept"); }
    Expect(PromotionStatus::Done, 2, "before-retire");
    std::ofstream(Root / L".update/active.json", std::ios::binary) << "{\"transaction\":\"00000000-0000-4000-8000-0000000000a1\"}";
    {   const auto Kept = RetireCarriers(Root);
        Require(!Kept.retired_ && Kept.removed_.empty() && std::filesystem::exists(Carriers / L"HyperCompareCli.exe"), "retire-awaits-health-check"); }
    std::filesystem::remove(Root / L".update/active.json");
    // A carrier that differs from the inventory is the user's and stays with its folder.
    Flip();
    {   const auto Partial = RetireCarriers(Root);
        Require(Partial.retired_ && Partial.removed_ == std::vector<std::string>{"Libs/RootFiles/HyperCompareCli.exe"}
            && std::filesystem::exists(Carriers / L"HyperCompare.exe") && !std::filesystem::exists(Carriers / L"HyperCompareCli.exe"), "retire-user-file-kept"); }
    Flip();
    {   const auto Retired = RetireCarriers(Root);
        Require(Retired.retired_ && Retired.removed_ == std::vector<std::string>{"Libs/RootFiles/HyperCompare.exe"} && !std::filesystem::exists(Carriers), "retired"); }
    // Without carriers current ROOT copies are still done; a lost copy now needs a reinstall.
    Expect(PromotionStatus::Done, 0, "retired-current");
    std::filesystem::remove(Gui);
    Expect(PromotionStatus::Failed, 0, "retired-missing");
    std::cout << "Promotion: " << Passed << " passed (fresh, current, stale, temporary, foreign, busy, tampered, concurrent, read-only, active update, recovery and carrier retirement)\n";
}
}

int main(int Count, char** Arguments) {
    QCoreApplication App(Count, Arguments); const auto Args = App.arguments(); using namespace hc::update;
    const auto Native = [](const QString& Value) { return Path(Value.toStdWString()); };
    const auto Release = [&](const QString& Directory) { const auto Root = Native(Directory); return ParseManifest(AuthenticateManifest(Root / L"update-manifest.cat", Root / L"update-manifest.json")); };
    try {
        if (Args.size() == 4 && Args[1] == "process-fixture") {
            HWND Window = nullptr;
            if (Args[2] == "visible" || Args[2] == "embedded") {
                const auto Parent = reinterpret_cast<HWND>(Args[3].toULongLong());
                Window = CreateWindowExW(0, L"STATIC", L"Update plugin window test",
                    Parent ? WS_CHILD | WS_VISIBLE : WS_OVERLAPPEDWINDOW, 0, 0, 100, 60,
                    Parent, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (!Window) throw std::runtime_error("process-fixture-window");
                ShowWindow(Window, SW_SHOWNOACTIVATE);
            }
            std::cout << "ready\n" << std::flush;
            return App.exec();
        } else if (Args.size() == 3 && Args[1] == "process-policy") ProcessPolicy(Args[2]);
        else if (Args.size() == 4 && Args[1] == "ssh-carriers") SshCarriers(Args[2], Args[3]);
        else if (Args.size() == 4 && Args[1] == "tag-carriers") TagCarriers(Args[2], Args[3]);
        else if (Args.size() == 4 && Args[1] == "search-carrier") SearchCarrier(Args[2], Native(Args[3]));
        else if (Args.size() == 3 && Args[1] == "transactions") Transactions(Args[2]);
        else if (Args.size() == 2 && Args[1] == "contract") {
            unsigned Passed = 0;
            const auto Reject = [&](const auto& Action) { try { Action(); } catch (const std::exception&) { ++Passed; return; } throw std::runtime_error("negative-case-accepted"); };
            for (const auto Path : {"HyperSearch.exe", "Libs/RootFiles/HyperSearch.exe"}) { CheckProductRelative(Path); ++Passed; }
            for (const auto Path : {"HyperSearch.json", "HyperSearch.exe.bak", "HyperSearch/HyperSearch.exe"})
                Reject([&] { CheckProductRelative(Path); });
            // Both the installed inventory (with or without avfilter) and its replacement
            // go through ParseInventory. No new required file may strand an old installation.
            for (const bool WithFilter : {false, true}) {
                std::string Entries;
                for (const auto* Name : {"HyperCommander.exe", "HyperCommanderAdmin.exe", "HyperEditor.exe",
                         "Libs/platforms/qwindows.dll", "Libs/ffmpeg/avcodec-63.dll", "Libs/ffmpeg/avfilter-12.dll"}) {
                    if (!WithFilter && std::string_view(Name) == "Libs/ffmpeg/avfilter-12.dll") continue;
                    if (!Entries.empty()) Entries += ',';
                    Entries += std::string(R"({"path":")") + Name + R"(","sha256":")" + HashBytes(Name) + R"(","size":1})";
                }
                const auto Parsed = ParseInventory(
                    R"({"schemaVersion":1,"product":"HyperCommander","configuration":"Release","layoutVersion":1,)"
                    R"("updaterProtocol":1,"version":"2026.12.25.1","files":[)" + Entries + "]}");
                if (Parsed.files_.size() != (WithFilter ? 6 : 5)) throw std::runtime_error("ffmpeg-update-layout");
                ++Passed;
            }
            QTemporaryDir HashDir;
            if (!HashDir.isValid()) throw std::runtime_error("hash-fixture");
            SshCarriers(HashDir.path());
            const auto HashPath = Native(HashDir.filePath("abc.bin"));
            std::ofstream(HashPath, std::ios::binary) << "abc";
            const std::string ExpectedSha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
            if (HashBytes("abc") != ExpectedSha || HashFile(HashPath, 3) != ExpectedSha) throw std::runtime_error("sha256-abc");
            ++Passed;
            Reject([&] { HashFile(HashPath, 2); });
            const auto Value = ParseJson("{\"n\":18446744073709551615,\"s\":\"\\ud83d\\ude00\",\"ok\":true,\"v\":[null,2]}");
            if (Value.At("n", Json::Kind::Number).number_ != UINT64_MAX || Value.At("s", Json::Kind::String).text_ != "\xf0\x9f\x98\x80") throw std::runtime_error("valid-json"); ++Passed;
            for (const auto Text : {"{\"a\":1,\"a\":2}", "{\"a\":01}", "{\"a\":-1}", "{\"a\":1.5}", "{\"a\":18446744073709551616}", "\"\\ud800\"", "{}x", "[1,]"}) Reject([&] { ParseJson(Text); });
            Reject([&] { ParseJson(std::string(25, '[') + "0" + std::string(25, ']')); });
            Reject([&] { Value.At("missing", Json::Kind::String); });
            for (const auto Text : {"../a", "C:/a", "a\\b", "a/file:stream", "a/NUL.txt", "a/CONIN$", "a/COM1", "a/file.", "a//b", "a/"}) Reject([&] { CheckRelative(Text); });
            for (const auto Text : {"meta/meta.db",
                    "Addons/WFX/HyperSsh/extra.dll", "Addons/WFX/Other/plugin.wfx64", "Addons/WDX/Other/plugin.wdx64", "Addons/WDX/HyperTag/user.wdx64", "HyperCommander.json", "HyperIndexer.json", "hc-indexd.exe.bak", "config/settings.json", "Addons/WCX/User/a.dll", ".update/active.json", "Plugins/User/a.dll", "HyperCompareOther.exe", "HyperCompareCli.exe.bak"}) Reject([&] { CheckProductRelative(Text); });
            for (const auto Text : {"Addons/WFX/HyperSsh/HyperSsh.dll", "Addons/WFX/HyperSsh/HyperSsh.json", "Addons/WFX/HyperSsh/source-lock.json",
                    "Addons/WDX/HyperTag/hc_tag_core.dll", "Addons/WDX/HyperTag/hypertag.json", "Addons/WDX/HyperTag/source-lock.json",
                    "Libs/ffmpeg/avfilter-12.dll", "Licenses/FFmpeg/licenses/libass.txt", "Licenses/FFmpeg/licenses/fribidi.txt",
                    "Licenses/FFmpeg/licenses/freetype.txt", "Licenses/FFmpeg/licenses/harfbuzz.txt",
                    "Libs/ExifTool/exiftool.exe", "Libs/ExifTool/exiftool_files/perl532.dll", "Libs/ExifTool/exiftool_files/exiftool.pl", "Libs/XMPToolkit/hc-xmp.dll",
                    "Libs/RootFiles/Addons/WDX/HyperTag/hc_tag_core.dll", "Libs/libheif/libheif.dll", "Libs/Chromaprint/chromaprint.dll", "Libs/ImageUpscale/waifu2x-cunet-x2.onnx", "Libs/ImageUpscale/lama-manga-graph.onnx", "hc-indexd.exe", "Libs/RootFiles/hc-indexd.exe", "Addons/WCX/IsoImage/hc_isoimage_wcx.wcx64", "HyperCompare.exe", "HyperCompareCli.exe", "opengl32sw.dll", "Qt6Core.dll", "vcruntime140_1.dll", "d3dcompiler_47.dll", "Libs/platforms/qwindows.dll", "product-inventory.json"}) { CheckProductRelative(Text); ++Passed; }
            for (const auto Text : {"avfilter-12.dll", "Qt6Core.exe", "opengl32sw.dll.bak", "Libs", "Qt6/Core.dll", "libs/platforms/qwindows.dll"}) Reject([&] { CheckProductRelative(Text); });
            for (const auto Text : {"HyperCompareOther.exe", "Addons/WCX/User/custom.dll"}) {
                try { CheckProductRelative(Text); throw std::logic_error("unowned-path-accepted"); }
                catch (const std::runtime_error& Error) {
                    if (std::string(Error.what()) != "update-unowned-path: " + std::string(Text)) throw;
                    ++Passed;
                }
            }
            if (ParseVersion("2026.10.18.1") != std::array<unsigned, 4>{2026, 10, 18, 1}) throw std::runtime_error("valid-version"); ++Passed;
            for (const auto Text : {"2026.10.18", "2026.10.18.1a", "2026.10.18.65536", "2026.10.18.1.2"}) Reject([&] { ParseVersion(Text); });
            {
                // hc-indexd.exe 교체 경로: 보호 설치는 승격, 위험 동의한 쓰기 가능 설치는 일반 권한 128 정지 후 교체.
                using Kind = IndexServiceKind; using Step = IndexServiceStep;
                const struct { Kind kind_; bool running_, elevated_; Step step_; } Plans[]{
                    {Kind::None, false, false, Step::Replace}, {Kind::None, true, false, Step::Replace}, {Kind::None, true, true, Step::Replace},
                    {Kind::Protected, false, false, Step::Elevate}, {Kind::Protected, true, false, Step::Elevate},
                    {Kind::Protected, false, true, Step::Replace}, {Kind::Protected, true, true, Step::Replace},
                    {Kind::AcceptedWritable, true, false, Step::StopService}, {Kind::AcceptedWritable, true, true, Step::StopService},
                    {Kind::AcceptedWritable, false, false, Step::Replace}, {Kind::AcceptedWritable, false, true, Step::Replace}};
                for (const auto& Plan : Plans) {
                    if (PlanIndexServiceUpdate(Plan.kind_, Plan.running_, Plan.elevated_) != Plan.step_) throw std::runtime_error("index-service-plan");
                    ++Passed;
                }
                // 정지 뒤 이미지 처리: 이 사용자 인스턴스만 파이프로 닫고, 쓰기 가능 설치에서 다른 계정만 남으면 옆으로 옮긴다.
                using Image = IndexImageStep;
                const struct { Kind kind_; bool stopped_, own_, any_; Image step_; } Images[]{
                    {Kind::None, false, false, false, Image::Place}, {Kind::None, false, true, true, Image::CloseUserInstance},
                    {Kind::None, false, false, true, Image::CloseUserInstance},
                    {Kind::Protected, true, false, true, Image::Place}, {Kind::Protected, true, true, true, Image::Place},
                    {Kind::Protected, false, false, true, Image::CloseUserInstance}, {Kind::Protected, false, false, false, Image::Place},
                    {Kind::AcceptedWritable, true, false, false, Image::Place}, {Kind::AcceptedWritable, true, false, true, Image::PlaceAside},
                    {Kind::AcceptedWritable, true, true, true, Image::CloseUserInstance}};
                for (const auto& Plan : Images) {
                    if (PlanIndexImage(Plan.kind_, Plan.stopped_, Plan.own_, Plan.any_) != Plan.step_) throw std::runtime_error("index-image-plan");
                    ++Passed;
                }
                // SCM 명령은 언제나 '\\'로 등록되고, 업데이트 컨트롤러는 설치 경로를 '/'로 들고 있다. 표기(구분자·대소문자·
                // 끝 구분자)만 다른 경로는 같은 설치다. 이것이 어긋나면 128 정지 없이 update-index-service-changed가 된다.
                const std::wstring_view Registered = L"\"C:\\Program Files\\HC Test\\hc-indexd.exe\" service";
                for (const auto Root : {L"C:\\Program Files\\HC Test", L"C:/Program Files/HC Test", L"c:/PROGRAM FILES/hc test/", L"C:/Program Files\\HC Test\\"}) {
                    if (!MatchesServiceCommand(Path(Root), Registered)) throw std::runtime_error("index-service-command: " + Utf8(Root));
                    ++Passed;
                }
                for (const auto Command : {L"\"C:\\Program Files\\HC Test2\\hc-indexd.exe\" service", L"\"C:\\Program Files\\HC Test\\hc-indexd.exe\" user",
                         L"C:\\Program Files\\HC Test\\hc-indexd.exe service", L"\"C:\\Program Files\\HC Test\\hc-indexd.exe\" service "}) {
                    if (MatchesServiceCommand(Path(L"C:/Program Files/HC Test"), Command)) throw std::runtime_error("index-service-command-accepted: " + Utf8(Command));
                    ++Passed;
                }
                if (!MatchesServiceCommand(Path(L"D:/"), L"\"D:\\hc-indexd.exe\" service")) throw std::runtime_error("index-service-command-drive-root");
                ++Passed;
            }
            std::cout << "Contract: " << Passed << " passed, 0 failed\n";
        } else if (Args.size() == 4 && Args[1] == "verify") VerifyTree(Native(Args[3]), Release(Args[2]), false);
        else if (Args.size() == 6 && Args[1] == "stage") StageArchive(Args[3], Args[4], Args[5], Release(Args[2]));
        else if (Args.size() == 6 && Args[1] == "apply") ApplyTransaction(Native(Args[2]), Native(Args[3]), Args[4].toUInt(), Args[5].toULongLong());
        else if (Args.size() == 3 && Args[1] == "recover") RecoverTransaction(Native(Args[2]));
        else if (Args.size() == 3 && Args[1] == "ack") AcknowledgeTransaction(Native(Args[2]));
        else if (Args.size() == 3 && Args[1] == "gate") { if (!StartupAllowed(Native(Args[2]))) throw std::runtime_error("startup-blocked"); }
        else if ((Args.size() == 3 || Args.size() == 4) && Args[1] == "promote") {
            const auto Result = PromoteRootFiles(Native(Args[2]));
            std::cout << "Promotion: " << PromotionStatusName(Result.status_) << ", " << Result.promoted_.size() << " copied" << (Result.error_.empty() ? "" : ": " + Result.error_) << '\n';
            if (PromotionStatusName(Result.status_) != (Args.size() == 4 ? Args[3].toStdString() : std::string("done"))) throw std::runtime_error("promotion-status");
        }
        else if (Args.size() == 3 && Args[1] == "retire") {
            const auto Result = RetireCarriers(Native(Args[2]));
            std::cout << "Retire: " << (Result.retired_ ? "retired" : "kept") << ", " << Result.removed_.size() << " removed" << (Result.error_.empty() ? "" : ": " + Result.error_) << '\n';
            if (!Result.retired_) throw std::runtime_error("retire-kept");
        }
        else if (Args.size() == 4 && Args[1] == "index-service-writable") {
            // 위험 동의로 등록한 쓰기 가능 설치: 일반 권한 프로세스가 128로 멈추고 직접 교체한 뒤 다시 시작한다.
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Image = Root / L"hc-indexd.exe", Candidate = Native(Args[3]);
            if (InstalledIndexService(Root) != IndexServiceKind::AcceptedWritable) throw std::runtime_error("writable-kind");
            if (PlanIndexServiceUpdate(IndexServiceKind::AcceptedWritable, !IndexServiceStopped(Root), false) != IndexServiceStep::StopService)
                throw std::runtime_error("writable-plan");
            const auto Expected = HashFile(Candidate);
            if (HashFile(Image) == Expected) throw std::runtime_error("replacement-fixture");
            bool Aside = false;
            const auto Result = UpdateStoppedIndexService(Root, [&] {
                // The service's own process tree is gone. Another account's user-mode indexer may still map the image.
                const auto Step = PlanIndexImage(IndexServiceKind::AcceptedWritable, IndexServiceStopped(Root), ImageRunning(Image, false), ImageRunning(Image));
                if (Step == IndexImageStep::CloseUserInstance) throw std::runtime_error("service-image-still-running");
                // PromoteRootFiles places a verified copy and renames it over the old file; the new file belongs
                // to this user, which the recorded acceptance covers (signed carriers are not available here).
                const auto Temp = Path(Image.wstring() + L".hc-promote");
                if (!CopyFileW(Candidate.c_str(), Temp.c_str(), FALSE)) throw std::runtime_error("writable-copy");
                if (!MoveFileExW(Temp.c_str(), Image.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    if (Step != IndexImageStep::PlaceAside || GetLastError() != ERROR_ACCESS_DENIED)
                        throw std::runtime_error("writable-replace: win32=" + std::to_string(GetLastError()));
                    MoveOverRunningImage(Temp, Image);
                    Aside = true;
                }
                return PromotionResult{};
            });
            if (Result.status_ != PromotionStatus::Done) throw std::runtime_error(Result.error_);
            if (HashFile(Image) != Expected) throw std::runtime_error("writable-hash");
            std::cout << "Writable service update: stopped with 128, replaced with a user-owned file" << (Aside ? " (old image moved aside)" : "")
                << ", restarted\n";
        }
        else if (Args.size() == 3 && Args[1] == "index-service-writable-recovery") {
            // 128을 보낸 뒤의 실패: 교체가 실패하면 서비스를 바로 다시 시작하고, 재시작도 실패하면 HKCU 표식을 남긴다.
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Config = Root / L"HyperIndexer.json";
            const auto Original = std::filesystem::exists(Config) ? ReadBounded(Config, 1048576) : std::string{};
            const auto Write = [&](const std::string& Bytes) { std::ofstream(Config, std::ios::binary | std::ios::trunc) << Bytes; };
            auto Result = UpdateStoppedIndexService(Root, [] () -> PromotionResult { throw std::runtime_error("fixture-placement-failed"); });
            if (Result.status_ != PromotionStatus::Failed || Result.error_ != "fixture-placement-failed" || IndexServiceStopped(Root) || IndexRestartMarked())
                throw std::runtime_error("recovery-restart: " + Result.error_);
            std::cout << "Failed placement after 128: service running again, no marker\n";
            Result = UpdateStoppedIndexService(Root, [&] { Write("{"); return PromotionResult{}; });
            if (Result.status_ != PromotionStatus::Failed || !IndexServiceStopped(Root) || !IndexRestartMarked())
                throw std::runtime_error("recovery-marker: " + Result.error_);
            std::cout << "Failed restart: " << Result.error_ << ", marker kept\n";
            Write(Original);
            if (!RestartIndexServiceAfterUpdate(Root) || IndexServiceStopped(Root) || IndexRestartMarked()) throw std::runtime_error("recovery-consume");
            std::cout << "Next start: service running, marker consumed\n";
        }
        else if (Args.size() == 3 && Args[1] == "index-retired") {
            std::cout << "Retired images removed: " << RemoveRetiredImages(InstallRoot(Native(Args[2])) / L"hc-indexd.exe") << '\n';
        }
        else if (Args.size() == 3 && Args[1] == "index-service-marker") {
            // 전체 업데이트 표식: 재시작이 실패하면 남고, RUNNING을 확인한 뒤에만 지운다.
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Config = Root / L"HyperIndexer.json";
            const auto Original = std::filesystem::exists(Config) ? ReadBounded(Config, 1048576) : std::string{};
            if (!StopWritableIndexServiceForUpdate(Root) || !IndexServiceStopped(Root) || !IndexRestartMarked()) throw std::runtime_error("marker-stop");
            std::ofstream(Config, std::ios::binary | std::ios::trunc) << "{";
            const bool Started = RestartIndexServiceAfterUpdate(Root);
            std::ofstream(Config, std::ios::binary | std::ios::trunc) << Original;
            if (Started || !IndexRestartMarked()) throw std::runtime_error("marker-consumed-on-failure");
            std::cout << "Failed restart after the full update: marker kept\n";
            if (!RestartIndexServiceAfterUpdate(Root) || IndexServiceStopped(Root) || IndexRestartMarked()) throw std::runtime_error("marker-consume");
            std::cout << "Restart after the full update: service running, marker consumed\n";
        }
        else if (Args.size() == 4 && Args[1] == "index-service-full-update") {
            // 전체 업데이트(서명 트랜잭션)에 가장 가까운 재현: 적용 전 128 정지와 HKCU 표식, 일반 권한으로 제품 파일을
            // 새 파일로 바꿈(이 사용자 소유, 서비스가 적재하던 DLL 포함), 다시 시작한 HC가 하는 서비스 재시작.
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Image = Root / L"hc-indexd.exe", Candidate = Native(Args[3]);
            const auto Library = Root / L"Libs" / L"sqldrivers" / L"sqlite3.dll";
            if (InstalledIndexService(Root) != IndexServiceKind::AcceptedWritable) throw std::runtime_error("full-kind");
            const auto Expected = HashFile(Candidate);
            if (HashFile(Image) == Expected) throw std::runtime_error("full-fixture");
            const auto Replace = [](const Path& Source, const Path& Target) {
                const auto Temp = Path(Target.wstring() + L".hc-full");
                const bool Done = CopyFileW(Source.c_str(), Temp.c_str(), FALSE)
                    && MoveFileExW(Temp.c_str(), Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                const auto Error = GetLastError();
                DeleteFileW(Temp.c_str());
                return Done ? DWORD(ERROR_SUCCESS) : Error;
            };
            // The running service holds the library: this is why the full update stops it first.
            std::cout << "Loaded library replace while running: win32=" << Replace(Library, Library) << '\n';
            const auto Marked = [] { return IndexRestartMarked(); };
            // The evbridge the service launched in this session runs from this installation: before the stop the
            // product process check refuses the update, after it nothing of this installation runs.
            const bool BridgeBefore = OtherProductProcesses(Root, 0, ProductProcessCheck::BeforeRestart);
            if (!StopWritableIndexServiceForUpdate(Root)) throw std::runtime_error("full-not-stopped");
            if (!Marked()) throw std::runtime_error("full-marker-missing");
            if (OtherProductProcesses(Root, 0, ProductProcessCheck::BeforeRestart)) throw std::runtime_error("full-product-processes-after-stop");
            std::cout << "Product processes before the stop: " << (BridgeBefore ? "evbridge" : "none") << ", after: none\n";
            if (ImageRunning(Image, false)) throw std::runtime_error("full-image-running");
            if (const auto Error = Replace(Candidate, Image)) throw std::runtime_error("full-replace-image: win32=" + std::to_string(Error));
            if (const auto Error = Replace(Library, Library)) throw std::runtime_error("full-replace-library: win32=" + std::to_string(Error));
            if (!RestartIndexServiceAfterUpdate(Root)) throw std::runtime_error("full-restart");
            if (Marked()) throw std::runtime_error("full-marker-left");
            if (HashFile(Image) != Expected) throw std::runtime_error("full-hash");
            std::cout << "Full update on a writable service: stopped with 128, user-owned files written, restarted from the marker\n";
        }
        else if (Args.size() == 4 && Args[1] == "index-service-replace") {
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Image = Root / L"hc-indexd.exe";
            const auto Expected = Args[3].toLower().toStdString();
            if (Expected.size() != 64 || HashFile(Image) == Expected) throw std::runtime_error("replacement-fixture");
            const auto Result = UpdateStoppedIndexService(Root, [&] {
                // The VM controller replaces its two protected fixture builds while the service is stopped.
                const auto Deadline = GetTickCount64() + 30000;
                while (HashFile(Image) != Expected) {
                    if (GetTickCount64() >= Deadline) throw std::runtime_error("fixture-replacement-timeout");
                    Sleep(100);
                }
                return PromotionResult{};
            });
            if (Result.status_ != PromotionStatus::Done) throw std::runtime_error(Result.error_);
        }
        else if (Args.size() == 3 && Args[1] == "index-service-cancel") {
            const auto Root = InstallRoot(Native(Args[2]));
            const auto Result = UpdateStoppedIndexService(Root, [&] {
                if (ImageRunning(Root / L"hc-indexd.exe")) throw std::runtime_error("service-image-still-running");
                return PromotionResult{PromotionStatus::Failed, {}, "fixture-cancelled", ERROR_CANCELLED};
            });
            if (Result.error_ != "fixture-cancelled") throw std::runtime_error(Result.error_);
        }
        else if (Args.size() == 4 && Args[1] == "promotion") Promotion(Args[2], Args[3]);
        else throw std::runtime_error("test-arguments");
        std::cout << "PASS\n"; return 0;
    } catch (const std::exception& Error) { std::cerr << Error.what() << '\n'; return 1; }
}
