#include "stdafx.h"

/// 고유 라이브러리
#include "UniqueLibs/remote/peer/ui/accept.hpp"
#include "UniqueLibs/remote/peer/ui/questions.hpp"
#include "UniqueLibs/remote/peer/ui/elevation.hpp"
#include "UniqueLibs/remote/peer/ui/tray.hpp"
#include "../captureBoard.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/pair/pair.hpp"
#include "commonLibs/remote/pair/identity.hpp"
#include "commonLibs/remote/admin/approval.hpp"
#include "commonLibs/remote/peer/update.hpp"
#include "commonLibs/remote/client/client.hpp"
/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DetailDelegate.h>
/// 플랫폼/프레임워크 헤더파일
#include <QtWidgets>
#include <QTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <qt_windows.h>

using namespace hc::remote;
using namespace hc::remote::peer;
namespace questions = hc::remote::peer::ui;

#define VERIFY(Value) do { if (!(Value)) { qCritical() << "line" << __LINE__; return 1; } } while (0)

int main(int Argc, char** Argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication App(Argc, Argv);
    auto& Theme = fm::style::ThemeManager::instance();
    Theme.install(App);
    Theme.setDesign(fm::style::Design::PaperFluent);
    Theme.setScheme(App.arguments().contains("dark") ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
    QFontDatabase::addApplicationFont("tools/d2coding/D2Coding-Regular.ttf");
    QFontDatabase::addApplicationFont("tools/d2coding/D2Coding-Bold.ttf");
    const bool Large = App.arguments().contains("large");
    hc::tests::CaptureFonts Fonts(true, Large ? 20 : 15);
    VERIFY(QApplication::font().family() == "Malgun Gothic" && QApplication::font().pixelSize() == (Large ? 20 : 15));
    static_assert(RetryDelay(0) == 2000 && RetryDelay(599999) == 2000 && RetryDelay(600000) == 30000);
    UpdateBand Band;
    VERIFY(Band.Apply({{1, "peer.updating"}}, "B") && Band.visible_ && !Band.late_);
    VERIFY(Band.Apply({{1, "peer.delayed"}}, "B") && Band.visible_ && Band.late_);
    VERIFY(Band.Apply({{1, "peer.reconnected"}}, "B") && !Band.visible_);
    QTemporaryDir Profile;
    VERIFY(Profile.isValid());
    auto Save = [Large](QWidget* View, QString Name) {
        View->show();
        QTest::qWait(50);
        if (auto* Footer = View->findChild<QWidget*>("hc.dialog.footer")) {
            if ((!Large && (View->width() != 640 || Footer->height() != 64)) || View->contentsMargins().left() != 1) return false;
            for (auto* Button : Footer->findChildren<QPushButton*>())
                if ((Large ? Button->height() < Button->fontMetrics().height() : Button->height() != 32)
                    || Button->width() != Button->fontMetrics().size(Qt::TextShowMnemonic, Button->text()).width() + 34)
                    return false;
        }
        auto Directory = qEnvironmentVariable("HC_PEER_CAPTURE");
        return Directory.isEmpty() || (QDir().mkpath(Directory) && View->grab().save(Directory + "/" + Name + ".png"));
    };
    auto VisibleLabel = [](QWidget* View, const QString& Text) -> QLabel* {
        for (auto* Label : View->findChildren<QLabel*>())
            if (Label->isVisible() && Label->text() == Text) return Label;
        return nullptr;
    };
    auto DefaultFocused = [](QDialog* Dialog) {
        auto* Button = qobject_cast<QPushButton*>(Dialog->focusWidget());
        return Button && Button->isDefault();
    };
    Model Host;
    State S;
    S.settings_ = {true, true};
    S.address_ = "203.0.113.24";
    S.listening_ = S.firewall_ = S.service_ = true;
    S.peers_ = {{"a", "ka", 1, "내 PC", {"*"}, true, false, false, true, true}, {"b", "kb", 1, "노트북"}};
    S.connected_["a"] = QDateTime(QDate::currentDate(), QTime(9, 12));
    S.last_["b"] = QDateTime(QDate(2026, 12, 22), QTime(18, 40));
    S.tasks_["a"].append({"job", "압축 해제 · 납품 자료.zip", 62});
    Host.Publish(S);
    QList<Access> Edits;
    Host.apply_ = [&](Settings, QList<Access> Values) { Edits = Values; };
    Host.install_ = [](QList<Access>) {};
    Host.removeService_ = [] {};
    int Count = 0;
    bool Cancelled = false;
    QString Text;
    Host.cancel_ = [&] { Cancelled = true; };
    Host.issue_ = [&](bool) {
        auto Code = pair::Code::Generate(0xcb007118);
        Text = QString::fromLatin1(Code.Display().View());
        emit Host.Code(Text, S.address_, GetTickCount64() + 581000);
        ++Count;
    };
    questions::Accept Page(&Host, nullptr);
    Page.resize(1011, 708);
    Page.show();
    QTest::qWait(50);
    auto* Tree = Page.findChild<QTreeWidget*>();
    VERIFY(Tree && Tree->topLevelItemCount() == 2 && Tree->currentItem());
    QTest::mouseClick(Tree->viewport(), Qt::LeftButton, {}, Tree->visualItemRect(Tree->topLevelItem(0)).center());
    VERIFY(Save(&Page, "PeerAccept"));
    QMenu Tray;
    auto* Menu = questions::AddTrayMenu(&Tray, &Host);
    Menu->popup(QPoint(0, 0));
    VERIFY(Save(Menu, "Tray") && Menu->actions().size() == 3);
    Menu->close();
    VERIFY(Band.Apply({{1, "peer.updating"}}, "작업실 PC"));
    bool Retry = false;
    std::unique_ptr<QWidget> Notice(questions::UpdateNotice(nullptr, Band, [&] { Retry = true; }));
    Notice->resize(706, 54);
    VERIFY(Save(Notice.get(), "Updating"));
    QTest::mouseClick(Notice->findChild<QPushButton*>(), Qt::LeftButton);
    VERIFY(Retry);
    Notice->close();
    auto Capture = [&](State Value, QString Name) {
        Host.Publish(Value);
        return Save(&Page, Name);
    };
    auto Other = S;
    Other.peers_.clear();
    Other.connected_.clear();
    Other.tasks_.clear();
    VERIFY(Capture(Other, "Empty") && Tree->topLevelItemCount() == 0);
    VERIFY(VisibleLabel(Tree, "등록한 PC가 없습니다."));
    VERIFY(VisibleLabel(Tree, "연결 코드를 만든 뒤 다른 PC에서 위치 메뉴(Alt+F1) › PC 추가를 열어 입력하세요."));
    Other.peers_ << S.peers_.first();
    Other.address_.clear();
    VERIFY(Capture(Other, "One"));
    VERIFY(!VisibleLabel(Tree, "등록한 PC가 없습니다."));
    VERIFY(Tree->currentItem()->data(0, fm::ui::DetailDelegate::Detail).toString() == "접속한 적 없음");
    auto* NoTask = VisibleLabel(&Page, "맡긴 작업이 없습니다.");
    VERIFY(NoTask && NoTask->palette().color(NoTask->foregroundRole()) == Theme.colors()[fm::style::Token::Fg2]);
    VERIFY(!Page.findChild<QProgressBar*>()->isVisible());
    Other.address_ = "100.64.0.9";
    Other.peers_.first().name_ = QString(128, QChar(0xac00));
    Other.tasks_["a"] = S.tasks_["a"];
    Other.tasks_["a"].append({"copy", "복사 · 보고서.pdf", 19});
    VERIFY(Capture(Other, "Long"));
    VERIFY(!VisibleLabel(&Page, "맡긴 작업이 없습니다.") && Page.findChild<QProgressBar*>()->isVisible());
    for (int Index = 2; Index <= 12; ++Index)
        Other.peers_.append({QByteArray::number(Index), "key", 1, "PC " + QString::number(Index)});
    Host.Publish(Other);
    Tree->scrollToBottom();
    VERIFY(Save(&Page, "Many") && Tree->verticalScrollBar()->maximum() > 0);
    Model Second;
    Second.Publish(S);
    questions::Accept Disabled(&Second, nullptr);
    Disabled.resize(1011, 708);
    VERIFY(!Disabled.isEnabled() && Save(&Disabled, "Second"));
    Disabled.close();
    Host.Publish(S);
    Tree->setCurrentItem(Tree->topLevelItem(1));
    Host.Publish(S);
    VERIFY(Tree->currentItem() == Tree->topLevelItem(1));
    Page.Commit();
    VERIFY(Edits.isEmpty());
    std::unique_ptr<QDialog> Code(questions::IssueCode(&Page, &Host));
    auto* Scope = Code->findChild<QComboBox*>();
    VERIFY(Scope);
    auto First = Text;
    QTest::keyClick(Scope, Qt::Key_Down);
    VERIFY(Count == 2 && First != Text);
    VERIFY(Save(Code.get(), "Code"));
    VERIFY(Code->findChild<QWidget*>("hc.dialog.header")->property("subtitle") == "다른 PC에서 위치 메뉴(Alt+F1) › PC 추가를 열어 입력하세요");
    VERIFY(qobject_cast<QPushButton*>(Code->focusWidget()) && !Scope->hasFocus());
    auto* Display = VisibleLabel(Code.get(), Text);
    VERIFY(Display && Display->font().bold());
    Code->reject();
    VERIFY(Cancelled);
    std::unique_ptr<QDialog> Add(questions::AddComputer(&Page, std::make_shared<Client>(Profile.path()), {}));
    Add->show();
    auto Fields = Add->findChildren<QLineEdit*>();
    VERIFY(Fields.size() == 3);
    QTest::keyClicks(Fields.first(), Text);
    QInputMethodEvent Input;
    Input.setCommitString("작업실 PC");
    QCoreApplication::sendEvent(Fields.last(), &Input);
    VERIFY(Save(Add.get(), "Add"));
    VERIFY(Fields.first()->font().bold());
    auto* Address = VisibleLabel(Add.get(), "203.0.113.24:42022");
    VERIFY(Address);
    auto Middle = [&Add](QWidget* Widget) { return Widget->mapTo(Add.get(), Widget->rect().center()).y(); };
    VERIFY(qAbs(Middle(Address) - Middle(Fields.first()) - 48) <= 1);
    VERIFY(qAbs(Middle(Fields.last()) - Middle(Address) - 48) <= 1);
    Add->reject();
    VERIFY(Fields.first()->text().isEmpty());
    // The window names the step that failed, in full, whichever address was typed.
    auto Refused = [&](const QString& Where, quint16 Port, const QString& Expected, const QString& Name) {
        std::unique_ptr<QDialog> Failed(questions::AddComputer(&Page, std::make_shared<Client>(Profile.path()), {}));
        Failed->show();
        auto Lines = Failed->findChildren<QLineEdit*>();
        auto* Hint = Failed->findChild<QLabel*>("hc.peer.add.hint");
        QTest::keyClicks(Lines[0], QString::fromLatin1(pair::Code::Generate(0, Port).Display().View()));
        for (auto* Button : Failed->findChildren<QPushButton*>()) if (Button->text() == "직접 입력") Button->click();
        QTest::keyClicks(Lines[1], Where);
        for (auto* Button : Failed->findChildren<QPushButton*>()) if (Button->text() == "등록하고 연결(&O)") Button->click();
        const bool Told = QTest::qWaitFor([&] { return Hint->text().startsWith("등록하지 못했습니다. "); }, 20000);
        if (!Told || !Hint->text().contains(Expected)) {
            qCritical() << Name << Hint->text();
            return false;
        }
        const auto Needed = Hint->fontMetrics().boundingRect(QRect(0, 0, Hint->width(), 1000), Qt::TextWordWrap, Hint->text()).height();
        auto* Footer = Failed->findChild<QWidget*>("hc.dialog.footer");
        const auto Bottom = Hint->mapTo(Failed.get(), QPoint(0, Hint->height())).y();
        const auto Color = Hint->palette().color(QPalette::WindowText);
        const bool Saved = Save(Failed.get(), Name);
        if (Saved && Hint->height() >= Needed && Bottom <= Footer->y() && Color == Theme.colors()[fm::style::Token::Danger]) return true;
        qCritical() << Name << Saved << Hint->size() << Needed << Bottom << Footer->geometry() << Failed->size() << Color;
        return false;
    };
    VERIFY(Refused("bad..name", 42022, "‘bad..name’ 주소를 찾을 수 없습니다.", "AddName"));
    QTcpServer Local;
    VERIFY(Local.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&Local, &QTcpServer::newConnection, &Local, [&] {
        while (auto* To = Local.nextPendingConnection()) {
            To->write("HC-LOCAL-ONLY\r\n");
            To->disconnectFromHost();
        }
    });
    VERIFY(Refused("127.0.0.1", Local.serverPort(), "그 PC가 같은 네트워크의 접속만 받고 있습니다.", "AddRefused"));
    const auto Port = Local.serverPort();
    Local.close();
    VERIFY(Refused("127.0.0.1", Port, "‘127.0.0.1’에서 응답이 없습니다.", "AddOffline"));
    {
        Client Last(Profile.path());
        Last.Submit({"shutdown"}).result_.waitForFinished();
    }
    if (const auto Own = pair::Identity::Load(Profile.path())) {
        admin::SigningKey Key;
        if (Key.Open(QString::fromLatin1(Own->public_.id_.toHex()), false)) Key.Remove();
    }
    bool Remembered = false;
    std::unique_ptr<QDialog> Original(questions::Original(&Page, "작업실 PC", "D:\\프로젝트\\납품\\발표 자료.pptx",
        146'000'000ULL, true, [&](bool On) { Remembered = On; }));
    VERIFY(Save(Original.get(), "Original"));
    VERIFY(DefaultFocused(Original.get()));
    Original->accept();
    VERIFY(Remembered);
    S.peers_[0].admin_ = false;
    S.service_ = false;
    Host.Publish(S);
    std::unique_ptr<QDialog> Enroll(questions::Enroll(&Page, &Host));
    Enroll->show();
    auto* FirstBox = Enroll->findChild<QCheckBox*>();
    VERIFY(FirstBox);
    QTest::keyClick(FirstBox, Qt::Key_Space);
    VERIFY(FirstBox->isChecked() && Save(Enroll.get(), "Enroll"));
    auto NoticeColors = [&](QDialog* Dialog) {
        for (auto* Line : Dialog->findChildren<QLabel*>())
            if (Line->isVisible() && Line->autoFillBackground()
                && Line->palette().color(Line->backgroundRole()) == Theme.colors()[fm::style::Token::Alt]
                && Line->palette().color(Line->foregroundRole()) == Theme.colors()[fm::style::Token::Fg2]) return true;
        return false;
    };
    VERIFY(NoticeColors(Enroll.get()));
    Enroll->reject();
    questions::Plan Plan;
    Plan.pc_.name_ = "작업실 PC";
    Plan.roots_ = {"C:/"};
    Plan.job_ = {QByteArray(16, 'j'), QByteArray(16, 'o'), 1, {{{"Program Files", "OldTool"}}}};
    for (int I = 1; I <= 14; ++I) Plan.job_.items_ << admin::Item{{"Program Files", "OldTool" + QString::number(I)}};
    std::unique_ptr<QDialog> Missing(questions::Missing(&Page, Plan, {}));
    VERIFY(Save(Missing.get(), "Missing"));
    VERIFY(NoticeColors(Missing.get()));
    Missing->reject();
    Plan.job_.items_.removeLast();
    int Confirmed = 0;
    std::unique_ptr<QDialog> Confirm(questions::Confirm(&Page, Plan, [&](questions::Plan Value) { Confirmed = int(Value.job_.items_.size()); }));
    VERIFY(Save(Confirm.get(), "Confirm"));
    VERIFY(DefaultFocused(Confirm.get()));
    std::unique_ptr<QDialog> Single(questions::Confirm(&Page, Plan, [&](questions::Plan Value) {
        Confirmed = int(Value.job_.items_.size());
    }));
    Single->show();
    auto* All = Single->findChild<QCheckBox*>();
    VERIFY(All && All->isChecked());
    QTest::keyClick(All, Qt::Key_Space);
    Single->accept();
    VERIFY(Confirmed == 1);
    Plan.job_.items_.clear();
    Confirm->accept();
    VERIFY(Confirmed == 14);
    return 0;
}
