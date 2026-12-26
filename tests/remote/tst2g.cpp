#include "stdafx.h"
#include "test.hpp"
#include "harness.hpp"
#include "loopback.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/remote/ui/connections.hpp"
#include "UniqueLibs/remote/ui/import.hpp"
#include <QtTest>
#include <QtWidgets>
#include <fmstyle/ThemeManager.h>

using namespace hc::remote;
using namespace hc::remote::test;
namespace
{
    int unit()
    {
        QTemporaryDir D;
        ui::Connections Page(D.path(), nullptr);
        auto Section = profiles::Defaults();
        auto I = profiles::NewItem("test", "example.invalid", "user");
        Section["items"] = QJsonArray{I};
        Page.Load(Section);
        Page.show();
        CHECK(QDir(D.path()).isEmpty() && !Page.HasClient());
        auto *Methods = Page.findChild<QListWidget *>("remote.auth");
        CHECK(Methods && Methods->count() == 2);
        Methods->setCurrentRow(1);
        QTest::keyClick(Page.findChild<QPushButton *>("remote.up"), Qt::Key_Space);
        auto Order = Page.Draft()["items"].toArray().first().toObject()["auth"].toArray();
        CHECK(Order.size() == 3 && Order.first().toObject()["kind"] == "password" &&
              Order.at(1).toObject()["kind"] == "keyboardInteractive" && Order.last().toObject()["kind"] == "agent");
        QTest::keyClick(Page.findChild<QPushButton *>("remote.down"), Qt::Key_Space);
        CHECK(Page.Draft() == Section);
        QTest::keyClick(Page.findChild<QPushButton *>("remote.clone"), Qt::Key_Space);
        auto A = Page.Draft()["items"].toArray();
        CHECK(A.size() == 2 && A[0].toObject()["id"] != A[1].toObject()["id"]);
        QTest::keyClick(Page.findChild<QPushButton *>("remote.remove"), Qt::Key_Space);
        CHECK(Page.Draft() == Section);
        Page.Add();
        CHECK(!profiles::Valid(Page.Draft()));
        Page.Load(Section);
        CHECK(Page.Draft() == Section);
        auto Rows = ui::Candidates("Host test\n  HostName imported.invalid\n  User new\n  IdentityFile ~/.ssh/key\n",
                                   "C:/sample", "user");
        CHECK(Rows.size() == 1);
        auto Copy = Section;
        CHECK(ui::Merge(Copy, Rows, ui::Conflict::Skip) && Copy == Section);
        CHECK(ui::Merge(Copy, Rows, ui::Conflict::Replace));
        CHECK(Copy["items"].toArray().first().toObject()["id"] == I["id"]);
        CHECK(ui::Merge(Copy, Rows, ui::Conflict::Rename) && Copy["items"].toArray().size() == 2);
        auto Bad = I;
        Bad["password"] = "forbidden";
        Bad["terminal"] = QJsonObject{{"startCommand", "forbidden"}};
        Bad["auth"] = QJsonArray{QJsonObject{{"kind", "key"}, {"path", "C:/forbidden"}}};
        Copy["items"] = QJsonArray{Bad};
        auto Clean = ui::Candidates(QJsonDocument(QJsonObject{{"connections", Copy}}).toJson(), {}, {});
        CHECK(Clean.size() == 1 && !QJsonDocument(Clean).toJson().contains("forbidden"));

        CHECK(ui::KeyType("ssh-ed25519") == "ED25519" && ui::KeyType("ecdsa-sha2-nistp256") == "ECDSA P-256");
        CHECK(ui::KeyType("ssh-rsa") == "RSA" && ui::KeyType("rsa-sha2-512") == "RSA");
        auto Existing = I;
        Existing["auth"] = QJsonArray{QJsonObject{{"kind", "key"}, {"path", "C:/existing"}}};
        Existing["port"] = 2022;
        Existing["agentForward"] = true;
        Existing["remember"] = QJsonObject{{"password", "windows"}, {"passphrase", "windows"}};
        auto Terminal = Existing["terminal"].toObject();
        Terminal["startCommand"] = "pwd";
        Terminal["clipboardWrite"] = "deny";
        Existing["terminal"] = Terminal;
        Copy = Section;
        Copy["items"] = QJsonArray{Existing};
        CHECK(ui::Merge(Copy, Clean, ui::Conflict::Replace));
        const auto Kept = Copy["items"].toArray().first().toObject();
        for (auto K : {"auth", "remember", "agentForward", "advanced", "terminal"})
            CHECK(Kept[K] == Existing[K]);
        auto WithoutKey = ui::Candidates("Host test\n HostName new.invalid\n", {}, "test");
        Copy["items"] = QJsonArray{Existing};
        CHECK(ui::Merge(Copy, WithoutKey, ui::Conflict::Replace));
        CHECK(Copy["items"].toArray().first().toObject()["port"] == 2022);
        CHECK(Copy["items"].toArray().first().toObject()["auth"] == Existing["auth"]);
        CHECK(ui::Merge(Copy, Rows, ui::Conflict::Replace));
        CHECK(Copy["items"].toArray().first().toObject()["auth"] != Existing["auth"]);
        auto Mixed = ui::Candidates(
            "Host bad\n IdentityFile C:/bad.PPK\nHost missing\n ProxyJump absent\nHost good\n User user\n", {}, "test");
        QStringList Issues;
        CHECK(ui::Merge(Copy, Mixed, ui::Conflict::Rename, &Issues));
        CHECK(Issues.size() == 2 && Issues[0].contains("bad") && Issues[1].contains("missing"));
        CHECK(Copy["items"].toArray().size() == 2);

        QList<Request> Calls;
        Page.SetBroker([&](const Request &R, ui::ResultHandler Done) {
            Calls << R;
            QCborMap Fields;
            if (R.op_ == "test")
                Fields = {{1, "pin"}, {2, "127.0.0.1"}, {3, 140},       {4, "SSH-2.0-test"},
                          {5, 3},     {6, 1},           {7, "example"}, {8, 18}};
            if (R.op_ == "agent.list")
                Fields = {{1, 1}, {2, 2}};
            Done({Kind::Response, 1, 0, 0, Encode(Fields)});
        });
        auto *Tabs = Page.findChild<QTabWidget *>();
        auto *List = Page.findChild<QTreeWidget *>("remote.list");
        auto Other = profiles::NewItem("other", "other.invalid", "test");
        Other["order"] = 1;
        Copy["items"] = QJsonArray{Existing, Other};
        Page.Load(Copy);
        CHECK(Calls.isEmpty());
        CHECK(!Page.findChild<QComboBox *>("remote.folder")->isEditable());
        Page.SessionUpdate(Existing["id"].toString(), {Kind::Response, 42, 0, 0, Encode({{1, "pin"}, {2, 1}})});
        QTest::keyClick(Page.findChild<QPushButton *>("remote.test"), Qt::Key_Space);
        CHECK(List->currentItem()->text(2) == "연결됨");
        for (auto Key : {"remote.port", "remote.terminal.scrollback"})
            CHECK(Page.findChild<QSpinBox *>(Key)->maximumHeight() == 32);
        CHECK(Page.findChild<QLabel *>("remote.result")->text().contains("18 ms"));
        CHECK(Page.findChild<QLabel *>("remote.resultDetails")->text() == "SFTP 버전 3 · 명령 실행 가능 · 키 교환 example");
        Tabs->setCurrentIndex(1);
        CHECK(Calls.last().op_ == "agent.list");
        Methods->setCurrentRow(0);
        QTest::keyClick(Methods, Qt::Key_Space);
        CHECK(Page.FocusInvalid().contains("인증 방법"));
        List->setCurrentItem(List->topLevelItem(1));
        List->setCurrentItem(List->topLevelItem(0));
        CHECK(Methods->item(0)->checkState() == Qt::Unchecked &&
              Methods->item(0)->data(Qt::UserRole).toJsonObject()["path"] == "C:/existing");
        Methods->item(0)->setCheckState(Qt::Checked);
        auto *Memory = Page.findChild<QComboBox *>("remote.remember.password");
        Memory->setCurrentIndex(0);
        emit Memory->activated(0);
        Calls.clear();
        Tabs->setCurrentIndex(0);
        Page.Committed();
        CHECK(Calls.size() == 1 && Calls.first().op_ == "secret.forget" &&
              Calls.first().args_.value(1).toString() == "password");
        Page.findChild<QPushButton *>("remote.remove")->click();
        CHECK(Calls.size() == 1);
        Page.Committed();
        CHECK(Calls.size() == 2 && Calls.last().id_ == Existing["id"].toString() &&
              Calls.last().args_.value(1).toString().isEmpty());
        // A jump host can receive a real session event while the test is running.
        auto Jump = Existing;
        Jump["jumpId"] = Other["id"];
        Copy["items"] = QJsonArray{Jump, Other};
        Page.Load(Copy);
        List->setCurrentItem(List->topLevelItem(0));
        ui::ResultHandler CompleteProbe;
        Page.SetBroker([&](const Request &, ui::ResultHandler Done) { CompleteProbe = std::move(Done); });
        Page.findChild<QPushButton *>("remote.test")->click();
        CHECK(CompleteProbe);
        Page.SessionUpdate(Other["id"].toString(), {Kind::Response, 51, 0, 0, Encode({{1, "pin"}, {2, 1}})});
        CompleteProbe({Kind::Error, 52, 0, 0, Encode({{1, 1}, {2, "cancel"}})});
        CHECK(List->topLevelItem(1)->text(2) == "연결됨");
        Existing["jumpId"] = Other["id"];
        Other["jumpId"] = Existing["id"];
        Copy["items"] = QJsonArray{Existing, Other};
        Page.Load(Copy);
        CHECK(Page.FocusInvalid().contains("순환") && Tabs->currentIndex() == 0);
        Page.Load(Section);
        Page.Add();
        CHECK(Page.FocusInvalid().contains("이름"));
        Page.Load(Section);
        for (QString Type : {"host.unknown", "host.changed", "auth.rejected", "auth.otp", "auth.passphrase"})
        {
            bool Changed = Type == "host.changed";
            QCborMap Map{{1, 1}, {2, Type}, {4, "example.invalid"}, {6, "Verification code"}, {9, 22}, {10, 1}, {14, 2}};
            if (Changed)
                Map = {{1, Type}, {2, "stored"}, {3, "received"}, {4, I["id"].toString()}, {7, 2}};
            int Replies = 0;
            QScopedPointer<QDialog> Ask(
                ui::Question(&Page, {Changed ? Kind::Event : Kind::Prompt, 1, 0, 0, Encode(Map)}, I, [&](const Frame &F) {
                    auto A = ReadAnswer(F.body_);
                    if (A && A->choice_ == Choice::Reject && A->secret_.isEmpty())
                        ++Replies;
                }));
            CHECK(Ask && Ask->parentWidget() == &Page);
            Ask->show();
            Ask->activateWindow();
            QTest::qWait(30);
            CHECK(Ask->width() == 640);
            CHECK(Ask->contentsMargins() == QMargins(1, 1, 1, 1));
            auto *Footer = Ask->findChild<QWidget *>("hc.dialog.footer");
            CHECK(Footer && Footer->height() == 64);
            for (auto *B : Footer->findChildren<QPushButton *>())
                CHECK(B->width() == B->fontMetrics().size(Qt::TextShowMnemonic, B->text()).width() + 34);
            for (auto *Label : Ask->findChildren<QLabel *>())
                if (Label->text() == "stored" || Label->text() == "received" || Label->text() == "Verification code")
                    if (Changed || Type == "host.unknown")
                        CHECK(QFontInfo(Label->font()).pixelSize() == 14);
            auto *Edit = Ask->findChild<QLineEdit *>("remote.input");
            if (Edit)
            {
                CHECK(Ask->focusWidget() == Edit);
                CHECK(Type != "auth.otp" || Edit->width() == 200);
                QApplication::clipboard()->setText("fixture");
                QTest::keyClick(Edit, Qt::Key_V, Qt::ControlModifier);
                CHECK(Edit->text() == "fixture");
                if (Type != "auth.otp")
                {
                    QTest::keyClick(Edit->findChild<QToolButton *>(), Qt::Key_Space);
                    CHECK(Edit->echoMode() == QLineEdit::Normal);
                }
            }
            if (Changed)
                for (auto *B : Ask->findChildren<QPushButton *>())
                    CHECK(!B->text().contains("연결"));
            if (Type == "host.unknown")
            {
                auto *Cancel = qobject_cast<QPushButton *>(Ask->focusWidget());
                CHECK(Cancel && Cancel->isDefault() && Cancel->text().contains("취소"));
                CHECK(!Ask->testAttribute(Qt::WA_KeyboardFocusChange));
                QTest::keyClick(Cancel, Qt::Key_Tab);
                CHECK(Ask->testAttribute(Qt::WA_KeyboardFocusChange));
                QTest::keyClick(Ask.data(), Qt::Key_Return);
                CHECK(Ask->result() == QDialog::Rejected && !Ask->isVisible());
            }
            else
                QTest::keyClick(Ask.data(), Qt::Key_Escape);
            CHECK((!Edit || Edit->text().isEmpty()) && Replies == int(!Changed));
        }
        return 0;
    }
    int loop()
    {
        Server S;
        QTemporaryDir D;
        CHECK(D.isValid() && S.Start());
        auto I = profiles::NewItem("loop", "127.0.0.1", "test");
        I["port"] = S.port_;
        I["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
        auto Id = I["id"].toString();
        CHECK(Write(D.path(), {I}));
        auto Section = profiles::Defaults();
        Section["items"] = QJsonArray{I};
        QWidget A, B;
        A.show();
        B.show();
        auto One = std::make_shared<Client>(D.path()), Two = std::make_shared<Client>(D.path());
        int Done = 0, Hosts = 0, Auth = 0, Success = 0;
        auto Start = [&](QWidget *W, std::shared_ptr<Client> C) {
            ui::Watch(W, C, C->Submit({"open", Id}), Section, [&](const Frame &F) {
                ++Done;
                if (F.kind_ == Kind::Response)
                    ++Success;
            });
        };
        Start(&A, One);
        // Each human answer can take longer than the transport inactivity budget.
        constexpr int ProbeTimeout = 1000;
        auto RespondToWindows = [&](bool Test) {
            for (auto *W : QApplication::topLevelWidgets())
            {
                auto *Ask = qobject_cast<QDialog *>(W);
                if (!Ask || !Ask->isVisible())
                    continue;
                CHECK(Ask->parentWidget() == &A);
                if (Ask->objectName() == "host.unknown")
                {
                    if (!Test)
                        Start(&B, Two);
                    ++Hosts;
                    QTest::qWait(Test ? ProbeTimeout + 200 : 100);
                    Ask->accept();
                }
                else
                {
                    CHECK(Ask->objectName() == "auth.required");
                    ++Auth;
                    if (Test)
                        QTest::qWait(ProbeTimeout + 200);
                    auto *Edit = Ask->findChild<QLineEdit *>("remote.input");
                    CHECK(Edit);
                    auto *RememberBox = Ask->findChild<QComboBox *>();
                    CHECK(RememberBox);
                    RememberBox->setCurrentIndex(int(Remember::Windows));
                    QTest::keyClicks(Edit, "fixture-password");
                    Ask->accept();
                }
            }
            return 0;
        };
        QElapsedTimer Time;
        Time.start();
        while (Done < 2 && Time.elapsed() < 12000)
        {
            QTest::qWait(10);
            CHECK(RespondToWindows(false) == 0);
        }
        CHECK(Success == 2 && Hosts == 1 && Auth == 1 && S.Count("authenticated") == 1);
        auto Request = [&](QString Op) {
            auto T = One->Submit({Op, Op == "agent.list" ? QString() : Id});
            return One->Wait(T);
        };
        CHECK(Request("trust.get").Fields().value(1).toArray().size() == 1);
        CHECK(Request("agent.list").kind_ == Kind::Response);
        // The first fixture is busy serving the pooled open connection.
        // Two independent tests must each drop their temporary session.
        Server Probe;
        CHECK(Probe.Start("twice"));
        auto Draft = I;
        Draft["port"] = Probe.port_;
        Draft["id"] = profiles::NewId();
        Id = Draft["id"].toString();
        Section["items"] = QJsonArray{Draft};
        CHECK(Write(D.path(), {Draft}));
        Draft["name"] = "unsaved";
        ui::Watch(
            &A, One,
            One->Submit({"test", Id, 0, ProbeTimeout, {{1, QJsonDocument(QJsonArray{Draft}).toJson(QJsonDocument::Compact)}}}),
            Section, [&](const Frame &F) {
                ++Done;
                if (F.kind_ == Kind::Response && F.Fields().value(1).toString().toUtf8() == Probe.pin_)
                    ++Success;
            });
        Time.restart();
        while (Done < 3 && Time.elapsed() < 12000)
        {
            QTest::qWait(10);
            CHECK(RespondToWindows(true) == 0);
        }
        CHECK(Success == 3 && Hosts == 2 && Auth == 2);

        // Exercise the same controls with a grouped, uncommitted draft. The
        // management request sends a chain, not a dangling folder reference.
        ui::Connections Page(D.path(), &A);
        const auto Group = profiles::NewId();
        Draft["folder"] = Group;
        Section["items"] = QJsonArray{Draft};
        Section["folders"] =
            QJsonArray{QJsonObject{{"id", Group}, {"name", "group"}, {"order", 0}, {"parent", QJsonValue::Null}}};
        Page.Load(Section);
        Page.show();
        auto *Result = Page.findChild<QLabel *>("remote.result");
        auto *Tabs = Page.findChild<QTabWidget *>();
        CHECK(Result && Tabs);
        Page.findChild<QPushButton *>("remote.test")->click();
        Time.restart();
        while (Result->text().isEmpty() && Time.elapsed() < 12000)
        {
            QTest::qWait(10);
            CHECK(RespondToWindows(true) == 0);
        }
        CHECK((Result->text().contains("연결에") || Result->text().contains("응답 시간")) &&
              Result->toolTip().toUtf8() == Probe.pin_);
        CHECK(Probe.Count("authenticated") == 2);
        Tabs->setCurrentIndex(3);
        auto *Forget = Page.findChild<QPushButton *>("remote.forget");
        Time.restart();
        while (!Forget->isEnabled() && Time.elapsed() < 6000)
            QTest::qWait(20);
        CHECK(Forget->isEnabled());
        CHECK(Page.findChild<QLabel *>("remote.trust")->toolTip().toUtf8() == Probe.pin_);
        CHECK(Request("secret.get").Fields().value(1).toArray() == QCborArray{"password"});
        Tabs->setCurrentIndex(0);
        int Forgotten = 0;
        Page.SetBroker([&](const hc::remote::Request &R, ui::ResultHandler Complete) {
            const auto Answer = One->Wait(One->Submit(R));
            if (R.op_ == "secret.forget")
                Forgotten += int(Answer.Fields().value(1).toInteger());
            Complete(Answer);
        });
        Page.findChild<QPushButton *>("remote.remove")->click();
        Page.Committed();
        CHECK(Forgotten >= 1 && Request("secret.get").Fields().value(1).toArray().isEmpty());
        CHECK(Request("trust.get").Fields().value(1).toArray().size() == 1);
        CHECK(Request("trust.forget").Fields().value(1).toInteger() == 1);
        CHECK(Request("trust.get").Fields().value(1).toArray().isEmpty());
        CHECK(Request("shutdown").kind_ == Kind::Response);
        return 0;
    }
} // namespace
int RemoteUiTests(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication App(argc, argv);
    auto &Theme = fm::style::ThemeManager::instance();
    Theme.install(App);
    Theme.setDesign(fm::style::Design::PaperFluent);
    Theme.setMonoFont(hc::defaults::MonoFontFamily, hc::defaults::MonoFontPx);
    return App.arguments().last() == "ui-unit" ? unit() : loop();
}
