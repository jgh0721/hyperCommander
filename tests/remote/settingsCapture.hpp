#pragma once
#include "UniqueLibs/remote/ui/connections.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include <fmwidgets/Card.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include "captureBoard.hpp"

namespace hc::tests
{
    inline void CaptureConnections(QMainOpts &Dialog, hc::remote::ui::Connections *Page, QString Out)
    {
        using namespace hc::remote;
        if (Out.isEmpty())
            return;
        QDir().mkpath(Out);
        auto Data = profiles::Defaults();
        auto Work = profiles::NewId(), Personal = profiles::NewId();
        Data["folders"] =
            QJsonArray{QJsonObject{{"id", Work}, {"order", 0}, {"name", "업무"}, {"parent", QJsonValue::Null}},
                       QJsonObject{{"id", Personal}, {"order", 1}, {"name", "개인"}, {"parent", QJsonValue::Null}}};
        auto Build = profiles::NewItem("빌드 서버", "build-01.example.com", "dev");
        Build["start"] = "/srv/www/app";
        Build["folder"] = Work;
        auto Methods = Build["auth"].toArray();
        Methods.insert(1, QJsonObject{{"kind", "key"}, {"path", "C:/Users/공유/.ssh/id_ed25519"}});
        Build["auth"] = Methods;
        Build["remember"] = QJsonObject{{"password", "ask"}, {"passphrase", "windows"}};
        auto Web = profiles::NewItem("웹 운영", "web-01.example.com", "deploy");
        Web["folder"] = Work;
        Web["order"] = 1;
        auto Other = profiles::NewItem("웹 예비", "web-02.example.com", "deploy");
        Other["folder"] = Work;
        Other["jumpId"] = Build["id"];
        Other["order"] = 2;
        auto Nas = profiles::NewItem("NAS", "192.0.2.20", "admin");
        Nas["port"] = 2222;
        Nas["folder"] = Personal;
        Nas["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}, QJsonObject{{"kind", "keyboardInteractive"}}};
        auto Practice = profiles::NewItem("연습용 서버", "192.0.2.31", "user");
        Practice["order"] = 1;
        Practice["folder"] = Personal;
        Practice["auth"] = Nas["auth"];
        Practice["remember"] = QJsonObject{{"password", "ask"}, {"passphrase", "ask"}};
        Data["items"] = QJsonArray{Build, Web, Other, Nas, Practice};
        QVERIFY(profiles::Valid(Data));
        Dialog.resize(1315, 852);
        auto &Theme = fm::style::ThemeManager::instance();
        auto Old = Theme.scheme();
        auto Reset = qScopeGuard([&] { Theme.setScheme(Old); });
        for (bool Dark : {false, true})
        {
            Theme.setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
            auto *Tabs = Page->findChild<QTabWidget *>();
            Tabs->setCurrentIndex(0);
            Page->Load({});
            Page->SetBroker([](const Request &R, remote::ui::ResultHandler Done) {
                QCborMap M;
                if (R.op_ == "test")
                    M = {{1, "SHA256:q7Rk0mXv3tYpLw9sZb2NcEhUj5aGdFi8oKxTn4WyVe0"},
                         {2, "192.0.2.14"},
                         {3, 121},
                         {4, "SSH-2.0-OpenSSH"},
                         {5, 3},
                         {6, 1},
                         {7, "mlkem768x25519-sha256"},
                         {8, 18}};
                else if (R.op_ == "trust.get")
                    M = {{1, QCborArray{QCborMap{{1, "ssh-ed25519"},
                                                 {2, "SHA256:q7Rk0mXv3tYpLw9sZb2NcEhUj5aGdFi8oKxTn4WyVe0"},
                                                 {3, QDate(2026, 12, 2).startOfDay().toSecsSinceEpoch()},
                                                 {4, 1}}}}};
                else if (R.op_ == "agent.list")
                    M = {{1, 1}, {2, 2}};
                else
                    QFAIL("Unexpected management request");
                Done({Kind::Response, 1, 0, 0, Encode(M)});
            });
            Page->Load(Data);
            Page->SessionUpdate(
                Build["id"].toString(),
                {Kind::Response, 2, 0, 0, Encode({{1, "SHA256:q7Rk0mXv3tYpLw9sZb2NcEhUj5aGdFi8oKxTn4WyVe0"}, {2, 1}})});
            Page->SessionUpdate({}, {Kind::Event, 3, 0, 1, Encode({{1, "auth.waiting"}, {4, Nas["id"].toString()}})});
            QTest::keyClick(Page->findChild<QPushButton *>("remote.test"), Qt::Key_Space);
            QTest::qWait(100);
            auto *Tree = Page->findChild<QTreeWidget *>("remote.list");
            QVERIFY(Tree && Tree->currentItem());
            QCOMPARE(Tree->currentItem()->text(2), QString("연결됨"));
            auto *Waiting = Tree->topLevelItem(1)->child(0);
            const auto Dot = Waiting->icon(2).pixmap({16, 16}, Dialog.devicePixelRatioF()).toImage();
            QCOMPARE(Dot.pixelColor(Dot.width() / 2, Dot.height() / 2), Dark ? QColor("#F2BA52") : QColor("#E5A11A"));
            QCOMPARE(Page->findChild<QSpinBox *>("remote.port")->height(), 32);
            Dialog.activateWindow();
            QTRY_VERIFY(Dialog.isActiveWindow());
            QTest::mouseClick(Tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              Tree->visualItemRect(Tree->currentItem()).center());
            QTRY_VERIFY(Tree->hasFocus());
            QTest::qWait(40);
            auto Save = [&](QPixmap Shot, QString Name) {
                QVERIFY(Shot.save(QDir(Out).filePath(Name + (Dark ? "-dark-" : "-light-") +
                                                     QString::number(qRound(100 * Dialog.devicePixelRatioF())) + ".png")));
            };
            Save(Dialog.grab(), "Settings");
            auto Edit = Board(Dialog, "연결 편집 탭",
                              "‘일반’ 옆의 세 탭입니다. 처음 만들 때는 ‘일반’만 채워도 연결할 수 있습니다.", 744);
            auto *Card = Tabs->parentWidget();
            const auto Original = Card->size();
            Card->setFixedSize(416, 564);
            for (int N = 1; N <= 3; ++N)
            {
                Tabs->setCurrentIndex(N);
                QTest::qWait(100);
                if (N == 2)
                    QCOMPARE(Page->findChild<QSpinBox *>("remote.terminal.scrollback")->height(), 32);
                QPainter P(&Edit);
                P.drawPixmap(64 + 448 * (N - 1), 132, Card->grab());
            }
            Card->setMinimumSize(416, 0);
            Card->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            Card->resize(Original);
            Save(Edit, "SettingsTabs");
            auto Questions = Board(
                Dialog, "접속할 때 묻는 대화상자",
                "연결을 요청한 프로그램의 창 위에 표시합니다. HyperEditor에서 연 파일이면 HyperEditor에 나타납니다.", 856);
            for (int N = 0; N < 4; ++N)
            {
                auto Item = N == 1 ? Build : N == 2 ? Nas : Web;
                QCborMap M{{1, 1},
                           {2, N == 0   ? "host.unknown"
                               : N == 2 ? "auth.rejected"
                                        : "auth.otp"},
                           {3, Item["id"].toString()},
                           {4, Item["host"].toString()},
                           {6, N == 0 ? "SHA256:q7Rk0mXv3tYpLw9sZb2NcEhUj5aGdFi8oKxTn4WyVe0" : "Verification code"},
                           {7, "ssh-ed25519"},
                           {8, "192.0.2.14"},
                           {9, Item["port"].toInt()},
                           {10, 1},
                           {11, 1},
                           {14, 2}};
                if (N == 1)
                    M = {{1, "host.changed"},
                         {2, "SHA256:Jt5uHq1ZrB8dXcMw6yPkVn3LgSe7oAfTi0RbQx9KmEs"},
                         {3, "SHA256:Wd2nYv7KoGs4TjRfLb9xHcQe1UzPm6iXa3EtDk8NwSo"},
                         {4, Build["id"].toString()},
                         {5, "ssh-ed25519"},
                         {6, "192.0.2.14"},
                         {7, 1}};
                QScopedPointer<QDialog> Ask(remote::ui::Question(
                    Page, {N == 1 ? Kind::Event : Kind::Prompt, 1, 0, 0, Encode(M)}, Item, {}, [](QWidget *, QString) {}));
                Ask->show();
                Ask->activateWindow();
                if (auto *Input = Ask->findChild<QLineEdit *>("remote.input"))
                    QTest::keyClicks(Input, N == 2 ? "demonstrate" : "482 0");
                QTest::qWait(40);
                QCOMPARE(Ask->width(), 640);
                QCOMPARE(Ask->height(), N < 2 ? 334 : 320);
                QVERIFY(Ask->mask().isEmpty());
                if (QApplication::platformName() == "offscreen")
                    QCOMPARE(Ask->grab().toImage().pixelColor(0, 0), Theme.colors()[fm::style::Token::Line]);
                int Pins = 0;
                for (const auto *Label : Ask->findChildren<QLabel *>()) {
                    if (!Label->text().startsWith("SHA256:")) continue;
                    ++Pins;
                    QCOMPARE(Label->text().size(), 50);
                    QCOMPARE(QFontInfo(Label->font()).pixelSize(), 14);
                    QVERIFY(Label->fontMetrics().horizontalAdvance(Label->text()) <= Label->width());
                }
                QCOMPARE(Pins, N == 0 ? 1 : N == 1 ? 2 : 0);
                QCOMPARE(Ask->findChild<QWidget *>("hc.dialog.headerBand")->height(), 78);
                QCOMPARE(Ask->findChild<QWidget *>("hc.dialog.footer")->height(), 64);
                if (auto *Input = Ask->findChild<QLineEdit *>("remote.input"))
                {
                    QVERIFY(Input->hasFocus());
                    QCOMPARE(Input->height(), 32);
                    const auto Field = Input->grab().toImage();
                    const int X = Field.width() / 2;
                    const auto Accent = Theme.colors()[fm::style::Token::Accent];
                    QCOMPARE(Field.pixelColor(X, Field.height() - 1), Accent);
                    QCOMPARE(Field.pixelColor(X, Field.height() - 2), Accent);
                }
                QPainter P(&Questions);
                P.drawPixmap(64 + 672 * (N % 2), 132 + 366 * (N / 2), Ask->grab());
                if (!Dark) {
                    CaptureFonts Large(true, 20);
                    QScopedPointer<QDialog> Big(remote::ui::Question(
                        Page, {N == 1 ? Kind::Event : Kind::Prompt, 1, 0, 0, Encode(M)}, Item, {}, [](QWidget *, QString) {}));
                    Big->show();
                    QTest::qWait(40);
                    Save(Big->grab(), QString("Ask-large-%1").arg(N));
                    auto *Body = Big->findChild<QWidget *>("hc.dialog.body");
                    for (auto *L : Body->findChildren<QLabel *>())
                        if (L->isVisible() && !L->text().isEmpty())
                            QVERIFY2(L->height() >= (L->wordWrap() ? L->heightForWidth(L->width()) : L->fontMetrics().height()), qPrintable(L->text()));
                    for (auto *B : Big->findChild<QWidget *>("hc.dialog.footer")->findChildren<QPushButton *>())
                        QVERIFY(B->width() >= B->fontMetrics().size(Qt::TextShowMnemonic, B->text()).width() + 32);
                }
            }
            Save(Questions, "Ask");
            Tabs->setCurrentIndex(0);
        }
    }
} // namespace hc::tests
