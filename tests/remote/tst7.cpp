#include "stdafx.h"
#include "test.hpp"
#include "HyperCompare/runtime/compareStorage.hpp"
#include "compareCapture.hpp"

/// 모듈
#include "harness.hpp"
#include "loopback.hpp"
#include "HyperCompare/runtime/session.hpp"
#include "HyperCompare/runtime/directoryPlan.hpp"
#include "HyperCompare/runtime/directoryApply.hpp"
#include "HyperCompare/runtime/largeText.hpp"
#include "HyperCompare/runtime/binarySession.hpp"
#include "HyperCompare/runtime/inputEditing.hpp"
#include "HyperCompare/tests/zipFixture.hpp"

/// 공통 라이브러리
#include "commonLibs/document/documentSaveCoordinator.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QFileInfo>
#include <QTemporaryDir>
#include <QScopeGuard>

using namespace hc::remote;
using namespace hc::remote::test;
namespace compare = hc::compare;
namespace storage = hc::storage;

int main(int argc, char **argv)
{
    const bool Capture = argc > 1 && QByteArray(argv[1]).startsWith("capture");
    std::unique_ptr<QCoreApplication> App;
    if (Capture) App = std::make_unique<QApplication>(argc, argv);
    else App = std::make_unique<QCoreApplication>(argc, argv);
    const auto Mode = App->arguments().value(1);
    if (Mode == "capture-pc") {
        compare::InitializeCompareStorage(App->arguments().value(2));
        return CaptureCompare(App->arguments().value(3), App->arguments().value(4), "ComparePC");
    }
    if (Mode == "unit") {
        const auto Root = "sftp://" + profiles::NewId() + "/";
        const auto Name = compare::CompareChild(Root, "-한 글/Makefile");
        CHECK(compare::CompareParent(Name) == compare::CompareChild(Root, "-한 글"));
        CHECK(compare::CompareKey(Name) != compare::CompareKey(Name.toLower()));
        return 0;
    }
    const bool Dual = Mode == "dual";
    const bool Live = Mode == "live" || Dual, Hash = Mode == "hash";
    if (Live && !QFileInfo(qEnvironmentVariable("HC_SFTP_SERVER")).isFile()) return 77;
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    QFile Counts(Temp.filePath("counts"));
    if (Live) {
        CHECK(Counts.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        CHECK(Counts.write(QByteArray(1024, 0)) == 1024);
        Counts.close();
    }
    Server S;
    S.process_.setWorkingDirectory(Temp.path());
    CHECK(S.Start(Live ? "live" : Hash ? "compare" : "resume"));
    QByteArray Password = "fixture-password";
    if (Live) {
        CHECK(S.process_.canReadLine() || S.process_.waitForReadyRead(3000));
        Password = S.process_.readLine().trimmed();
    }
    auto Profile = profiles::NewItem("빌드 서버", "127.0.0.1", "test");
    Profile["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
    Profile["port"] = S.port_;
    auto Advanced = Profile["advanced"].toObject();
    Advanced["allowExec"] = Hash;
    if (Capture) Advanced["parallel"] = 1; // This fixture handles a single SFTP channel.
    if (Mode == "cp949") Advanced["charset"] = "CP949";
    Profile["advanced"] = Advanced;
    QTemporaryDir Other;
    Server Second;
    auto Partner = Profile;
    QByteArray OtherPassword;
    if (Dual) {
        CHECK(Other.isValid());
        QFile Log(Other.filePath("counts"));
        CHECK(Log.open(QIODevice::WriteOnly) && Log.write(QByteArray(1024, 0)) == 1024);
        Log.close();
        Second.process_.setWorkingDirectory(Other.path());
        CHECK(Second.Start("live"));
        CHECK(Second.process_.canReadLine() || Second.process_.waitForReadyRead(3000));
        OtherPassword = Second.process_.readLine().trimmed();
        Partner["id"] = profiles::NewId();
        Partner["name"] = "두 번째 서버";
        Partner["port"] = Second.port_;
    }
    CHECK(Write(Temp.path(), Dual ? QJsonArray{Profile, Partner} : QJsonArray{Profile}));
    auto Id = Profile["id"].toString();
    compare::InitializeCompareStorage(Temp.path());
    auto Connection = compare::CompareClient();
    auto Open = Connection->Submit({"open", Id});
    while (!Open.result_.isFinished()) {
        if (auto F = Open.Take(); F && F->kind_ == Kind::Prompt) {
            auto Prompt = F->Fields();
            auto Number = Prompt.value(1).toInteger();
            if (Prompt.value(2).toString() == "host.unknown") {
                CHECK(Prompt.value(6).toString().toLatin1() == S.pin_);
                Connection->Send(Respond(Open.id_, {Number, Choice::Once}));
            } else Connection->Send(Respond(Open.id_, {Number, Choice::Once, Remember::Session, Password}));
        } else QThread::msleep(2);
    }
    Frame::Wipe(Password);
    CHECK(Open.result_.result().kind_ == Kind::Response);
    auto Close = qScopeGuard([&] { Connection->Wait(Connection->Submit({"close", Id})); });
    auto Root = "sftp://" + Id + "/" + (Live ? Temp.path() : QString{});
    if (Live) {
        Root = compare::CompareChild(Root, "remote");
        auto At = compare::CompareLocation(Root);
        auto Created = compare::CompareWriter(At)->MakeDirectory(At, {});
        if (!Created.HasValue()) qWarning() << Created.Failure().code_;
        CHECK(Created.HasValue());
    }
    if (Dual) {
        const auto OtherId = Partner["id"].toString();
        auto Ticket = Connection->Submit({"open", OtherId});
        while (Ticket.WaitEvent()) if (auto F = Ticket.Take(); F && F->kind_ == Kind::Prompt) {
            const auto Prompt = F->Fields();
            const auto Number = Prompt.value(1).toInteger();
            if (Prompt.value(2).toString() == "host.unknown") {
                CHECK(Prompt.value(6).toString().toLatin1() == Second.pin_);
                Connection->Send(Respond(Ticket.id_, {Number, Choice::Once}));
            } else Connection->Send(Respond(Ticket.id_, {Number, Choice::Once, Remember::Session, OtherPassword}));
        }
        Frame::Wipe(OtherPassword);
        CHECK(Ticket.result_.result().kind_ == Kind::Response);
        auto End = qScopeGuard([&] { Connection->Wait(Connection->Submit({"close", OtherId})); });
        const auto Right = Other.filePath("mirror"), Left = Temp.filePath("remote");
        CHECK(QDir().mkpath(Right));
        QFile Local(Left + "/-한 글.txt"), Foreign(Right + "/-한 글.txt");
        CHECK(Local.open(QIODevice::WriteOnly) && Local.write("a\r\nb") == 4);
        CHECK(Foreign.open(QIODevice::WriteOnly) && Foreign.write("a\nb") == 3);
        Local.close();
        Foreign.close();
        compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.directory_.level_ = "text";
        Folders.file1_ = Left;
        Folders.file2_ = Right;
        auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto Expected = compare::Execute(Folders, Cancel, false);
        Folders.file1_ = Root;
        Folders.file2_ = "sftp://" + OtherId + "/" + Right;
        auto Comparison = compare::Execute(Folders, Cancel, false);
        if (Comparison.exitCode_) qWarning() << Comparison.error_;
        CHECK(!Comparison.exitCode_ && !Expected.exitCode_ && Comparison.entries_.size() == 1);
        CHECK(Comparison.entries_.first().Status() == "Equivalent" && Expected.entries_.first().Status() == "Equivalent");
        auto Plan = compare::MakeDirectoryTransferPlan(Folders, Comparison, 0, QString("-한 글.txt"), {});
        compare::Request Apply;
        Apply.mode_ = "apply";
        Apply.headless_ = true;
        Apply.applyPlan_ = Temp.filePath("dual.json");
        compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Comparison, {});
        const auto Result = compare::Execute(Apply, Cancel, true);
        if (Result.exitCode_) qWarning() << Result.error_;
        CHECK(!Result.exitCode_ && Foreign.open(QIODevice::ReadOnly) && Foreign.readAll() == "a\r\nb");
        Foreign.close();
        Folders.directory_.level_ = "bytes";
        CHECK(!compare::Execute(Folders, Cancel, false).exitCode_);
        CHECK(compare::ReadFileSnapshot(Left + "/-한 글.txt", 1024, {}).RawHash() ==
            compare::ReadFileSnapshot(Right + "/-한 글.txt", 1024, {}).RawHash());
        return 0;
    }
    if (Mode == "recheck") {
        compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.file1_ = Temp.filePath("local");
        Folders.file2_ = compare::CompareChild(Root, "recheck");
        CHECK(QDir().mkpath(Folders.file1_));
        for (const auto &Name : {"first", "second"}) {
            QFile File(Folders.file1_ + "/" + Name);
            CHECK(File.open(QIODevice::WriteOnly) && File.write(QByteArray(Name) == "first" ? "one" : "two") == 3);
        }
        auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto Value = compare::Execute(Folders, Cancel, false);
        qInfo() << Value.exitCode_ << Value.error_ << Value.receivedBytes_;
        CHECK(S.Count("sftp-drop") == 1);
        CHECK(!Value.exitCode_ && Value.entries_.size() == 2 && Value.receivedBytes_ == 6);
        CHECK(!compare::Execute(Folders, Cancel, false).exitCode_);
        return 0;
    }
    if (Mode == "cp949") {
        const auto Folder = compare::CompareChild(Root, "korean");
        const auto First = compare::CompareChild(Folder, "한글.txt");
        CHECK(First.endsWith("%C7%D1%B1%DB.txt", Qt::CaseInsensitive));
        CHECK(compare::CompareDisplay(First).endsWith("한글.txt"));
        compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.file1_ = Temp.filePath("local");
        Folders.file2_ = Folder;
        CHECK(QDir().mkpath(Folders.file1_));
        auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto Comparison = compare::Execute(Folders, Cancel, false);
        CHECK(Comparison.exitCode_ == 1 && Comparison.entries_.size() == 1 && Comparison.entries_.first().path_ == "한글.txt");
        CHECK(compare::ReadFileSnapshot(First, 1024, {}).raw_ == "ok");
        auto Plan = compare::MakeDirectoryTransferPlan(Folders, Comparison, 1, QString("한글.txt"), {});
        compare::Request Apply;
        Apply.mode_ = "apply";
        Apply.headless_ = true;
        Apply.applyPlan_ = Temp.filePath("copy.json");
        compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Comparison, {});
        CHECK(!compare::Execute(Apply, Cancel, true).exitCode_);
        CHECK(compare::ReadFileSnapshot(Folders.file1_ + "/한글.txt", 1024, {}).raw_ == "ok");
        CHECK(!compare::RenameDirectoryEntry(Folders, Comparison, 1, "한글.txt", "한 글.txt", {}).exitCode_);
        CHECK(compare::ReadFileSnapshot(compare::CompareChild(Folder, "한 글.txt"), 1024, {}).raw_ == "ok");
        return 0;
    }
    if (!Live && !Capture) {
        compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.file1_ = Temp.filePath("test");
        CHECK(QDir().mkpath(Folders.file1_));
        QFile Match(Folders.file1_ + "/Makefile");
        CHECK(Match.open(QIODevice::WriteOnly) && Match.write("old") == 3);
        Match.close();
        Folders.file2_ = compare::CompareChild(Root, "cmp");
        auto Cancel = std::make_shared<std::atomic_bool>(false);
        const auto Result = compare::Execute(Folders, Cancel, false);
        if (Result.exitCode_ != 1) qWarning() << Result.error_ << Result.warnings_;
        CHECK(Result.exitCode_ == 1 && Result.entries_.size() == 5);
        CHECK(Result.directories_->at(1).entries_.contains("Makefile") && Result.directories_->at(1).entries_.contains("makefile"));
        CHECK(Result.directories_->at(1).entries_["link"].link_);
        qInfo() << Result.serverHashes_ << Result.receivedBytes_;
        CHECK(Result.serverHashes_ == (Hash ? 1 : 0) && Result.receivedBytes_ == (Hash ? 0 : 3));
        try {
            compare::MakeDirectoryTransferPlan(Folders, Result, 1, QStringList{"Makefile", "makefile"}, {});
            CHECK(false);
        } catch (const compare::Failure &Error) { CHECK(Error.code_ == "CaseCollision"); }
        if (Hash) return 0;
        Folders.file2_ = compare::CompareChild(Root, "blocked");
        const auto Blocked = compare::Execute(Folders, Cancel, false);
        if (Blocked.warnings_.isEmpty()) qWarning() << Blocked.error_;
        CHECK(Blocked.exitCode_ == 2 && !Blocked.warnings_.isEmpty());
        Folders.file2_ = compare::CompareChild(Root, "many");
        const auto Many = compare::Execute(Folders, Cancel, false);
        CHECK(Many.exitCode_ == 1 && Many.entries_.size() == 10001 && !Many.receivedBytes_);
    }
    if (Capture) {
        const auto Left = Temp.filePath("app");
        CHECK(QDir().mkpath(Left + "/bin") && QDir().mkpath(Left + "/static"));
        for (auto [Name, Size] : QList<QPair<QString, int>>{{"compose.yml", 1939}, {"config.yml", 2520}, {"deploy.sh", 3020},
                 {"Makefile", 1200}, {"nginx.conf", 1150}, {"README.md", 4909}, {"setup.ps1", 2080}, {"static/a", 1}, {"static/b", 1},
                 {"static/c", 1}, {"static/d", 1}, {"static/e", 1}}) {
            QFile File(Left + "/" + Name);
            CHECK(File.open(QIODevice::WriteOnly));
            File.write(QByteArray(Size, Name.startsWith("static/") ? 'x' : 'a'));
            if (Name == "compose.yml" || Name == "README.md") File.write("\r\n");
        }
        return CaptureCompare(Left, compare::CompareChild(Root, "srv/www/app"), "Compare");
    }
    auto Put = [&](QString Name, QByteArray Data) {
        auto At = compare::CompareLocation(compare::CompareChild(Root, Name));
        auto Saved = compare::SaveCompareBytes(*compare::CompareWriter(At), At, {},
            {reinterpret_cast<const std::byte *>(Data.constData()), std::size_t(Data.size())}, {});
        if (!Saved.HasValue()) qWarning() << Saved.Failure().code_;
        return Saved.HasValue() && Saved.Value().destinationCommitted_;
    };
    const QByteArray Text = "one\r\ntwo";
    CHECK(Put("-한 글.txt", Text));
    auto Local = Temp.filePath("local.txt");
    QFile File(Local);
    CHECK(File.open(QIODevice::WriteOnly) && File.write(Text) == Text.size());
    File.close();
    compare::Request Input;
    Input.file1_ = Local;
    Input.file2_ = compare::CompareChild(Root, "-한 글.txt");
    auto Cancel = std::make_shared<std::atomic_bool>(false);
    const auto Pair = compare::Execute(Input, Cancel, false);
    if (Pair.exitCode_) qWarning() << Pair.error_;
    CHECK(Pair.exitCode_ == 0 && Pair.inputs_.size() == 2);
    Input.file3_ = Input.file2_;
    CHECK(compare::Execute(Input, Cancel, false).exitCode_ == 0);
    Input.file3_.clear();
    CHECK(Put("a.zip", compare::test::StoredZip({{"sub/item.txt", Text}})));
    auto Archive = Input;
    Archive.file2_ = compare::CompareChild(Root, "a.zip") + "!/sub/item.txt";
    auto Member = compare::Execute(Archive, Cancel, false);
    if (Member.exitCode_) qWarning() << Member.error_;
    CHECK(Member.exitCode_ == 0);
    auto Saved = compare::SaveInputBuffer(Pair.inputs_[1], "ONE\r\ntwo", {});
    if (!Saved.committed_) qWarning() << Saved.error_;
    CHECK(Saved.committed_ && Saved.snapshot_.raw_ == "ONE\r\ntwo");
    const auto Conflict = compare::SaveInputBuffer(Pair.inputs_[1], "two\r\none", {});
    CHECK(!Conflict.committed_);
    auto Copy = Pair.inputs_[1];
    Copy.path_ = compare::CompareChild(compare::CompareParent(Input.file2_), "새 이름.txt");
    Copy.exists_ = false;
    Copy.entry_ = {};
    const auto Created = compare::SaveInputBuffer(Copy, "two\r\none", {});
    CHECK(Created.committed_ && Created.snapshot_.raw_ == "two\r\none");
    CHECK(!compare::SaveInputBuffer(Copy, "existing", {}).committed_);
    CHECK(compare::ReadFileSnapshot(Copy.path_, 1024, {}).raw_ == "two\r\none");
    CHECK(compare::ReadFileSnapshot(Input.file2_, 1024, {}).raw_ == "ONE\r\ntwo");
    try {
        const auto Binary = compare::OpenBinary(Input.file2_, {});
        CHECK(compare::ReadBinary(Binary, 5, 3) == "two");
        auto Changed = compare::ReplaceBinary(Binary, 0, 3, Binary, 5, 8);
        auto Reopened = compare::SaveBinary(Input, Changed, Input.file2_, compare::InspectBinaryTarget(Input.file2_, {}), {});
        CHECK(compare::ReadBinary(Reopened, 0, 8) == "two\r\ntwo");
        auto Large = compare::ReadLargeText(Input.file2_, {}, {});
        auto Edited = compare::EditLargeText(Large, 5, 8, "ONE", {});
        compare::SaveLargeText(Input, Edited, {});
        CHECK(compare::ReadFileSnapshot(Input.file2_, 1024, {}).raw_ == "two\r\nONE");
        bool Refused = false;
        try { compare::SaveLargeText(Input, Large, {}); }
        catch (const std::exception &Failure) {
            qInfo() << "large stale save" << Failure.what();
            Refused = true;
        }
        CHECK(Refused);
        Refused = false;
        try { compare::SaveBinary(Input, Binary, Input.file2_, compare::InspectBinaryTarget(Input.file2_, {}), {}); }
        catch (const std::exception &Failure) {
            qInfo() << "binary stale save" << Failure.what();
            Refused = true;
        }
        CHECK(Refused && compare::ReadFileSnapshot(Input.file2_, 1024, {}).raw_ == "two\r\nONE");
    } catch (const std::exception &Error) { qWarning() << Error.what(); return 1; }
    if (Live) {
        const QString Left = Temp.filePath("left"), Right = Temp.filePath("remote/right");
        for (const auto &Folder : {Left, Right}) {
            for (int I = 0; I < 6; ++I) {
                const auto Sub = Folder + "/" + QString::number(I);
                CHECK(QDir().mkpath(Sub));
                QFile Part(Sub + "/-한 글");
                CHECK(Part.open(QIODevice::WriteOnly));
                if (I == 1) Part.write(Folder == Left ? "A\r\nB" : "A\nB");
                else if (I == 2) Part.write(Folder == Left ? "OLD" : "NEW");
                else if (I > 2) Part.write(Text);
            }
        }
        QFile Extra(Left + "/extra");
        CHECK(Extra.open(QIODevice::WriteOnly));
        Extra.close();
        for (const auto &Level : {"bytes", "text"}) {
            compare::Request Folders;
            Folders.mode_ = "directory";
            Folders.directory_.level_ = Level;
            Folders.file1_ = Left;
            Folders.file2_ = Right;
            auto Expected = compare::Execute(Folders, Cancel, false);
            CHECK(Expected.exitCode_ == 1 && Expected.entries_.size() == 13);
            Folders.file2_ = compare::CompareChild(Root, "right");
            auto Actual = compare::Execute(Folders, Cancel, false);
            if (Actual.exitCode_ != 1) qWarning() << Actual.error_;
            CHECK(Actual.exitCode_ == Expected.exitCode_ && Actual.entries_.size() == Expected.entries_.size());
            qInfo() << Level << Actual.serverHashes_ << Actual.receivedBytes_;
            CHECK(!Actual.serverHashes_ && Actual.receivedBytes_ == (Folders.directory_.level_ == "bytes" ? 27 : 30));
            for (int I = 0; I < Actual.entries_.size(); ++I) {
                const auto &Row = Actual.entries_[I];
                CHECK(Row.path_ == Expected.entries_[I].path_ && Row.Status() == Expected.entries_[I].Status());
                if (Row.path_ == "1/-한 글" && Folders.directory_.level_ == "text") CHECK(Row.Status() == "Equivalent");
            }
        }
    }
    if (Live) {
        compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.file1_ = Temp.filePath("left");
        Folders.file2_ = compare::CompareChild(Root, "right");
        auto Comparison = compare::Execute(Folders, Cancel, false);
        CHECK(Comparison.exitCode_ == 1);
        try {
            auto Plan = compare::MakeDirectoryTransferPlan(Folders, Comparison, 0, QStringList{"1", "2", "extra"}, {});
            compare::Request Apply;
            Apply.mode_ = "apply";
            Apply.headless_ = true;
            Apply.applyPlan_ = Temp.filePath("transfer.json");
            compare::Result Value;
            compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Value, {});
            QFile External(Temp.filePath("remote/right/2/-한 글"));
            CHECK(External.open(QIODevice::WriteOnly) && External.write("EXT") == 3);
            External.close();
            const auto Stale = compare::Execute(Apply, Cancel, true);
            CHECK(Stale.exitCode_ == 2 && !Stale.comparisons_.isEmpty());
            CHECK(External.open(QIODevice::ReadOnly) && External.readAll() == "EXT");
            External.close();
            Comparison = compare::Execute(Folders, Cancel, false);
            Plan = compare::MakeDirectoryTransferPlan(Folders, Comparison, 0, QStringList{"1", "2", "extra"}, {});
            Apply.applyPlan_ = Temp.filePath("again.json");
            compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Value, {});
            try {
                compare::ApplyDirectoryPlan(Apply, Value, {}, [](std::size_t Count) {
                    if (Count == 1) throw compare::Failure("FixtureStop");
                });
                CHECK(false);
            } catch (const compare::Failure &Error) { if (Error.code_ != "FixtureStop") qWarning() << Error.what(); CHECK(Error.code_ == "FixtureStop"); }
            Apply.resume_ = true;
            const auto Resumed = compare::Execute(Apply, Cancel, true);
            if (Resumed.exitCode_) qWarning() << Resumed.error_;
            CHECK(Resumed.exitCode_ == 0);
            CHECK(compare::Execute(Folders, Cancel, false).exitCode_ == 0);
            CHECK(External.open(QIODevice::WriteOnly) && External.write("NEW") == 3);
            External.close();
            Comparison = compare::Execute(Folders, Cancel, false);
            Plan = compare::MakeDirectoryTransferPlan(Folders, Comparison, 1, QString("2"), {});
            Apply.applyPlan_ = Temp.filePath("back.json");
            Apply.resume_ = false;
            compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Value, {});
            const auto Back = compare::Execute(Apply, Cancel, true);
            if (Back.exitCode_) qWarning() << Back.error_;
            CHECK(Back.exitCode_ == 0 && compare::Execute(Folders, Cancel, false).exitCode_ == 0);
        } catch (const compare::Failure &Error) { qWarning() << Error.what(); return 1; }
    }
    return 0;
}
