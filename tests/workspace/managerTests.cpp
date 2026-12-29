/// UIs
#include "managerSample.hpp"
#include "UniqueLibs/workspace/ui/workspaceBooks.hpp"
#include "UniqueLibs/workspace/ui/workspaceWidgets.hpp"

/// 기타 헤더파일
#include "tests/nativeTestInput.hpp"

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include "UniqueLibs/workspace/ui/windowClose.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"
#include "UniqueLibs/workspace/ui/workspaceWidgets.hpp"
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"
#include "UniqueLibs/workspace/ui/workspaceCreateDialog.hpp"
#include "UniqueLibs/workspace/ui/workspacePicture.hpp"
#include "UniqueLibs/workspace/ui/workspaceSettingsPage.hpp"
#include "UniqueLibs/workspace/ui/workspaceSwitcher.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/InputIndicator.h>
#include <fmwidgets/Menu.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QStyleOptionComboBox>
#include "UniqueLibs/workspace/ui/workspaceMarks.hpp"
#include <fmstyle/StylePaint.h>
#include <QDrag>
#include <QDragEnterEvent>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLayout>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QMouseEvent>
#include <QPainter>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryFile>
#include <QtTest>
#include <atomic>
#include <thread>

using namespace hc::tests::workspace;
using fm::style::ThemeManager;

namespace {
// 전환 화면을 띄울 빈 창. 크기는 시안과 같다.
class Window final : public QWidget {
public:
    explicit Window(QSize Size = {1920, 1000}) { resize(Size); show(); }
};

QString Shots() { return qEnvironmentVariable("HC_WORKSPACE_SHOTS", qEnvironmentVariable("HC_UI_ARTIFACT_DIR")); }

// 실제 창을 띄우고 키와 마우스를 보내는 시험은 사용자의 화면을 가로챈다. 가상 머신에서만 돌린다.
bool Native() { return qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM") && QGuiApplication::platformName() == "windows"; }

bool Press(std::initializer_list<WORD> Codes)
{
    QList<INPUT> Events;
    const auto Add = [&](WORD Code, DWORD Flags) { INPUT Event{}; Event.type = INPUT_KEYBOARD; Event.ki.wVk = Code; Event.ki.dwFlags = Flags; Events.append(Event); };
    for (const auto Code : Codes) Add(Code, 0);
    for (auto At = std::rbegin(Codes); At != std::rend(Codes); ++At) Add(*At, KEYEVENTF_KEYUP);
    return SendInput(UINT(Events.size()), Events.data(), sizeof(INPUT)) == UINT(Events.size());
}

// 화면 픽셀 자리로 마우스를 옮기고 Flags 의 단추 일을 함께 보낸다.
bool Mouse(const QPoint& At, DWORD Flags = 0)
{
    INPUT Event{};
    Event.type = INPUT_MOUSE;
    Event.mi.dx = LONG((At.x() * 65536LL + 32768) / GetSystemMetrics(SM_CXSCREEN));
    Event.mi.dy = LONG((At.y() * 65536LL + 32768) / GetSystemMetrics(SM_CYSCREEN));
    Event.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | Flags;
    return SendInput(1, &Event, sizeof(INPUT)) == 1;
}

QPoint OnScreen(const QWidget* Widget, const QPoint& At)
{
    POINT Point{LONG(At.x() * Widget->devicePixelRatioF()), LONG(At.y() * Widget->devicePixelRatioF())};
    ClientToScreen(HWND(Widget->window()->winId()), &Point);
    const auto Inside = Widget->mapTo(Widget->window(), QPoint()) * Widget->devicePixelRatioF();
    return QPoint(Point.x, Point.y) + Inside;
}

// 탭 대신 끌 것
class DragSource final : public QWidget {
public:
    using QWidget::QWidget;
    Qt::DropAction result_ = Qt::IgnoreAction;
    int            count_ = 0;

protected:
    void mousePressEvent(QMouseEvent* Event) override { Event->accept(); }
    void mouseMoveEvent(QMouseEvent*) override
    {
        auto* Data = new QMimeData;
        Data->setData("test/tab", "x");
        QDrag Drag(this);
        Drag.setMimeData(Data);
        result_ = Drag.exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
        ++count_;
    }
};
QString Boards() { return qEnvironmentVariable("HC_WORKSPACE_BOARDS"); }

// 화면을 저장하고, 배율이 100%면 시안의 같은 자리와 나란히 붙인 그림도 만든다.
bool Shoot(const QImage& Picture, const QString& Name, bool Dark, const QString& Board = {}, QRect Crop = {})
{
    if (Shots().isEmpty()) return true;
    const auto Base = QStringLiteral("%1-%2-%3").arg(Name, Dark ? "dark" : "light").arg(qRound(Picture.devicePixelRatio() * 100));
    if (!Picture.save(QDir(Shots()).filePath(Base + ".png"))) return false;
    QImage Wanted(QDir(Boards()).filePath(Board + ".png"));
    if (Board.isEmpty() || Wanted.isNull() || !qFuzzyCompare(Picture.devicePixelRatio(), 1.0)) return true;
    Wanted = Wanted.copy(Crop.isNull() ? Wanted.rect() : Crop);
    QImage Both(Wanted.width() + Picture.width() + 16, qMax(Wanted.height(), Picture.height()), QImage::Format_RGB32);
    Both.fill(Qt::magenta);
    QPainter Painter(&Both);
    Painter.drawImage(0, 0, Wanted);
    Painter.drawImage(Wanted.width() + 16, 0, Picture);
    Painter.end();
    return Both.save(QDir(Shots()).filePath("cmp-" + Base + ".png"));
}

// 제품 부품만 같은 배율로 나란히 놓는다. 설명 그림은 시안 쪽에만 둔다.
QImage Canvas(QSize Size, fm::style::Token Fill = fm::style::Token::Win)
{
    const qreal Scale = QGuiApplication::primaryScreen()->devicePixelRatio();
    QImage Picture((QSizeF(Size) * Scale).toSize(), QImage::Format_ARGB32_Premultiplied);
    Picture.setDevicePixelRatio(Scale);
    Picture.fill(fm::style::themeColorsFor(nullptr)[Fill]);
    return Picture;
}

void Place(QImage& Picture, QWidget* Widget, QPoint At, QRect Crop = {})
{
    if (Crop.isNull()) Crop = Widget->rect();
    QPainter Painter(&Picture);
    Painter.drawPixmap(At, Widget->grab(Crop));
}

bool BoardShot(const QString& Name, bool Dark, const QImage& Picture, const QRect& Region)
{
    if (Shots().isEmpty()) return true;
    const int Scale = qRound(Picture.devicePixelRatio() * 100);
    const auto Base = Name + (Dark ? "-dark" : "-light");
    QDir Dir(Shots());
    if (!Dir.mkpath("compare")) return false;
    const auto File = Base + (Scale == 100 ? QString() : QStringLiteral("-%1").arg(Scale)) + ".png";
    if (!Picture.save(Dir.filePath(File))) return false;
    if (Boards().isEmpty()) return true;
    QImage Reference(QDir(Boards()).filePath(Base + ".png"));
    if (Reference.isNull()) Reference.load(QDir(Boards()).filePath(Name + "-light.png"));
    if (Reference.isNull()) return false;
    auto Pair = Canvas({Region.width() + 16 + qRound(Picture.deviceIndependentSize().width()),
        qMax(Region.height(), qRound(Picture.deviceIndependentSize().height()))});
    QPainter Painter(&Pair);
    Painter.setRenderHint(QPainter::SmoothPixmapTransform);
    Painter.drawImage(QPoint(0, 0), Reference.copy(Region));
    Painter.drawImage(QPoint(Region.width() + 16, 0), Picture);
    Painter.end();
    return Pair.save(Dir.filePath("compare/" + File));
}

void DragTo(QWidget* Source, const QPoint& Global, bool Drop = false)
{
    QMouseEvent Event(Drop ? QEvent::MouseButtonRelease : QEvent::MouseMove, Source->mapFromGlobal(Global), Global,
        Drop ? Qt::LeftButton : Qt::NoButton, Drop ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(Source, &Event);
}

QImage Panel(CWorkspaceSwitcher& Switcher)
{
    // 그림자는 투명이라 창 바탕색 위에 얹어 판만 잘라 낸다.
    const auto Grab = Switcher.grab().toImage();
    const qreal Scale = Grab.devicePixelRatio();
    const auto Area = Switcher.PanelRect();
    auto Result = Grab.copy(QRect((QPointF(Area.topLeft()) * Scale).toPoint(), (QSizeF(Area.size()) * Scale).toSize()));
    Result.setDevicePixelRatio(Scale);
    return Result;
}

void UseTheme(bool Dark) { ThemeManager::instance().setScheme(Dark ? ThemeManager::Scheme::Dark : ThemeManager::Scheme::Light); }

QList<Entry> WithPictures(QList<Entry> Entries, bool Dark)
{
    const char* const Names[] = {"WsFiles", "WsGit", "WsServer", "WsDoc", "WsPhoto"};
    for (int At = 0; At < qMin(5, int(Entries.size())); ++At) {
        QPixmap Picture(QDir(Boards()).filePath(QStringLiteral("th_%1%2.png").arg(Names[At], Dark ? "Dark" : "")));
        if (Picture.isNull()) { Picture = QPixmap(960, 500); Picture.fill(QColor(200, 205, 215)); }
        Entries[At].picture_ = Picture;
        Entries[At].pictureArea_ = QRectF(8 / 1920.0, 80 / 1000.0, 1904 / 1920.0, 812 / 1000.0);
    }
    return Entries;
}
}

// 전환 화면의 예를 설정 화면의 자료로 옮긴다.
QList<WorkspaceSetup> Setups()
{
    const Preset Kinds[] = {Preset::SideBySide, Preset::One, Preset::OneAndTwo, Preset::NarrowWide, Preset::OneAndTwo};
    QList<WorkspaceSetup> Result;
    for (const auto& Value : FiveEntries()) {
        WorkspaceSetup Item;
        Item.id_ = Value.id_;
        Item.name_ = Value.name_;
        Item.icon_ = Value.icon_;
        QStringList Ids;
        for (const auto& Panel : Value.panels_) {
            Ids.append(Panel.id_);
            // '왼쪽 패널'은 자리 이름이라 붙인 이름이 아니다.
            Item.panels_.append({Panel.id_, Panel.name_.endsWith("패널") ? QString() : Panel.name_, int(Panel.tabs_.size())});
        }
        Item.layout_ = hc::workspace::PanelLayout::Make(Kinds[Result.size()], Ids);
        Result.append(Item);
    }
    return Result;
}

// 입력기가 글을 넣는 것처럼 넣는다. QTest::keyClicks 는 한글을 받지 않는다.
void Commit(QWidget* To, const QString& Text)
{
    QInputMethodEvent Event;
    Event.setCommitString(Text);
    QApplication::sendEvent(To, &Event);
}

QPixmap Anew(const QPixmap& Picture) { return QPixmap::fromImage(Picture.toImage().copy()); }

// 열어 둔 전환 화면. 스스로 닫히면 Is() 가 거짓이 된다.
struct Opened {
    Window                       host_;
    QPointer<CWorkspaceSwitcher> board_;
    QLineEdit*                   edit_ = nullptr;

    explicit Opened(const QList<Entry>& Entries, QSize Size = {1920, 1000}, const QString& Previous = "ws2", bool Pictures = true) : host_(Size)
    {
        board_ = new CWorkspaceSwitcher(&host_);
        board_->SetEntries(Entries);
        board_->SetFolders(RecentFolders());
        board_->SetPrevious(Previous);
        board_->SetPictures(Pictures);
        board_->Open();
        edit_ = board_->findChild<QLineEdit*>("hc.workspace.switcher.find");
    }
    bool Is() const { return board_ && board_->isVisible(); }
    void Key(int Which, Qt::KeyboardModifiers Modifiers = Qt::NoModifier) { QTest::keyClick(edit_, Qt::Key(Which), Modifiers); }
    void Find(const QString& Text) { edit_->clear(); Commit(edit_, Text); }
    QStringList Lines() const
    {
        QStringList Result;
        const auto* Rows = board_->findChild<QListView*>("hc.workspace.switcher.list")->model();
        for (int Row = 0; Row < Rows->rowCount(); ++Row) Result.append(Rows->index(Row, 0).data().toString());
        return Result;
    }
};

QList<Entry> ManyEntries(int Count)
{
    QList<Entry> Result;
    for (int At = 0; At < Count; ++At) {
        auto Value = MakeEntry(At < 9 ? At + 1 : 0, QStringLiteral("일감 %1").arg(At + 1), "folder", Preset::SideBySide, {}, {{"가|C:\\가"}, {"나|C:\\나"}});
        Value.id_ = QStringLiteral("many%1").arg(At + 1);
        Value.current_ = At == 0;
        Result.append(Value);
    }
    return Result;
}

class ManagerTests final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        auto& Theme = ThemeManager::instance();
        Theme.setDesign(hc::theme::ProductDesign);
        Theme.setScheme(ThemeManager::Scheme::Light);
        Theme.install(*qApp);
        // 제품의 대화 상자 글꼴(맑은 고딕 15 px).
        QFont Font("Malgun Gothic");
        Font.setPointSizeF(15 * .75);
        Font.setStyleStrategy(QFont::PreferAntialias);
        Font.setHintingPreference(QFont::PreferFullHinting);
        QApplication::setFont(Font);
        QApplication::setFont(Font, "QMenu");
        Theme.setUiFontPx(15);
    }
    void cleanup() { UseTheme(false); }

    void windowSwitch()
    {
        auto Entries = WindowEntries();
        for (bool Pictures : {true, false}) {
            for (bool Ctrl : {false, true}) {
                Opened Now(Entries, {1200, 900}, "ws3", Pictures);
                QCOMPARE(Now.board_->Selected(), "ws3");
                QSignalSpy Go(Now.board_, &CWorkspaceSwitcher::switchRequested);
                QSignalSpy Take(Now.board_, &CWorkspaceSwitcher::alternateRequested);
                Now.Key(Qt::Key_Return, Ctrl ? Qt::ControlModifier : Qt::NoModifier);
                QCOMPARE(Go.size(), Ctrl ? 0 : 1);
                QCOMPARE(Take.size(), Ctrl ? 1 : 0);
                QCOMPARE((Ctrl ? Take : Go).first().first().toString(), "ws3");
            }
        }
        for (const auto& Id : {"ws3", "ws5"}) {
            for (bool Flip : {false, true}) {
                Opened Now(Entries, {1200, 900}, Id);
                Now.board_->SetWindowOptions({Flip, Flip});
                const auto Hints = Now.board_->findChild<QWidget*>("hc.workspace.switcher.hints")->accessibleName();
                QVERIFY(Hints.startsWith(QString(Id) == "ws3" ? (Flip ? "Enter 이 창으로 가져오기" : "Enter 그 창으로 가기")
                    : (Flip ? "Enter 새 창으로 열기" : "Enter 이 창에서 바꾸기")));
                Now.Key(Qt::Key_F10, Qt::ShiftModifier);
                auto* Menu = Now.board_->findChild<QMenu*>("hc.workspace.card.menu");
                QVERIFY(Menu);
                const auto First = Menu->actions().at(0)->text(), Second = Menu->actions().at(1)->text();
                QVERIFY(First.endsWith("\tEnter") && Second.endsWith("\tCtrl+Enter"));
                QVERIFY((Flip ? Second : First).startsWith(QString(Id) == "ws3" ? "그 창으로 가기" : "이 창에서 열기"));
                QVERIFY((Flip ? First : Second).startsWith(QString(Id) == "ws3" ? "이 창으로 가져오기" : "새 창으로 열기"));
                Menu->close();
            }
        }
        Entries[4].canDetach_ = false;
        {
            Opened Locked(Entries, {1200, 900}, "ws5");
            Locked.Key(Qt::Key_Return, Qt::ControlModifier);
            QVERIFY(Locked.Is());
        }
        Entries[2].canBring_ = false;
        Opened Now(Entries, {1200, 900}, "ws3");
        Now.Key(Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(Now.Is());
        auto* Merge = Now.board_->findChild<QPushButton*>("hc.workspace.switcher.mergeAll");
        QVERIFY(Merge && Merge->isVisible());
        QCOMPARE(Now.board_->focusWidget(), Now.edit_);
        Now.Key(Qt::Key_Tab);
        QCOMPARE(Now.board_->focusWidget(), Merge);
        QTest::keyClick(Merge, Qt::Key_Tab);
        QCOMPARE(Now.board_->focusWidget()->objectName(), "hc.workspace.switcher.manage");
        Now.board_->SetEntries(FiveEntries());
        QVERIFY(!Merge->isVisible());
        Now.board_->SetEntries(Entries);
        QSignalSpy Gather(Now.board_, &CWorkspaceSwitcher::mergeAllRequested);
        Now.Key(Qt::Key_M, Qt::AltModifier);
        QTRY_COMPARE_WITH_TIMEOUT(Gather.size(), 1, 700);
    }

    void windowMenu()
    {
        for (int Mode : {0, 1, 2}) {
            Window Host;
            CWorkspaceButton Button("test/tab", &Host);
            Button.SetEntries(Mode == 0 ? FiveEntries() : WindowEntries(Mode == 2));
            if (Mode) Button.SetClosed(ClosedEntries());
            Button.OpenMenu();
            auto* Menu = Button.findChild<QMenu*>("hc.workspace.menu");
            QVERIFY(Menu);
            QSet<QString> Keys;
            for (auto* Item : Menu->actions()) {
                const auto Key = QKeySequence::mnemonic(Item->text()).toString();
                if (Key.isEmpty()) continue;
                QVERIFY2(!Keys.contains(Key), qPrintable(Key));
                Keys.insert(Key);
            }
            QCOMPARE(Keys.size(), 8);
            const auto Actions = Menu->actions();
            QVERIFY(Actions[6]->text().startsWith(Mode == 2 ? "다시 합치기" : "새 창으로 분리"));
            for (int Index : {6, 7, 8}) QCOMPARE(Actions[Index]->isEnabled(), Mode != 0);
            QSignalSpy Toggle(&Button, &CWorkspaceButton::detachRequested);
            QSignalSpy Merge(&Button, &CWorkspaceButton::mergeAllRequested);
            if (Mode) {
                Actions[6]->trigger();
                Actions[7]->trigger();
                QCOMPARE(Toggle.size(), 1);
                QCOMPARE(Merge.size(), 1);
            }
            auto* Recent = Actions[8]->menu();
            QVERIFY(Recent);
            if (Mode) {
                QSignalSpy Open(&Button, &CWorkspaceButton::reopenRequested);
                QSignalSpy Clear(&Button, &CWorkspaceButton::clearClosedRequested);
                Recent->actions()[1]->trigger();
                Recent->actions().last()->trigger();
                QCOMPARE(Open.size(), 1);
                QCOMPARE(Open.first()[0].toString(), "summer");
                QCOMPARE(Clear.size(), 1);
            }
            Menu->close();
        }
    }

    void closeWindow()
    {
        const auto Server = WindowEntries(true)[2];
        QCOMPARE(CloseWindowTip(Server.name_), "닫기 — ‘서버’ 워크스페이스도 닫습니다");
        const RunningItem Doc{RunningItem::Kind::Document, "ws3", "document", "nginx.conf", "저장하지 않은 변경이 있습니다", false, true};
        CWindowCloseDialog Dialog(Server, {Doc, Doc});
        Dialog.show();
        QCOMPARE(Dialog.windowTitle(), "‘서버’ 창을 닫을까요?");
        auto* First = Dialog.findChild<QPushButton*>("hc.workspace.save.0");
        auto* Second = Dialog.findChild<QPushButton*>("hc.workspace.save.1");
        auto* Close = Dialog.findChild<QPushButton*>("hc.workspace.close.accept");
        auto* Cancel = qobject_cast<QPushButton*>(Dialog.focusWidget());
        QVERIFY(First && Second && Close && Cancel);
        QCOMPARE(Cancel->text(), "취소(&C)");
        QCOMPARE(First->text(), "저장(&S)");
        QCOMPARE(Second->text(), "저장");
        QCOMPARE(Close->text(), "버리고 닫기(&D)");
        QSignalSpy Save(&Dialog, &CWindowCloseDialog::saveRequested);
        First->click();
        QVERIFY(!Close->isEnabled() && !First->isEnabled());
        QCOMPARE(Second->text(), "저장(&S)");
        Second->click();
        QCOMPARE(Save.size(), 2);
        QCOMPARE(Save.last()[0].toInt(), 1);
        Dialog.SaveFinished(1, true);
        QVERIFY(!Second->isVisible() && First->isVisible() && !Close->isEnabled());
        Dialog.SaveFinished(0, false, "저장 실패");
        QVERIFY(First->isEnabled() && Close->isEnabled());
        First->click();
        Dialog.SaveFinished(0, true);
        QCOMPARE(Close->text(), "닫기(&D)");
        QVERIFY(!First->isVisible());
        Close->click();
        QCOMPARE(Dialog.result(), int(QDialog::Accepted));
        CWindowCloseDialog Safe(Server, {Doc});
        Safe.show();
        QTest::keyClick(&Safe, Qt::Key_Return);
        QVERIFY(!Safe.isVisible());
        QCOMPARE(Safe.result(), int(QDialog::Rejected));
        CWindowCloseDialog Merge(Server, {Doc});
        Merge.show();
        for (auto* Button : Merge.findChildren<QPushButton*>())
            if (Button->text() == "다시 합치기(&M)") Button->click();
        QCOMPARE(Merge.result(), CWindowCloseDialog::Merge);

        Window Host;
        QLineEdit Editor(&Host);
        Editor.show();
        Editor.setFocus();
        CUndoLine Undo(&Host);
        Undo.move(200, 200);
        QTimer Deadline;
        Deadline.setSingleShot(true);
        Deadline.setTimerType(Qt::PreciseTimer);
        Deadline.start(2000);
        Undo.Present("ws3", "서버", true, &Deadline);
        auto* Seconds = Undo.findChild<QLabel*>("hc.workspace.undo.seconds");
        QVERIFY(Seconds && Seconds->isVisible());
        QCOMPARE(Seconds->text(), "2초");
        QTRY_COMPARE_WITH_TIMEOUT(Seconds->text(), "1초", 1700);
        Undo.Present("w1", "삭제", false, &Deadline);
        QVERIFY(Seconds->isHidden());
    }

    void badgeClick()
    {
        auto Entries = WindowEntries();
        auto& Other = Entries[2];
        Other.badge_ = Badge::Unsaved;
        Other.badgeText_ = "저장 안 함 1";
        for (bool Pictures : {true, false}) for (bool BadgeHit : {false, true}) {
            Opened Now(Entries, {1200, 900}, Other.id_, Pictures);
            QSignalSpy Go(Now.board_, &CWorkspaceSwitcher::switchRequested);
            QSignalSpy Focus(Now.board_, &CWorkspaceSwitcher::badgeRequested);
            QTest::qWait(70);
            if (Pictures) {
                auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card." + Other.id_);
                QVERIFY(Card && Card->isVisible());
                QTest::mouseClick(Card, Qt::LeftButton, Qt::NoModifier,
                                  BadgeHit ? Card->rect().bottomRight() - QPoint(24, 16) : Card->rect().center());
            } else {
                auto* List = Now.board_->findChild<QListView*>("hc.workspace.switcher.list");
                QVERIFY(List && List->isVisible());
                const auto Area = List->visualRect(List->currentIndex());
                QTest::mouseClick(List->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  QPoint(BadgeHit ? Area.right() - 70 : Area.left() + 48, Area.center().y()));
            }
            QCOMPARE(Go.size(), BadgeHit ? 0 : 1);
            QCOMPARE(Focus.size(), BadgeHit ? 1 : 0);
            QCOMPARE((BadgeHit ? Focus : Go).first().first().toString(), Other.id_);
        }
    }

    void windowText()
    {
        std::unique_ptr<QTranslator> Language(hc::ui::InstallTagTranslation(*qApp, QLocale(QLocale::English)));
        if (!Language) QSKIP("English translation unavailable");
        CWorkspaceSettingsPage Page;
        Page.SetWorkspaces(Setups());
        Page.Load({});
        Page.resize(741, 1100);
        Page.show();
        int Missing = 0;
        for (int Px : {14, 20}) {
            auto Font = Page.font();
            Font.setPixelSize(Px);
            Page.setFont(Font);
            QApplication::processEvents();
            for (const auto Name : {"newWindow", "bringHere", "restoreWindows", "closedLimit"}) {
                auto* Combo = Page.findChild<QComboBox*>(QString("hc.settings.workspace.") + Name);
                QVERIFY(Combo);
                QStyleOptionComboBox Option;
                Option.initFrom(Combo);
                const auto Area = Combo->style()->subControlRect(QStyle::CC_ComboBox, &Option, QStyle::SC_ComboBoxEditField, Combo);
                int Need = 0;
                for (int I = 0; I < Combo->count(); ++I) Need = qMax(Need, Combo->fontMetrics().horizontalAdvance(Combo->itemText(I)));
                qInfo() << "choice width" << Name << QFontInfo(Combo->font()).pixelSize() << Need << Area.width() << Combo->sizeHint() << Combo->width();
                Missing = qMax(Missing, Need - Area.width());
            }
        }
        for (int Width : {850, 640, 480, 440, 380}) {
            Opened Now(WindowEntries(), {Width, 580}, "ws3");
            auto* Line = Now.board_->findChild<QWidget*>("hc.workspace.switcher.hints");
            QVERIFY(Line && Line->isVisible());
            QFont Large = Line->font();
            Large.setPixelSize(20);
            Line->setFont(Large);
            const QFontMetricsF Metrics(fm::style::pixelFont(Line->font(), 12));
            qreal Needed = 32;
            for (const auto& Item : Line->accessibleName().split(", ")) {
                const auto Key = Item.section(' ', 0, 0);
                Needed += KeySize(Key, Line->font()).width() + 4 + Metrics.horizontalAdvance(Item.section(' ', 1));
                if (Key == "Esc") break;
                Needed += 16;
            }
            qInfo() << "hint width" << Line->accessibleName() << Needed << Line->width();
            if (Needed > Line->width()) {
                // 폭이 모자란 경우 오른쪽에 남긴 Esc 안내가 온전히 그려졌는지 같은 키를 단독으로 그려 비교한다.
                HintLine Reference;
                Reference.setFont(Line->font());
                Reference.resize(Line->size());
                Reference.SetHints({}, {"Esc", "Close"});
                const auto End = [&](QWidget* Widget) {
                    QImage Image(Widget->size(), QImage::Format_ARGB32_Premultiplied);
                    Image.fill(Qt::transparent);
                    Widget->render(&Image, {}, {}, QWidget::DrawChildren);
                    const int Width = qFloor(KeySize("Esc", Line->font()).width() + 4 + Metrics.horizontalAdvance("Close"));
                    return Image.copy(Image.width() - Width - 16, 0, Width, Image.height());
                };
                QCOMPARE(End(Line), End(&Reference));
            }
        }
        QCOMPARE(Missing, 0);
    }

    void compactWorkspaceSettings_data()
    {
        QTest::addColumn<bool>("English");
        QTest::newRow("ko") << false;
        QTest::newRow("en") << true;
    }

    void compactWorkspaceSettings()
    {
        QFETCH(bool, English);
        std::unique_ptr<QTranslator> Language;
        if (English) {
            Language.reset(hc::ui::InstallTagTranslation(*qApp, QLocale(QLocale::English)));
            if (!Language) QSKIP("English translation unavailable");
        }
        QScrollArea Scroll;
        Scroll.setFrameShape(QFrame::NoFrame);
        Scroll.setWidgetResizable(true);
        auto* Page = new CWorkspaceSettingsPage(&Scroll);
        Scroll.setWidget(Page);
        Page->SetWorkspaces(Setups(), "ws5");
        Page->Load({});
        Scroll.resize(1210, 520);
        Scroll.show();
        int Overflow = 0;
        for (int Width : {1190, 971, 924, 741, 1190}) {
            QTest::qWait(80);
            Scroll.resize(Width + Scroll.width() - Scroll.viewport()->width(), 520);
            QTest::qWait(90);
            auto* List = Page->findChild<QWidget*>("hc.settings.workspace.list");
            auto* Picture = Page->findChild<QWidget*>("hc.settings.workspace.picture");
            auto* Split = Page->findChild<QPushButton*>("hc.settings.workspace.splitRight");
            QVERIFY(List && Picture && Split);
            qInfo() << "viewport, page, list, picture, split, overflow" << Scroll.viewport()->width() << Page->minimumSizeHint().width()
                    << List->width() << Picture->width() << Split->width() << Scroll.horizontalScrollBar()->maximum();
            if (Scroll.horizontalScrollBar()->maximum() > 0) {
                auto* Upper = Page->layout()->itemAt(0)->layout();
                for (auto* Card : {Upper->itemAt(0)->widget(), Upper->itemAt(1)->widget()}) {
                    auto* Rows = Card->layout();
                    for (int I = 0; I < Rows->count(); ++I) qInfo() << I << Rows->itemAt(I)->minimumSize();
                }
            }
            Overflow = qMax(Overflow, Scroll.horizontalScrollBar()->maximum());
            if (Width == 1190) {
                QCOMPARE(Picture->width(), 260);
                QVERIFY(!Split->text().isEmpty());
            }
        }
        QCOMPARE(Overflow, 0);
    }

    void windowSettings()
    {
        CWorkspaceSettingsPage Page;
        Page.SetWorkspaces(Setups());
        QSignalSpy Edited(&Page, &CWorkspaceSettingsPage::edited);
        Page.Load({});
        QCOMPARE(Edited.size(), 0);
        Page.resize(Page.minimumSizeHint().width(), 1100);
        Page.show();
        QApplication::processEvents();
        auto* Card = Page.findChild<QWidget*>("hc.settings.workspace.windows");
        QVERIFY(Card);
        QSet<QString> Keys;
        for (auto* Label : Card->findChildren<QLabel*>()) {
            const auto Key = QKeySequence::mnemonic(Label->text()).toString();
            if (!Key.isEmpty()) Keys.insert(Key);
            QVERIFY2(Label->heightForWidth(Label->width()) <= Label->height(), qPrintable(Label->text()));
        }
        QCOMPARE(Keys.size(), 5);
        const auto Field = [&](const QString& Name) { return Card->findChild<QComboBox*>("hc.settings.workspace." + Name); };
        auto* Remember = Card->findChild<QCheckBox*>("hc.settings.workspace.rememberPosition");
        QVERIFY(Remember && Remember->isChecked());
        QCOMPARE(Field("closedLimit")->currentData().toInt(), 10);
        const auto* Common = Page.findChild<QComboBox*>("hc.settings.workspace.menu");
        QCOMPARE(Field("newWindow")->mapTo(&Page, QPoint()).x(), Common->mapTo(&Page, QPoint()).x());
        for (auto* Combo : Card->findChildren<QComboBox*>()) Combo->setCurrentIndex(Combo->count() - 1);
        Remember->setChecked(false);
        QCOMPARE(Edited.size(), 5);
        QJsonObject Saved;
        Page.Store(Saved);
        const auto Values = hc::workspace::ReadSettings(Saved);
        QVERIFY(Values.newWindow_ && Values.bringHere_ && !Values.restoreWindows_ && !Values.rememberPosition_);
        QCOMPARE(Values.closedLimit_, 20);
        Page.Load({});
        Page.Load(Saved);
        QCOMPARE(Field("closedLimit")->currentData().toInt(), 20);
        QCOMPARE(Edited.size(), 5);
    }

    void windowLooks_data() { switcherLooks_data(); }
    void windowLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        auto Values = WindowEntries();
        {
            Opened Now(Values, {1152, 698}, "ws3");
            auto Image = Canvas({1152, 698}, fm::style::Token::Alt);
            Place(Image, Now.board_, {8, 16});
            QVERIFY(BoardShot("Switch", dark, Image, {0, 0, 1152, 698}));
        }
        {
            auto Image = Canvas({1384, 560});
            for (bool Detached : {false, true}) {
                Window Host;
                CWorkspaceButton Button("test/tab", &Host);
                Button.SetEntries(WindowEntries(Detached));
                Button.SetPrevious("ws2");
                Button.SetClosed(ClosedEntries());
                Button.adjustSize();
                Button.OpenMenu();
                auto* Menu = Host.findChild<fm::ui::Menu*>("hc.workspace.menu");
                QVERIFY(Menu);
                Menu->setActiveAction(Menu->actions()[6]);
                QTest::qWait(150);
                const int X = Detached ? 462 : 0;
                Place(Image, &Button, {X + 34, 9});
                Place(Image, Menu, QPoint(X + 41, 45) - Menu->panelRect().topLeft());
                Menu->close();
            }
            for (bool Other : {false, true}) {
                Opened Now(Values, {818, 800}, Other ? "ws3" : "ws5");
                Now.Key(Qt::Key_F10, Qt::ShiftModifier);
                auto* Menu = Now.board_->findChild<fm::ui::Menu*>("hc.workspace.card.menu");
                QVERIFY(Menu);
                Menu->setActiveAction(Menu->actions()[Other ? 0 : 1]);
                QTest::qWait(150);
                const int Y = Other ? 272 : 0;
                auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card." + Now.board_->Selected());
                QVERIFY(Card);
                Place(Image, Card, {939, Y + 16});
                Place(Image, Menu, QPoint(1044, Y + 81) - Menu->panelRect().topLeft());
                Menu->close();
            }
            QVERIFY(BoardShot("BarMenu", dark, Image, {40, 166, 1360, 560}));
        }
        using Kind = RunningItem::Kind;
        {
            auto Server = Values[2];
            Server.panels_[0].tabs_.append(TabEntry{});
            CWindowCloseDialog Dialog(Server, {{Kind::Shell, "ws3", "terminal", "web01, web02, db01", "셸 3개가 실행 중이며 닫으면 끝납니다"},
                {Kind::Document, "ws3", "document", "nginx.conf", "저장하지 않은 변경이 있습니다", false, true}});
            Dialog.show();
            auto Image = Canvas({1360, 456});
            Place(Image, &Dialog, {700, 0});
            Window Host;
            CUndoLine Undo(&Host);
            Undo.setGeometry(0, 0, 660, 34);
            QTimer Deadline;
            Deadline.setSingleShot(true);
            Deadline.start(8000);
            Undo.Present("test", "서버", true, &Deadline);
            auto* Seconds = Undo.findChild<QLabel*>("hc.workspace.undo.seconds");
            QVERIFY(Seconds);
            QCOMPARE(Undo.width() - Seconds->geometry().right() - 1, 17);
            QCOMPARE(Undo.sizeHint().height(), 34);
            Place(Image, &Undo, {0, 174});
            CWorkspaceButton Button("test/tab", &Host);
            Button.SetEntries(Values);
            Button.SetClosed(ClosedEntries());
            Button.OpenClosedMenu();
            auto* Recent = Button.findChild<fm::ui::Menu*>("hc.workspace.recent");
            QVERIFY(Recent);
            Recent->setActiveAction(Recent->actions().first());
            QTest::qWait(150);
            Place(Image, Recent, QPoint(0, 300) - Recent->panelRect().topLeft());
            Recent->close();
            QVERIFY(BoardShot("CloseX", dark, Image, {40, 166, 1360, 456}));
        }
        {
            CQuitDialog Quit({{Kind::Copy, "ws1", "folder", "파일 관리", "문서 백업으로 복사 중 · 64%"},
                {Kind::Shell, "ws3", "terminal", "서버", "셸 3개 실행 중", true}}, nullptr, 2);
            Quit.show();
            QVERIFY(BoardShot("CloseRules", dark, Quit.grab().toImage(), {40, 421, 660, 344}));
        }
        {
            CWorkspaceSettingsPage Page;
            Page.SetWorkspaces(Setups(), "ws5");
            Page.SetDraftCount(1);
            Page.resize(995, 1100);
            Page.show();
            QApplication::processEvents();
            auto* Card = Page.findChild<QWidget*>("hc.settings.workspace.windows");
            QVERIFY(Card);
            QVERIFY(BoardShot("Settings", dark, Page.grab(QRect(0, Card->y(), 995, 490)).toImage(), {288, 250, 995, 490}));
        }
    }

    void lostDropTarget()
    {
        Window Host({540, 400}), Other({440, 400});
        Host.move(30, 40);
        Other.move(640, 40);
        CWorkspaceButton From("test/tab", &Other);
        From.SetEntries(WindowEntries());
        From.adjustSize();
        From.move(10, 50);
        auto* Single = From.findChild<QPushButton*>("hc.workspace.button.single");
        QSignalSpy Merge(&From, &CWorkspaceButton::mergeAtRequested);
        QSignalSpy Detach(&From, &CWorkspaceButton::detachAtRequested);
        for (bool Cover : {false, true}) {
            auto* To = new CWorkspaceButton("test/tab", &Host);
            To->SetEntries(WindowEntries(true));
            To->adjustSize();
            To->move(60, 50);
            QApplication::processEvents();
            const auto At = To->mapToGlobal(To->rect().center());
            QTest::mousePress(Single, Qt::LeftButton);
            DragTo(Single, At);
            QVERIFY(Host.findChild<QWidget*>("hc.workspace.dropOutline"));
            QWidget Front;
            if (Cover) {
                Front.setAttribute(Qt::WA_ShowWithoutActivating);
                Front.setGeometry(QRect(At - QPoint(60, 60), QSize(120, 120)));
                Front.show();
                Front.raise();
            } else delete To;
            DragTo(Single, At, true);
            QCOMPARE(Detach.size(), 0);
            QCOMPARE(Merge.size(), 0);
        }
    }

    void cardTip()
    {
        auto Entries = FiveEntries();
        Entries.last().name_ = "A name that will fit some cards";
        Opened Now(Entries);
        auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card.ws5");
        QVERIFY(Card);
        Card->resize(120, Card->height());
        QCOMPARE(Card->toolTip(), Entries.last().name_);
        Card->resize(620, Card->height());
        QVERIFY(Card->toolTip().isEmpty());
        Entries.last().name_ = QString(150, 'W');
        Now.board_->SetEntries(Entries);
        QCOMPARE(Card->toolTip(), Entries.last().name_);
        Entries.removeLast();
        Now.board_->SetEntries(Entries);
        QCOMPARE(Card->objectName(), "hc.workspace.card.new");
        QVERIFY(Card->toolTip().isEmpty());
    }

    void windowDrag_data() { switcherLooks_data(); }
    void windowDrag()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        {
            auto Values = FiveEntries();
            Values[0].current_ = false;
            Values[3].current_ = true;
            Values[2].canDetach_ = true;
            Opened Now({Values[3], Values[4], Values[2]}, {892, 358}, "ws4");
            auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card.ws3");
            auto* Next = Now.board_->findChild<QWidget*>("hc.workspace.card.ws5");
            QVERIFY(Card && Next);
            QSignalSpy Detach(Now.board_, &CWorkspaceSwitcher::detachAtRequested);
            QSignalSpy Order(Now.board_, &CWorkspaceSwitcher::reorderRequested);
            const QPoint Outside(1168, 456);
            QTest::mousePress(Card, Qt::LeftButton);
            DragTo(Card, Outside);
            auto* Ghost = Card->findChild<QWidget*>("hc.workspace.dragPicture");
            QVERIFY(Ghost && Ghost->isVisible() && Ghost->isWindow());
            QVERIFY(Ghost->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
            auto* Current = Now.board_->findChild<QPushButton*>("hc.workspace.switcher.manage");
            auto* Doc = Now.board_->findChild<QAbstractButton*>("hc.workspace.card.ws4");
            QVERIFY(Doc->accessibleName().contains("지금"));
            QVERIFY(!Doc->isChecked() && !Current->isVisible());
            const auto Frame = Now.board_->PanelRect();
            const int Left = Doc->mapTo(Now.board_, QPoint()).x() - Frame.x();
            const int Right = Frame.right() - Card->mapTo(Now.board_, Card->rect().topRight()).x();
            QCOMPARE(Left, Right);
            auto Image = Canvas({1360, 440});
            Place(Image, Now.board_, {0, 0}, Now.board_->PanelRect());
            Place(Image, Ghost, {919, 159});
            QVERIFY(BoardShot("DragOut", dark, Image, {57, 129, 1360, 440}));
            Now.Key(Qt::Key_Escape);
            DragTo(Card, Outside, true);
            QVERIFY(Now.Is() && !Card->graphicsEffect());
            QVERIFY(Current->isVisible() && Doc->isChecked());
            QCOMPARE(Detach.size(), 0);
            QTest::mousePress(Card, Qt::LeftButton);
            const auto To = Next->mapToGlobal(Next->rect().center());
            DragTo(Card, To);
            DragTo(Card, To, true);
            QCOMPARE(Order.size(), 1);
            QCOMPARE(Order.first()[1].toInt(), 1);
            QTest::mousePress(Card, Qt::LeftButton);
            DragTo(Card, Outside);
            DragTo(Card, Outside, true);
            QCOMPARE(Detach.size(), 1);
            QCOMPARE(Detach.first()[1].toPoint(), Outside);
        }
        {
            Opened Narrow(WindowEntries().mid(1, 3), {840, 358}, "ws4");
            auto* First = Narrow.board_->findChild<QAbstractButton*>("hc.workspace.card.ws2");
            auto* Last = Narrow.board_->findChild<QAbstractButton*>("hc.workspace.card.ws4");
            auto* Merge = Narrow.board_->findChild<QPushButton*>("hc.workspace.switcher.mergeAll");
            QVERIFY(Merge->isVisible());
            const auto Before = Narrow.edit_->geometry();
            QTest::mousePress(Last, Qt::LeftButton);
            DragTo(Last, QPoint(1100, 280));
            const auto Frame = Narrow.board_->PanelRect();
            QCOMPARE(Frame.width(), 808);
            QCOMPARE(First->mapTo(Narrow.board_, QPoint()).x() - Frame.x(),
                Frame.right() - Last->mapTo(Narrow.board_, Last->rect().topRight()).x());
            QCOMPARE(Narrow.edit_->geometry(), Before);
            QVERIFY(!Merge->isVisible());
            Narrow.Key(Qt::Key_Escape);
            DragTo(Last, QPoint(1100, 280), true);
            QVERIFY(Merge->isVisible());
        }
        {
            Window Host({912, 640}), Other({664, 400});
            Host.move(32, 32);
            Other.move(744, 368);
            CWorkspaceButton From("test/tab", &Other), To("test/tab", &Host);
            From.SetEntries(WindowEntries(true));
            To.SetEntries(WindowEntries());
            From.adjustSize();
            To.adjustSize();
            To.move(744, 37);
            QApplication::processEvents();
            auto* Single = From.findChild<QPushButton*>("hc.workspace.button.single");
            QSignalSpy Merge(&From, &CWorkspaceButton::mergeAtRequested);
            QTest::mousePress(Single, Qt::LeftButton);
            const auto At = To.mapToGlobal(To.rect().center());
            DragTo(Single, At);
            auto* Ghost = Single->findChild<QWidget*>("hc.workspace.dragPicture");
            auto* Ring = Host.findChild<QWidget*>("hc.workspace.dropOutline");
            QVERIFY(Ring && Ghost);
            auto Image = Canvas({680, 420});
            Place(Image, &Host, {0, 0}, QRect(696, 16, 216, 225));
            Place(Image, Ghost, {64, 32});
            Place(Image, &From, {512, 357});
            QVERIFY(BoardShot("DragIn", dark, Image, {728, 48, 680, 420}));
            DragTo(Single, At, true);
            QCOMPARE(Merge.size(), 1);
            QCOMPARE(Merge.first()[0].toString(), "ws3");
            QCOMPARE(Merge.first()[1].value<CWorkspaceButton*>(), &To);
            QVERIFY(!From.findChild<QMenu*>("hc.workspace.menu"));
            QVERIFY(!Host.findChild<QWidget*>("hc.workspace.dropOutline"));
        }
    }

    void switcherLooks_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void switcherLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        Window Host;
        const auto Show = [&](const QList<Entry>& Entries, const QString& Name, const QString& Board, QRect Crop, const QString& Find = {}, bool Pictures = true, int Choose = 0) {
            QPointer Switcher = new CWorkspaceSwitcher(&Host);
            Switcher->SetEntries(Entries);
            Switcher->SetFolders(RecentFolders());
            Switcher->SetPrevious("ws2");
            Switcher->SetPictures(Pictures);
            Switcher->Open();
            auto* Edit = Switcher->findChild<QLineEdit*>("hc.workspace.switcher.find");
            if (!Find.isEmpty()) QTest::keyClicks(Edit, Find);
            for (int At = 0; At < Choose; ++At) QTest::keyClick(Edit, Find.isEmpty() ? Qt::Key_Right : Qt::Key_Down);
            QApplication::processEvents();
            QVERIFY(Shoot(Panel(*Switcher), Name, dark, Board, Crop));
            Switcher->close();
        };
        const auto Five = WithPictures(FiveEntries(), dark), Ten = WithPictures(TenEntries(), dark);
        Show(Five, "switcher", dark ? "MainDark" : "Main", QRect(424, 168, 1072, 618));
        Show(Five, "switcher-find", dark ? "" : "SwitchFind", QRect(40, 40, 1072, 642), "photo", true, 1);
        Show(Five, "switcher-names", dark ? "" : "SwitchAlt", QRect(1152, 158, 480, 218), {}, false);
        Show({Five[0]}, "switcher-one", dark ? "" : "SwitchStates", QRect(740, 156, 660, 314));
        {
            // 다시 켠 뒤 아직 열지 않은 카드
            Opened Fresh(FiveEntries());
            QVERIFY(Shoot(Fresh.board_->findChild<QWidget*>("hc.workspace.card.ws3")->grab().toImage(), "switcher-fresh", dark, dark ? "" : "SwitchStates", QRect(39, 157, 330, 236)));
            Fresh.board_->close();
        }
        Show(Ten, "switcher-ten", dark ? "" : "SwitchStates", QRect(40, 536, 1072, 570), {}, true, 3);
    }

    void barLooks_data() { switcherLooks_data(); }
    void barLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        const auto Board = dark ? QString() : QStringLiteral("BarSwitch");
        // 메뉴 줄 바탕 위에 놓고 단추 둘레를 함께 찍는다.
        QWidget Host;
        Host.resize(1920, 400);
        auto Entries = FiveEntries();
        CWorkspaceButton Button("test/tab", &Host);
        CInputStateLabel State(&Host);
        auto Language = fm::ui::InputLanguage::Hangul;
        State.SetReader([&] { return std::optional(Language); });
        Button.SetEntries(Entries);
        Button.SetPrevious("ws2");
        Button.move(8, 4);
        State.move(1000, 4);
        Host.show();
        Button.adjustSize();
        QCOMPARE(Button.height(), 32);
        const auto Save = [&](QRect Area, const QString& Name, QRect Crop) { return Shoot(Host.grab(Area).toImage(), Name, dark, Board, Crop); };
        QVERIFY(Save(QRect(1000, 4, 32, 32), "bar-hangul", QRect(57, 921, 32, 32)));
        Language = fm::ui::InputLanguage::Latin;
        State.Refresh();
        QVERIFY(Save(QRect(1000, 4, 32, 32), "bar-latin", QRect(151, 921, 32, 32)));
        Entries[2].badge_ = Badge::Answer;
        Button.SetEntries(Entries);
        Button.adjustSize();
        QVERIFY(Save(Button.geometry(), "bar-answer", QRect(57, 787, 317, 32)));
        Entries[2].badge_ = Badge::Terminal;
        Button.SetEntries(Entries);
        Button.SetExpanded(true);
        Button.adjustSize();
        QVERIFY(Button.IsExpanded());
        QVERIFY(Save(Button.geometry(), "bar-expanded", QRect(1011, 648, 551, 32)));
        Button.SetExpanded(false);
        Button.adjustSize();
        QTest::qWait(150);
        Button.OpenMenu();
        auto* Menu = Host.findChild<QMenu*>("hc.workspace.menu");
        QVERIFY(Menu);
        QTest::keyClick(Menu, Qt::Key_Down);
        QTest::keyClick(Menu, Qt::Key_Down);
        QTest::keyClick(Menu, Qt::Key_Down);
        QApplication::processEvents();
        QVERIFY(Save(Button.geometry(), "bar-button", QRect(1400, 162, 162, 32)));
        QVERIFY(Shoot(Menu->grab().toImage(), "bar-menu", dark, Board, QRect(1385, 190, 360, 372)));
        Menu->close();
    }

    void dialogLooks_data() { switcherLooks_data(); }
    void dialogLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        const auto Board = [&](const QString& Name) { return dark ? QString() : Name; };
        const auto Save = [&](QDialog& Dialog, const QString& Name, const QString& From, QRect Crop) {
            Dialog.show();
            QApplication::processEvents();
            return Shoot(Dialog.grab().toImage(), Name, dark, Board(From), Crop);
        };
        CreateOptions Options;
        Options.gitAvailable_ = true;
        Options.nextNumber_ = 2;
        Options.homeFolder_ = "C:/Users/DevTester";
        Options.recentRepositories_ = {"C:/Projects/PhotoNote"};
        Options.current_ = FiveEntries()[0];
        CWorkspaceCreateDialog Create(Options);
        Create.Choose(Template::Git);
        QVERIFY(Save(Create, "create", "NewWs", QRect(41, 41, 886, 728)));
        const auto Entries = FiveEntries();
        CWorkspaceRenameDialog Rename(Entries[1]);
        QVERIFY(Save(Rename, "rename", {}, {}));
        CWorkspaceDeleteDialog Delete(Entries[2], {{RunningItem::Kind::Shell, "ws3", "terminal", "web01, web02, db01", "셸 3개가 실행 중이며 삭제하면 끝납니다"}});
        QVERIFY(Save(Delete, "delete", "Confirms", QRect(41, 159, 658, 266)));
        CQuitDialog Quit({{RunningItem::Kind::Copy, "ws1", "folder", "파일 관리", "문서 백업으로 복사 중 · 64%"}, {RunningItem::Kind::Shell, "ws3", "terminal", "서버", "셸 3개 실행 중"}});
        QVERIFY(Save(Quit, "quit", "Confirms", QRect(741, 159, 658, 322)));
    }

    void settingsLooks_data() { switcherLooks_data(); }
    void settingsLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        QWidget Host;
        Host.resize(995, 700);
        CWorkspaceSettingsPage Page(&Host);
        Page.setGeometry(Host.rect());
        Page.SetWorkspaces(Setups(), "ws5");
        Page.SetDraftCount(1);
        QVERIFY(Page.findChild<QListWidget*>("hc.settings.workspace.panels"));
        Page.findChild<QListWidget*>("hc.settings.workspace.panels")->setCurrentRow(1);
        Host.show();
        QApplication::processEvents();
        QVERIFY(Shoot(Host.grab().toImage(), "settings", dark, dark ? "SettingsDark" : "Settings", QRect(288, 120, 995, 700)));
    }

    // ------------------------------------------------------------ 전환 화면

    void switcherKeys()
    {
        // 처음 고르는 카드는 바로 전 워크스페이스다. 같은 키를 다시 누르면 다음으로, 끝이면 처음으로 돈다.
        Opened Now(FiveEntries());
        QCOMPARE(Now.board_->Selected(), "ws2");
        Now.Key(Qt::Key_AsciiTilde, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(Now.board_->Selected(), "ws3");
        for (int At = 0; At < 3; ++At) Now.Key(Qt::Key_QuoteLeft, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(Now.board_->Selected(), "ws1");
        Now.Key(Qt::Key_Right);
        Now.Key(Qt::Key_Down);
        QCOMPARE(Now.board_->Selected(), "ws5");
        Now.Key(Qt::Key_Left);
        QCOMPARE(Now.board_->Selected(), "ws4");
        Now.Key(Qt::Key_Up);
        QCOMPARE(Now.board_->Selected(), "ws1");
        Now.Key(Qt::Key_End);
        QVERIFY(Now.board_->Selected().isEmpty());       // '새 워크스페이스' 카드
        Now.Key(Qt::Key_Home);
        QCOMPARE(Now.board_->Selected(), "ws1");
        Now.Key(Qt::Key_End);
        QSignalSpy Create(Now.board_, &CWorkspaceSwitcher::createRequested);
        Now.Key(Qt::Key_Return);
        QCOMPARE(Create.size(), 1);
        QVERIFY(!Now.Is());
    }

    void switcherAnswers()
    {
        {
            Opened Now(FiveEntries());
            QSignalSpy Switch(Now.board_, &CWorkspaceSwitcher::switchRequested);
            Now.Key(Qt::Key_Return);
            QCOMPARE(Switch.size(), 1);
            QCOMPARE(Switch[0][0].toString(), "ws2");
            QVERIFY(!Now.Is());
        }
        {
            Opened Now(FiveEntries());
            QSignalSpy Switch(Now.board_, &CWorkspaceSwitcher::switchRequested);
            Now.Key(Qt::Key_4, Qt::ControlModifier | Qt::ShiftModifier);
            QCOMPARE(Switch.size(), 1);
            QCOMPARE(Switch[0][0].toString(), "ws4");
        }
        {
            // 없는 번호는 아무 일도 하지 않고 열어 둔다.
            Opened Now(FiveEntries());
            QSignalSpy Switch(Now.board_, &CWorkspaceSwitcher::switchRequested);
            Now.Key(Qt::Key_9, Qt::ControlModifier | Qt::ShiftModifier);
            QCOMPARE(Switch.size(), 0);
            QVERIFY(Now.Is());
            Now.Key(Qt::Key_Escape);
            QCOMPARE(Switch.size(), 0);
            QVERIFY(!Now.Is());
        }
        {
            Opened Now(FiveEntries());
            QSignalSpy Create(Now.board_, &CWorkspaceSwitcher::createRequested);
            Now.Key(Qt::Key_N, Qt::ControlModifier);
            QCOMPARE(Create.size(), 1);
        }
        {
            Opened Now(FiveEntries());
            QSignalSpy Manage(Now.board_, &CWorkspaceSwitcher::manageRequested);
            QTest::mouseClick(Now.board_->findChild<QPushButton*>("hc.workspace.switcher.manage"), Qt::LeftButton);
            QCOMPARE(Manage.size(), 1);
        }
        {
            Opened Now(FiveEntries());
            QSignalSpy Switch(Now.board_, &CWorkspaceSwitcher::switchRequested);
            QTest::mouseClick(Now.board_->findChild<QWidget*>("hc.workspace.card.ws3"), Qt::LeftButton);
            QCOMPARE(Switch.size(), 1);
            QCOMPARE(Switch[0][0].toString(), "ws3");
        }
    }

    void switcherMenu()
    {
        Opened Now(FiveEntries());
        QSignalSpy Rename(Now.board_, &CWorkspaceSwitcher::renameRequested), Duplicate(Now.board_, &CWorkspaceSwitcher::duplicateRequested), Delete(Now.board_, &CWorkspaceSwitcher::deleteRequested);
        Now.Key(Qt::Key_F10, Qt::ShiftModifier);
        auto* Menu = Now.board_->findChild<QMenu*>("hc.workspace.card.menu");
        QVERIFY(Menu);
        QStringList Names;
        QAction* Last = nullptr;
        for (auto* Item : Menu->actions()) if (!Item->isSeparator()) { Names.append(Item->text().section('\t', 0, 0)); Last = Item; }
        qInfo() << "카드 메뉴" << Names;
        QCOMPARE(Names.size(), 5);
        Last->trigger();
        QCoreApplication::processEvents();
        QCOMPARE(Delete.size(), 1);
        QCOMPARE(Delete[0][0].toString(), "ws2");
        QCOMPARE(Rename.size() + Duplicate.size(), 0);
    }

    void switcherFinds_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("lines");
        QTest::newRow("name") << "사진 정" << QStringList{"워크스페이스 1", "사진 정리"};
        QTest::newRow("without space") << "사진정리" << QStringList{"워크스페이스 1", "사진 정리"};
        QTest::newRow("initials") << "ㅅㅈㅈㄹ" << QStringList{"워크스페이스 1", "사진 정리"};
        QTest::newRow("tab place") << "nginx" << QStringList{"열린 탭 1", "nginx"};
        QTest::newRow("slash either way") << "etc\\ng" << QStringList{"열린 탭 1", "nginx"};
        QTest::newRow("folder") << "세금" << QStringList{"최근 폴더 1", "세금 자료"};
        QTest::newRow("nothing") << "없는것" << QStringList{};
        QTest::newRow("not a pattern") << "(.*" << QStringList{};
    }
    void switcherFinds()
    {
        QFETCH(QString, text);
        QFETCH(QStringList, lines);
        Opened Now(FiveEntries());
        Now.Find(text);
        QCOMPARE(Now.Lines(), lines);
        // 찾은 것이 없으면 Enter 를 눌러도 닫히지 않는다.
        if (lines.isEmpty()) { Now.Key(Qt::Key_Return); QVERIFY(Now.Is()); }
        // 지우면 카드로 돌아가고 고른 카드는 그대로다.
        Now.edit_->clear();
        QCOMPARE(Now.board_->Selected(), "ws2");
    }

    void switcherFindsWhileComposing()
    {
        // 조합 중인 글자도 찾는다. '사지'까지 친 상태에서 '사진'이 나와야 한다.
        Opened Now(FiveEntries());
        QInputMethodEvent Composing("사지", {});
        QApplication::sendEvent(Now.edit_, &Composing);
        QVERIFY2(Now.Lines().contains("사진 정리"), qPrintable(Now.Lines().join(", ")));
        QInputMethodEvent Done("", {});
        Done.setCommitString("사진");
        QApplication::sendEvent(Now.edit_, &Done);
        QCOMPARE(Now.edit_->text(), "사진");
        QVERIFY(Now.Lines().contains("사진 정리"));
    }

    void switcherOpensFound()
    {
        {
            Opened Now(FiveEntries());
            QSignalSpy Tab(Now.board_, &CWorkspaceSwitcher::tabRequested);
            Now.Find("db01");
            Now.Key(Qt::Key_Return);
            QCOMPARE(Tab.size(), 1);
            QCOMPARE(Tab[0], (QVariantList{"ws3", "ws3-p2", "ws3-p2-t1"}));
        }
        {
            Opened Now(FiveEntries());
            QSignalSpy Folder(Now.board_, &CWorkspaceSwitcher::folderRequested);
            Now.Find("build");
            Now.Key(Qt::Key_Return);
            QCOMPARE(Folder.size(), 1);
            QCOMPARE(Folder[0][0].toString(), "C:\\Projects\\PhotoNote\\build");
        }
    }

    void switcherUpdates()
    {
        // 떠 있는 동안 진행률이 바뀌어도 고른 것과 찾는 글은 그대로다.
        Opened Now(FiveEntries());
        Now.Key(Qt::Key_Right);
        auto Entries = FiveEntries();
        Entries[0].badgeText_ = "복사 65%";
        Now.board_->SetEntries(Entries);
        QCOMPARE(Now.board_->Selected(), "ws3");
        QVERIFY(Now.board_->findChild<QWidget*>("hc.workspace.card.ws1")->accessibleName().contains("복사 65%"));
        Now.Find("photo");
        Now.Key(Qt::Key_Down);
        const auto* List = Now.board_->findChild<QListView*>("hc.workspace.switcher.list");
        const auto Row = List->currentIndex().row();
        Now.board_->SetEntries(Entries);
        QCOMPARE(List->currentIndex().row(), Row);
        QCOMPARE(Now.edit_->text(), "photo");
        // 고른 워크스페이스가 사라지면 남은 것 가운데서 고른다.
        Now.edit_->clear();
        Entries.removeAt(2);
        Now.board_->SetEntries(Entries);
        QVERIFY(!Now.board_->Selected().isEmpty());
    }

    void badges()
    {
        // 여러 가지가 겹치면 앞에 있는 것 하나다. 관리자는 가장 작은 값을 고르면 된다.
        QVERIFY(Badge::Answer < Badge::Disconnected && Badge::Disconnected < Badge::Unsaved && Badge::Unsaved < Badge::Copy
            && Badge::Copy < Badge::Playing && Badge::Playing < Badge::Terminal && Badge::Terminal < Badge::None);
        auto Entries = FiveEntries();
        const std::pair<Badge, QString> Texts[] = {{Badge::Answer, "응답 필요 1"}, {Badge::Disconnected, "연결 끊김"}, {Badge::Unsaved, "저장 안 함 1"}, {Badge::Playing, "재생 중"}, {Badge::Terminal, "터미널 3개"}};
        for (int At = 0; At < 5; ++At) { Entries[At].badge_ = Texts[At].first; Entries[At].badgeText_ = Texts[At].first == Badge::Disconnected || Texts[At].first == Badge::Playing ? QString() : Texts[At].second; }
        Opened Now(Entries);
        for (int At = 0; At < 5; ++At) {
            const auto Name = Now.board_->findChild<QWidget*>("hc.workspace.card." + Entries[At].id_)->accessibleName();
            QVERIFY2(Name.contains(Texts[At].second) && Name.contains(Entries[At].name_), qPrintable(Name));
        }
        QVERIFY(Shoot(Panel(*Now.board_), "switcher-badges", false));
    }

    void switcherFits_data()
    {
        QTest::addColumn<int>("count");
        QTest::addColumn<QSize>("size");
        QTest::newRow("32 cards") << 32 << QSize(1920, 1000);
        QTest::newRow("small window") << 5 << QSize(800, 500);
        QTest::newRow("tiny window") << 12 << QSize(520, 360);
        QTest::newRow("one") << 1 << QSize(800, 500);
    }
    void switcherFits()
    {
        QFETCH(int, count);
        QFETCH(QSize, size);
        auto Entries = ManyEntries(count);
        Entries[0].name_ = "아주 긴 이름을 가진 워크스페이스라서 카드 안에 다 들어가지 않는 경우";
        Opened Now(Entries, size, "many1");
        const QRect Frame(Now.host_.mapToGlobal(QPoint()), size), Board = Now.board_->PanelRect().translated(Now.board_->pos());
        QVERIFY2(Frame.contains(Board), qPrintable(QStringLiteral("%1x%2 %3x%4").arg(size.width()).arg(size.height()).arg(Board.width()).arg(Board.height())));
        // 끝 카드까지 가면 그 카드가 보이는 곳으로 스크롤한다.
        for (int At = 1; At < count; ++At) Now.Key(Qt::Key_Right);
        QCOMPARE(Now.board_->Selected(), QStringLiteral("many%1").arg(count));
        const auto* Card = Now.board_->findChild<QWidget*>(QStringLiteral("hc.workspace.card.many%1").arg(count));
        QVERIFY(Card->visibleRegion().boundingRect().height() >= qMin(Card->height(), 60));
        QVERIFY(Shoot(Panel(*Now.board_), QStringLiteral("switcher-fit-%1-%2").arg(count).arg(size.width()), false));
    }

    void switcherLosesWindow()
    {
        Opened Now(FiveEntries());
        Window Other({300, 200});
        Other.activateWindow();
        QTRY_VERIFY(!Now.Is());
    }

    void switcherOpensFast()
    {
        // 워크스페이스 10개, 960×500 그림 10장. 첫 화면까지 50 ms 안.
        auto Entries = TenEntries();
        for (int At = 0; At < Entries.size(); ++At) {
            QImage Picture(960, 500, QImage::Format_ARGB32_Premultiplied);
            for (int Y = 0; Y < 500; ++Y) for (int X = 0; X < 960; ++X) Picture.setPixel(X, Y, qRgb((X * 7 + At * 31) & 255, (Y * 5) & 255, (X ^ Y) & 255));
            Entries[At].picture_ = QPixmap::fromImage(Picture);
        }
        Window Host;
        QList<double> Times;
        for (int Round = 0; Round < 9; ++Round) {
            // 그림은 떠날 때마다 새로 찍으므로 앞에서 줄여 둔 것을 쓰지 못한다.
            for (auto& Value : Entries) Value.picture_ = Anew(Value.picture_);
            QElapsedTimer Clock;
            Clock.start();
            auto* Board = new CWorkspaceSwitcher(&Host);
            Board->SetEntries(Entries);
            Board->SetFolders(RecentFolders());
            Board->SetPrevious("ws2");
            Board->Open();
            QImage Target(Board->size() * Board->devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
            Target.setDevicePixelRatio(Board->devicePixelRatioF());
            Target.fill(Qt::transparent);
            Board->render(&Target);
            Times.append(Clock.nsecsElapsed() / 1e6);
            Board->close();
            QCoreApplication::processEvents();
        }
        const auto First = Times.first();
        std::sort(Times.begin(), Times.end());
        qInfo("전환 화면 열기: 처음 %.1f ms, 가운데 값 %.1f ms, 가장 느림 %.1f ms", First, Times[Times.size() / 2], Times.last());
        QVERIFY(Times[Times.size() / 2] <= 50);
    }

    void iconsStaySharp()
    {
        // 그림만 있는 단추는 pixmap() 으로 그린다. 배율만큼 큰 그림을 주지 않으면 늘어나 흐려진다.
        QWidget Host;
        for (const auto Scale : {1.0, 1.5, 2.0}) {
            const auto Mark = WorkspaceIcon("git", &Host).pixmap(QSize(16, 16), Scale);
            QCOMPARE(Mark.size(), QSize(qRound(16 * Scale), qRound(16 * Scale)));
            QCOMPARE(Mark.devicePixelRatio(), Scale);
            const auto Layout = LayoutIcon(hc::workspace::PanelLayout(), {}, &Host).pixmap(QSize(24, 16), Scale);
            QCOMPARE(Layout.size(), QSize(qRound(24 * Scale), qRound(16 * Scale)));
            QCOMPARE(Layout.devicePixelRatio(), Scale);
        }
    }

    // ------------------------------------------------------------ 메뉴 줄

    void barHidesAlone()
    {
        QWidget Host;
        Host.resize(1700, 60);
        CWorkspaceButton Button("test/tab", &Host);
        Host.show();
        Button.SetEntries({FiveEntries()[0]});
        QVERIFY(!Button.isVisible());
        Button.SetEntries(FiveEntries());
        QVERIFY(Button.isVisible());
        QVERIFY(!Button.IsExpanded());
        // 넓을 때만 펼친다.
        Button.SetExpanded(true);
        QVERIFY(Button.IsExpanded());
        Button.SetEntries(WindowEntries());
        auto* Remote = Button.findChild<QWidget*>("hc.workspace.segment.ws3");
        QVERIFY(Remote && Remote->accessibleName().contains("다른 창"));
        Button.SetEntries(FiveEntries());
        QVERIFY(!Button.findChild<QWidget*>("hc.workspace.segment.ws3")->accessibleName().contains("다른 창"));
        Host.resize(1599, 60);
        QVERIFY(!Button.IsExpanded());
        Host.resize(1600, 60);
        QVERIFY(Button.IsExpanded());
        // 메뉴 줄에 자리가 모자라면 단추 하나로, 다시 그림과 개수로 줄고 자리가 나면 돌아온다. 너비는 바꾸기 전에 알 수 있다.
        using Form = CWorkspaceButton::Form;
        for (const auto Value : {Form::Single, Form::Compact}) {
            const int Wanted = Button.WidthOf(Value);
            QVERIFY(Wanted < Button.WidthOf(Value == Form::Single ? Form::Whole : Form::Single));
            Button.ShowAs(Value);
            QVERIFY(!Button.IsExpanded());
            QCOMPARE(Button.sizeHint().width(), Wanted);
            QCOMPARE(Button.WidthOf(Value), Wanted);
        }
        const auto Hint = Button.findChild<QPushButton*>("hc.workspace.button.single")->toolTip();
        QVERIFY2(Hint.contains("파일 관리") && Hint.contains("모두 5개"), qPrintable(Hint));
        Button.ShowAs(Form::Whole);
        QVERIFY(Button.IsExpanded());
        QVERIFY(qAbs(Button.sizeHint().width() - Button.WidthOf(Form::Whole)) <= 5);
        QSignalSpy Switch(&Button, &CWorkspaceButton::switchRequested);
        Button.adjustSize();
        QTest::mouseClick(Button.findChild<QPushButton*>("hc.workspace.segment.ws4"), Qt::LeftButton);
        QCOMPARE(Switch.size(), 1);
        QCOMPARE(Switch[0][0].toString(), "ws4");
        QTest::mouseClick(Button.findChild<QPushButton*>("hc.workspace.segment.ws1"), Qt::LeftButton);
        QCOMPARE(Switch.size(), 1);          // 지금 것을 눌러도 바꾸지 않는다
        Button.SetEntries({FiveEntries()[0]});
        QVERIFY(!Button.isVisible());
    }

    void barMenu()
    {
        QWidget Host;
        Host.resize(1200, 60);
        CWorkspaceButton Button("test/tab", &Host);
        auto Entries = FiveEntries();
        Entries[2].badge_ = Badge::Answer;
        Button.SetEntries(Entries);
        Button.SetPrevious("ws2");
        Host.show();
        auto* Single = Button.findChild<QPushButton*>("hc.workspace.button.single");
        QVERIFY(Single->accessibleName().contains("파일 관리") && Single->accessibleName().contains("서버에서 응답 필요"));
        QSignalSpy Switch(&Button, &CWorkspaceButton::switchRequested), Overview(&Button, &CWorkspaceButton::overviewRequested), Rename(&Button, &CWorkspaceButton::renameRequested);
        const auto Pick = [&](const QString& Text) {
            QTest::mouseClick(Single, Qt::LeftButton);
            auto* Menu = Button.findChild<QMenu*>("hc.workspace.menu");
            bool Found = false;
            for (auto* Item : Menu->actions()) if (Item->text().startsWith(Text)) { Item->trigger(); Found = true; break; }
            Menu->close();
            QTest::qWait(130);
            return Found;
        };
        QVERIFY(Pick("서버"));
        QCOMPARE(Switch.takeFirst()[0].toString(), "ws3");
        QVERIFY(Pick("파일 관리"));
        QCOMPARE(Switch.size(), 0);
        QVERIFY(Pick("바로 전 워크스페이스"));
        QCOMPARE(Switch.takeFirst()[0].toString(), "ws2");
        QVERIFY(Pick("모두 보기"));
        QCOMPARE(Overview.size(), 1);
        QVERIFY(Pick("이름과 아이콘 바꾸기"));
        QCOMPARE(Rename.takeFirst()[0].toString(), "ws1");
    }

    void barTakesTabs()
    {
        QWidget Host;
        Host.resize(1200, 400);
        CWorkspaceButton Button("test/tab", &Host);
        Button.SetEntries(FiveEntries());
        Host.show();
        Button.adjustSize();
        QMimeData Tab, Other;
        Tab.setData("test/tab", "x");
        Other.setText("x");
        const auto Send = [](QWidget* To, auto&& Event) { QApplication::sendEvent(To, &Event); return Event.isAccepted(); };
        const auto Enter = [&](QWidget* To, QPoint At, QMimeData* Data) { return Send(To, QDragEnterEvent(At, Qt::MoveAction | Qt::CopyAction, Data, Qt::LeftButton, Qt::NoModifier)); };
        const auto Move = [&](QWidget* To, QPoint At, QMimeData* Data, Qt::KeyboardModifiers Keys = Qt::NoModifier) { return Send(To, QDragMoveEvent(At, Qt::MoveAction | Qt::CopyAction, Data, Qt::LeftButton, Keys)); };
        QStringList Asked;
        bool Allow = true;
        connect(&Button, &CWorkspaceButton::dropAsked, this, [&](const QString& Id, QObject*, const QString&, bool, bool* Allowed) { Asked.append(Id); *Allowed = Allow; });
        QVERIFY(!Enter(&Button, {20, 16}, &Other));
        QVERIFY(Enter(&Button, {20, 16}, &Tab));
        const auto List = [&] { return Button.findChild<QWidget*>("hc.workspace.dropList"); };
        QTest::qWait(400);
        QVERIFY(!List());
        QTRY_VERIFY_WITH_TIMEOUT(List(), 500);
        QVERIFY(!Move(&Button, {20, 16}, &Tab));          // 단추에는 놓을 수 없다
        // 목록: 그림자 안쪽 5 px 부터 한 줄에 32 px.
        QPointer<QWidget> Board = List();
        const int Left = (Board->width() - 304) / 2, Top = Board->height() - 5 * 32 - 10;
        const auto Row = [&](int At) { return QPoint(Left + 100, (Top > 40 ? Top / 2 : Top / 3) + 5 + At * 32 + 16); };
        QVERIFY(Enter(Board, Row(2), &Tab));
        QVERIFY(Move(Board, Row(2), &Tab));
        QCOMPARE(Asked.last(), "ws3");
        QVERIFY(Shoot(Board->grab().toImage(), "bar-drop", false, "BarSwitch", QRect(997 - Left, 827 - 12, 304 + 2 * Left, 170)));
        Allow = false;
        QSignalSpy Click(&Button, &CWorkspaceButton::switchRequested);
        QSignalSpy Preview(&Button, &CWorkspaceButton::hoverRequested);
        QVERIFY(!Move(Board, Row(1), &Tab, Qt::ControlModifier));
        QTest::qWait(CWorkspaceButton::DragDelay + 100);
        QCOMPARE(Preview.size(), 0);
        QVERIFY(Board);
        Allow = true;
        QVERIFY(Move(Board, Row(1), &Tab));
        Allow = false; // 머무르는 중에 원본을 닫거나 잠갔다.
        QTest::qWait(CWorkspaceButton::DragDelay + 100);
        QCOMPARE(Preview.size(), 0);
        QVERIFY(Board);
        Allow = true;
        QSignalSpy Dropped(&Button, &CWorkspaceButton::tabDropped), Switch(&Button, &CWorkspaceButton::hoverRequested);
        QVERIFY(Move(Board, Row(3), &Tab, Qt::ControlModifier));
        QDropEvent Drop(Row(3), Qt::MoveAction | Qt::CopyAction, &Tab, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(Board, &Drop);
        QCOMPARE(Dropped.size(), 1);
        QCOMPARE(Dropped[0][0].toString(), "ws4");
        QCOMPARE(Dropped[0][2].toBool(), true);
        QCOMPARE(Switch.size(), 0);                       // 놓아도 화면은 그대로다
        QTRY_VERIFY(!Board);
        // 이름 위에서 0.6초 머무르면 그 워크스페이스로 바뀐다.
        QVERIFY(Enter(&Button, {20, 16}, &Tab));
        QTRY_VERIFY_WITH_TIMEOUT(List(), 900);
        Board = List();
        Enter(Board, Row(4), &Tab);
        Move(Board, Row(4), &Tab);
        QElapsedTimer Clock;
        Clock.start();
        QTRY_COMPARE_WITH_TIMEOUT(Switch.size(), 1, 900);
        QVERIFY(Clock.elapsed() >= 500);
        QCOMPARE(Switch[0][0].toString(), "ws5");
        QCOMPARE(Click.size(), 0);
        QTRY_VERIFY(!Board);
        // 단추를 벗어나 목록에도 들어가지 않으면 닫는다.
        QVERIFY(Enter(&Button, {20, 16}, &Tab));
        QTRY_VERIFY_WITH_TIMEOUT(List(), 900);
        QDragLeaveEvent Leave;
        QApplication::sendEvent(&Button, &Leave);
        QTRY_VERIFY_WITH_TIMEOUT(!List(), 900);
    }

    void inputState()
    {
        QWidget Host;
        CInputStateLabel Label(&Host);
        std::optional<fm::ui::InputLanguage> Now = fm::ui::InputLanguage::Hangul;
        Label.SetReader([&] { return Now; });
        Host.show();
        QVERIFY(Label.isVisible());
        QCOMPARE(Label.accessibleName(), "입력 상태: 한글");
        QCOMPARE(Label.focusPolicy(), Qt::NoFocus);
        QCOMPARE(Label.size(), QSize(32, 32));
        Now = fm::ui::InputLanguage::Latin;
        Label.Refresh();
        QCOMPARE(Label.accessibleName(), "입력 상태: 영문");
        Now.reset();                           // 알 수 없으면 마지막 상태를 지킨다
        Label.Refresh();
        QVERIFY(Label.isVisible());
        QCOMPARE(Label.accessibleName(), "입력 상태: 영문");
        Now = fm::ui::InputLanguage::Unknown;   // 한국어 자판이 아니다
        Label.Refresh();
        QVERIFY(!Label.isVisible());
    }

    // ------------------------------------------------------------ 실제 창

    void realKeys()
    {
        if (!Native()) QSKIP("Requires an interactive Windows VM");
        const auto Before = GetKeyboardLayout(0);
        const auto Restore = qScopeGuard([&] { ActivateKeyboardLayout(Before, 0); });
        Window Host(QSize(1280, 800).boundedTo(QGuiApplication::primaryScreen()->availableSize() - QSize(40, 80)));
        Host.move(10, 40);
        CInputStateLabel Label(&Host);
        Label.move(Host.width() - 40, 8);
        QListWidget List(&Host);
        List.addItems({"a", "b"});
        List.setGeometry(0, 48, Host.width(), Host.height() - 48);
        List.show();
        const auto Shell = HWND(Host.winId());
        QVERIFY(ActivateTestWindow(Shell));
        List.setFocus();
        const auto Korean = LoadKeyboardLayoutW(L"00000412", KLF_NOTELLSHELL);
        QVERIFY(Korean && ActivateKeyboardLayout(Korean, 0));
        // 글자를 받지 않는 목록에 있어도 상태가 보인다.
        QTRY_VERIFY(Label.isVisible());
        qInfo() << "목록에 있을 때" << Label.accessibleName();

        QPointer<CWorkspaceSwitcher> Board = new CWorkspaceSwitcher(&Host);
        const auto Open = [&] {
            if (!Board) Board = new CWorkspaceSwitcher(&Host);
            Board->SetEntries(FiveEntries());
            Board->SetFolders(RecentFolders());
            Board->SetPrevious("ws2");
            Board->Open();
            return QTest::qWaitFor([&] { return Board && GetForegroundWindow() == HWND(Board->winId()); }, 2000);
        };
        QVERIFY(Open());
        QTest::qWait(300);
        QVERIFY(Shoot(Host.screen()->grabWindow(0, Host.x(), Host.y(), Host.width(), Host.height()).toImage(), "real-switcher", false));
        // 한/영 키를 누르면 표시가 따라온다.
        const auto Is = [&](const char* Name) { return Label.accessibleName() == QString("입력 상태: ") + Name; };
        if (Is("한글")) QVERIFY(Press({VK_HANGUL}));
        QTRY_VERIFY(Is("영문"));
        QVERIFY(Press({VK_HANGUL}));
        QElapsedTimer Clock;
        Clock.start();
        QTRY_VERIFY(Is("한글"));
        qInfo("한/영 표시가 따라오기까지 %lld ms", Clock.elapsed());
        QVERIFY(Clock.elapsed() < 500);
        // 한글 상태에서도 단축키가 듣는다.
        QVERIFY(Press({VK_CONTROL, VK_SHIFT, VK_OEM_3}));
        QTRY_COMPARE(Board->Selected(), "ws3");
        QVERIFY(Press({VK_LEFT}));
        QTRY_COMPARE(Board->Selected(), "ws2");
        // '사지'까지 조합한 상태에서 '사진 정리'가 보인다.
        for (const WORD Code : {WORD('T'), WORD('K'), WORD('W'), WORD('L')}) { QVERIFY(Press({Code})); QTest::qWait(60); }
        auto* Edit = Board->findChild<QLineEdit*>("hc.workspace.switcher.find");
        QCOMPARE(Edit->text(), "사");
        const auto* Rows = Board->findChild<QListView*>("hc.workspace.switcher.list")->model();
        QTRY_VERIFY(!Rows->match(Rows->index(0, 0), Qt::DisplayRole, "사진 정리").isEmpty());
        QVERIFY(Shoot(Host.screen()->grabWindow(0, Host.x(), Host.y(), Host.width(), Host.height()).toImage(), "real-composing", false));
        QStringList Switched;
        connect(Board, &CWorkspaceSwitcher::switchRequested, &Host, [&](const QString& Id) { Switched.append(Id); });
        QVERIFY(Press({WORD('S')}));
        QTest::qWait(60);
        QVERIFY(Press({VK_RETURN}));
        QTRY_VERIFY(!Board || !Board->isVisible());
        QTest::qWait(200);
        QCOMPARE(Switched, QStringList("ws5"));
        // 닫히면 앞에 있던 곳으로 돌아간다.
        QTRY_COMPARE(GetForegroundWindow(), Shell);
        QCOMPARE(QApplication::focusWidget(), &List);

        // Ctrl+Shift+숫자. 이 자판에서 Shift+3 은 '#'이다.
        QVERIFY(Open());
        Switched.clear();
        connect(Board, &CWorkspaceSwitcher::switchRequested, &Host, [&](const QString& Id) { if (!Switched.contains(Id)) Switched.append(Id); });
        QVERIFY(Press({VK_CONTROL, VK_SHIFT, WORD('3')}));
        QTRY_COMPARE(Switched, QStringList("ws3"));
        QTRY_COMPARE(GetForegroundWindow(), Shell);
        // Esc
        QVERIFY(Open());
        QVERIFY(Press({VK_ESCAPE}));
        QTRY_VERIFY(!Board || !Board->isVisible());
        QTRY_COMPARE(GetForegroundWindow(), Shell);
        // 같은 프로그램의 다른 창
        {
            Window Other({300, 200});
            // 전환 화면은 앞에 있는 창에서만 키를 받는다.
            QVERIFY(ActivateTestWindow(Shell));
            QVERIFY(Open());
            QVERIFY(ActivateTestWindow(HWND(Other.winId())));
            QTRY_VERIFY(!Board || !Board->isVisible());
            QTest::qWait(200);
            QCOMPARE(GetForegroundWindow(), HWND(Other.winId()));
        }
        // 다른 프로그램(작업 표시줄)
        QVERIFY(ActivateTestWindow(Shell));
        QVERIFY(Open());
        const auto Taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
        QVERIFY(Taskbar && ActivateTestWindow(Taskbar));
        QTRY_VERIFY(!Board || !Board->isVisible());
        QTest::qWait(200);
        QVERIFY(GetForegroundWindow() != Shell);
    }

    void realWindowDrag()
    {
        if (!Native()) QSKIP("Requires an interactive Windows VM");
        Window Host({360, 280}), Other({360, 280});
        Host.move(12, 48);
        Other.move(400, 48);
        CWorkspaceButton From("test/tab", &Other), To("test/tab", &Host);
        From.SetEntries(WindowEntries(true));
        To.SetEntries(WindowEntries());
        From.move(20, 20);
        To.move(20, 20);
        From.adjustSize();
        To.adjustSize();
        QVERIFY(ActivateTestWindow(HWND(Other.winId())));
        QTest::qWait(250);
        QSignalSpy Merge(&From, &CWorkspaceButton::mergeAtRequested);
        const auto Start = OnScreen(&From, From.rect().center());
        const auto Target = OnScreen(&To, To.rect().center());
        const auto Release = qScopeGuard([&] { Mouse(Start, MOUSEEVENTF_LEFTUP); });
        for (bool Cancel : {true, false}) {
            QVERIFY(Mouse(Start));
            QTest::qWait(80);
            QVERIFY(Mouse(Start, MOUSEEVENTF_LEFTDOWN));
            QTest::qWait(80);
            QVERIFY(Mouse(Start + QPoint(50, 0)));
            QTRY_VERIFY(From.findChild<QWidget*>("hc.workspace.dragPicture"));
            QVERIFY(Mouse(Target));
            QTRY_VERIFY(Host.findChild<QWidget*>("hc.workspace.dropOutline"));
            QCOMPARE(GetForegroundWindow(), HWND(Other.winId()));
            if (Cancel) {
                QVERIFY(Press({VK_ESCAPE}));
                QTRY_VERIFY(!From.findChild<QWidget*>("hc.workspace.dragPicture"));
                QVERIFY(Mouse(Start));
                QTest::qWait(80);
            }
            QVERIFY(Mouse(Cancel ? Start : Target, MOUSEEVENTF_LEFTUP));
            QTest::qWait(120);
            QCOMPARE(Merge.size(), Cancel ? 0 : 1);
            QVERIFY(!From.findChild<QMenu*>("hc.workspace.menu"));
        }
    }

    void realDrag()
    {
        if (!Native()) QSKIP("Requires an interactive Windows VM");
        Window Host({700, 460});
        Host.move(20, 40);
        DragSource Source(&Host);
        Source.setGeometry(20, 380, 120, 40);
        Source.show();
        CWorkspaceButton Button("test/tab", &Host);
        Button.SetEntries(FiveEntries());
        Button.move(20, 20);
        Button.adjustSize();
        QVERIFY(ActivateTestWindow(HWND(Host.winId())));
        QTest::qWait(300);
        connect(&Button, &CWorkspaceButton::dropAsked, this, [](const QString&, QObject* Source, const QString& Tab, bool, bool* Allowed) {
            *Allowed = Source && Tab == "x";
        });
        QSignalSpy Dropped(&Button, &CWorkspaceButton::tabDropped), Switch(&Button, &CWorkspaceButton::hoverRequested);
        const auto List = [&] { return Button.findChild<QWidget*>("hc.workspace.dropList"); };
        const auto Start = OnScreen(&Source, Source.rect().center()), OnButton = OnScreen(&Button, QPoint(30, 16)), Away = OnScreen(&Host, QPoint(500, 300));
        // 끌기를 시작한 Qt 는 다음 마우스 메시지가 올 때까지 멈춰 있다. 사람의 손처럼 다른 스레드에서 계속 움직인다.
        std::atomic<int> RowX = 0, RowY = 0, Stage = 0, Switched = 0;
        int              At = 3;
        bool             Shot = false;
        QTimer Watch;
        connect(&Watch, &QTimer::timeout, &Host, [&] {
            Switched = int(Switch.size());
            if (auto* Board = List()) {
                const auto Point = OnScreen(Board, QPoint(Board->width() / 2, Board->height() / 2 + (At - 2) * 32));
                RowX = Point.x();
                RowY = Point.y();
                if (Stage == 2 && !Shot) Shot = Shoot(Host.screen()->grabWindow(0, Host.x(), Host.y(), Host.width(), Host.height()).toImage(), "real-drop", false);
            }
        });
        Watch.start(20);
        const auto Run = [&](int Hold, bool Drop) {
            RowX = 0;
            Stage = 0;
            int        WhileDragging = 0;
            const int  Count = Source.count_;
            const auto Sleep = [](int Time) { std::this_thread::sleep_for(std::chrono::milliseconds(Time)); };
            const auto Stay = [&](const QPoint& Point, int Time) { for (int Done = 0; Done < Time; Done += 40) { Mouse(Point + QPoint(Done / 40 % 2, 0)); Sleep(40); } };
            std::thread Hand([&] {
                Mouse(Start);
                Sleep(80);
                Mouse(Start, MOUSEEVENTF_LEFTDOWN);
                Stay(Start + QPoint(24, 0), 200);
                Stay(OnButton, 1000);
                const bool Listed = RowX != 0;
                const auto Row = Listed ? QPoint(RowX, RowY) : Away;
                Stay(Row, 120);
                Stage = 2;
                Stay(Row, Hold);
                WhileDragging = Switched;
                if (!Drop) Stay(Away, 120);
                Mouse(Drop ? Row : Away, MOUSEEVENTF_LEFTUP);
                Stage = Listed ? 3 : 4;
            });
            const bool Done = QTest::qWaitFor([&] { return Stage >= 3 && Source.count_ > Count; }, 8000);
            Hand.join();
            return Done && Stage == 3 ? WhileDragging : -1;
        };
        // 0.6초 뒤에 열린 목록의 이름 위에 놓는다. 화면은 그대로다.
        QCOMPARE(Run(240, true), 0);
        QTRY_COMPARE(Dropped.size(), 1);
        QCOMPARE(Dropped[0][0].toString(), "ws4");
        QCOMPARE(Dropped[0][2].toBool(), false);
        QCOMPARE(Switch.size(), 0);
        QCOMPARE(Source.result_, Qt::MoveAction);
        QVERIFY(Shot);
        QTRY_VERIFY(!List());
        // 이름 위에서 다시 0.6초면 전환한다. 끌던 것은 아직 놓지 않았다.
        At = 4;
        QCOMPARE(Run(900, false), 1);
        QCOMPARE(Switch[0][0].toString(), "ws5");
        QCOMPARE(Dropped.size(), 1);
        QTRY_VERIFY(!List());
    }

    // ------------------------------------------------------------ 새로 만들기 · 이름 바꾸기

    void bookTemplate()
    {
        QTemporaryDir Temporary;
        QVERIFY(Temporary.isValid());
        CreateOptions Options;
        Options.gitAvailable_ = true;
        Options.current_ = FiveEntries().first();
        Options.bookFolders_ = {Temporary.path()};
        CWorkspaceCreateDialog Dialog(Options);
        Dialog.Choose(Template::Books);
        Dialog.show();
        auto* Edit = Dialog.findChild<QLineEdit*>("hc.workspace.create.folder");
        auto* Accept = Dialog.findChild<QPushButton*>("hc.workspace.create.accept");
        auto* Files = Dialog.findChild<QCheckBox*>("hc.workspace.create.bookFiles");
        auto* Resume = Dialog.findChild<QCheckBox*>("hc.workspace.create.resume");
        QCOMPARE(Dialog.Result().name_, "서적");
        QCOMPARE(Dialog.Result().icon_, "book");
        QCOMPARE(Dialog.Result().bookFolders_, Options.bookFolders_);
        QVERIFY(Resume->isChecked() && !Files->isChecked());
        Files->click();
        Resume->click();
        for (const auto& Bad : QStringList{"relative", Temporary.filePath("absent")}) {
            Edit->setText(Bad);
            Accept->click();
            QTRY_VERIFY(Accept->isEnabled());
            QVERIFY(Dialog.isVisible());
            QVERIFY(Edit->hasFocus());
            auto* Hint = Dialog.findChild<QLabel*>("hc.workspace.create.hint");
            QVERIFY(Hint && Hint->text().contains(Bad == "relative" ? "전체 경로" : "찾을 수 없습니다"));
        }
        Edit->setText(Temporary.path() + "; " + Temporary.path() + "/.");
        Dialog.Choose(Template::Git);
        Dialog.Choose(Template::Books);
        QCOMPARE(Dialog.Result().bookFolders_, Options.bookFolders_);
        QVERIFY(!Dialog.Result().resumeLast_ && Dialog.Result().withFiles_);
        Accept->click();
        QTRY_COMPARE(Dialog.result(), int(QDialog::Accepted));
        CWorkspaceSettingsPage Page;
        Page.Add(Dialog.Result());
        const auto& Item = Page.Workspaces().last();
        QCOMPARE(Item.panels_.size(), 2);
        QCOMPARE(Item.panels_[0].tabs_, 2);
        QCOMPARE(Item.panels_[1].tabs_, 1);
        QCOMPARE(Item.layout_.Root().ratio_, (QList<double>{.57, .43}));

        CWorkspaceCreateDialog Empty(Options);
        Empty.Choose(Template::Books);
        Empty.findChild<QLineEdit*>("hc.workspace.create.folder")->clear();
        Empty.findChild<QPushButton*>("hc.workspace.create.accept")->click();
        QCOMPARE(Empty.result(), int(QDialog::Accepted));
        QVERIFY(Empty.Result().bookFolders_.isEmpty());
        QVERIFY(!Empty.Result().withFiles_);
        QVERIFY(IconNames().contains("book"));
        QCOMPARE(IconTitle("book"), "책");
        QCOMPARE(MarkOf("unknown-next-version"), Mark::Folder);
        CIconButton Picker;
        Picker.SetIcon("future");
        QCOMPARE(Picker.Icon(), "folder");
        Picker.SetIcon("book");
        QCOMPARE(Picker.Icon(), "book");
    }

    void bookWindowLooks_data() { switcherLooks_data(); }
    void bookWindowLooks()
    {
        QFETCH(bool, dark);
        UseTheme(dark);
        auto Entries = WindowEntries();
        auto& Remote = Entries[2];
        Remote = MakeEntry(3, "서적", "book", Preset::SideBySide, {}, {{"책장"}, {"책 정보", "달빛 식당 3권", "골목 끝 책방"}});
        Remote.otherWindow_ = Remote.opened_ = Remote.detached_ = true;
        Remote.bookSummary_ = "달빛 식당 3권 36쪽 · 연 책 2권";
        Remote.badge_ = Badge::Unsaved;
        Remote.badgeText_ = "저장 안 함 1";
        for (int Width : {1152, 840}) {
            Opened Now(Entries, {Width, 698}, Remote.id_);
            QTest::qWait(100);
            auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card." + Remote.id_);
            QVERIFY(Card && Card->isVisible());
            for (const auto& Text : {OtherText(), Remote.bookSummary_, Remote.badgeText_})
                QVERIFY2(Card->accessibleName().contains(Text), qPrintable(Card->accessibleName()));
            QVERIFY(Shoot(Panel(*Now.board_), QString("books-switch-%1").arg(Width), dark));
            QSignalSpy BadgeHit(Now.board_, &CWorkspaceSwitcher::badgeRequested);
            QTest::mouseClick(Card, Qt::LeftButton, {}, Card->rect().bottomRight() - QPoint(24, 16));
            QCOMPARE(BadgeHit.size(), 1);
            QCOMPARE(BadgeHit.first().first().toString(), Remote.id_);
        }
        CreateOptions Options;
        Options.gitAvailable_ = true;
        Options.connections_ = {{"conn1", "web01", "server"}};
        Options.current_ = Entries.first();
        Options.bookFolders_ = {"D:/만화", "D:/책"};
        CWorkspaceCreateDialog Dialog(Options);
        Dialog.Choose(Template::Books);
        Dialog.show();
        QTest::qWait(100);
        auto* Card = Dialog.findChild<QAbstractButton*>(QString("hc.workspace.create.card.%1").arg(int(Template::Books)));
        QVERIFY(Card && Card->isVisible() && Card->isChecked());
        QVERIFY(Dialog.rect().contains(QRect(Card->mapTo(&Dialog, QPoint()), Card->size())));
        QVERIFY(Shoot(Dialog.grab().toImage(), "books-create", dark));
        const int Available = Dialog.screen()->availableGeometry().height();
        qInfo() << "books creation height, screen" << Dialog.height() << Available;
        if (Available >= 680) QVERIFY(Dialog.height() <= Available);
        Dialog.hide();
        QScrollArea Scroll;
        Scroll.setWidgetResizable(true);
        auto* Page = new CWorkspaceSettingsPage(&Scroll);
        Scroll.setWidget(Page);
        Page->SetWorkspaces(Setups());
        Page->Load({});
        Page->Add(Dialog.Result());
        Scroll.show();
        auto* Windows = Page->findChild<QWidget*>("hc.settings.workspace.windows");
        auto* List = Page->findChild<QListWidget*>("hc.settings.workspace.list");
        QVERIFY(Windows && List && Windows->isVisible());
        QCOMPARE(List->currentRow(), List->count() - 1);
        for (int Width : {1190, 924, 741}) {
            Scroll.resize(Width + Scroll.width() - Scroll.viewport()->width(), 550);
            QTest::qWait(150);
            qInfo() << "books viewport, minimum, windows, overflow" << Scroll.viewport()->width()
                    << Page->minimumSizeHint().width() << Windows->geometry() << Scroll.horizontalScrollBar()->maximum();
            QVERIFY(Shoot(Page->grab().toImage(), QString("books-settings-%1").arg(Width), dark));
            QCOMPARE(Scroll.horizontalScrollBar()->maximum(), 0);
        }
    }

    void bookSwitcher()
    {
        BookSummary Books;
        Books.Add({{"system", BookSystem(true, false)}}, true, true);
        QVERIFY(Books.Text().isEmpty());
        Books.Add({{"hc.book.volumeId", "a"}, {"hc.book.title", "골목 끝 책방"}}, false, false);
        QCOMPARE(Books.Text(), "골목 끝 책방 · 연 책 1권");
        Books.Add({{"hc.book.volumeId", "b"}, {"hc.book.title", "달빛 식당 3권"}, {"hc.book.page", 35}}, true, false);
        QCOMPARE(Books.Text(), "달빛 식당 3권 36쪽 · 연 책 2권");
        auto Entries = FiveEntries();
        for (auto& Item : Entries) {
            Item.badge_ = Badge::None;
            Item.badgeText_.clear();
            Item.current_ = false;
        }
        Entries.last() = MakeEntry(5, "서적", "book", Preset::SideBySide, {}, {{"책장"}, {"책 정보", "달빛 식당 3권", "골목 끝 책방"}});
        Entries.last().bookSummary_ = Books.Text();
        Entries.last().current_ = true;
        const auto Dir = qEnvironmentVariable("HC_BOOK_FULL");
        const auto Assets = qEnvironmentVariable("HC_BOOK_ASSETS");
        const bool Dark = qEnvironmentVariableIsSet("HC_BOOK_DARK");
        UseTheme(Dark);
        if (!Dir.isEmpty()) {
            const QStringList Names{"file", "git", "srv", "doc", "books"};
            for (int I = 0; I < 5; ++I) {
                Entries[I].picture_ = QPixmap(QDir(Assets).filePath("t-" + Names[I] + ".png"));
                QVERIFY(!Entries[I].picture_.isNull());
            }
            CreateOptions Options;
            Options.gitAvailable_ = true;
            Options.connections_ = {{"conn1", "web01", "server"}};
            Options.nextNumber_ = 5;
            Options.current_ = Entries.first();
            Options.bookFolders_ = {"D:/만화", "D:/책", "//NAS/Comics"};
            CWorkspaceCreateDialog Dialog(Options);
            Dialog.Choose(Template::Books);
            Dialog.show();
            Dialog.findChild<QLineEdit*>("hc.workspace.create.name")->setFocus();
            QTest::qWait(100);
            const auto Scale = Dialog.devicePixelRatioF();
            const QSize Board(968, 824);
            QPixmap Result(Board * Scale);
            Result.setDevicePixelRatio(Scale);
            Result.fill(Dialog.palette().window().color());
            QPainter P(&Result);
            const auto Corner = (QRect({}, Board).center() - Dialog.rect().center());
            QVERIFY(Corner.x() >= 0 && Corner.y() >= 0);
            P.drawPixmap(Corner, Dialog.grab());
            P.end();
            QVERIFY(Result.save(QDir(Dir).filePath("NewWs.png")));
        }
        Opened Now(Entries, {1920, 1000}, "ws5");
        QTest::qWait(100);
        QVERIFY(Now.Is());
        auto* Card = Now.board_->findChild<QWidget*>("hc.workspace.card.ws5");
        QVERIFY(Card && Card->accessibleName().contains(Books.Text()));
        if (!Dir.isEmpty()) {
            auto Picture = Now.host_.grab();
            QPainter P(&Picture);
            const QPixmap Back(qEnvironmentVariable("HC_BOOK_BACKGROUND"));
            if (!Back.isNull()) P.drawPixmap(Now.host_.rect(), Back);
            P.drawPixmap(Now.board_->mapToGlobal(QPoint{}) - Now.host_.mapToGlobal(QPoint{}), Now.board_->grab());
            P.end();
            QVERIFY(Picture.save(QDir(Dir).filePath("Switcher.png")));
        }
        for (const auto& Title : QStringList{"책장", "책 정보"}) {
            Now.Find(Title);
            QTRY_VERIFY(Now.Lines().contains(Title));
        }
    }

    void createTemplates()
    {
        CreateOptions Options;
        Options.nextNumber_ = 6;
        Options.homeFolder_ = "C:/Users/DevTester";
        Options.usedNames_ = {"파일 관리", "문서"};
        Options.connections_ = {{"conn1", "web01", "server"}};
        {
            // Git 과 지금 것은 넘겨주지 않으면 보이지 않는다.
            CWorkspaceCreateDialog Dialog(Options);
            QVERIFY(!Dialog.findChild<QWidget*>("hc.workspace.create.card.1"));
            QVERIFY(!Dialog.findChild<QWidget*>("hc.workspace.create.card.5"));
        }
        {
            // 셸을 열 연결이 없으면 터미널 틀은 고를 수 있어도 만들 수 없다.
            auto None = Options;
            None.connections_.clear();
            CWorkspaceCreateDialog Dialog(None);
            auto* Accept = Dialog.findChild<QPushButton*>("hc.workspace.create.accept");
            QVERIFY(Accept->isEnabled());
            Dialog.Choose(Template::Terminal);
            QCOMPARE(Dialog.Result().kind_, Template::Terminal);
            QVERIFY(!Accept->isEnabled());
            QVERIFY(!Dialog.findChild<QComboBox*>("hc.workspace.create.connection")->isEnabled());
            Dialog.Choose(Template::Document);
            QVERIFY(Accept->isEnabled());
        }
        Options.gitAvailable_ = true;
        Options.recentRepositories_ = {"C:/Projects/PhotoNote", "D:/Work/tool"};
        Options.current_ = FiveEntries()[0];
        CWorkspaceCreateDialog Dialog(Options);
        Dialog.show();
        const auto Size = Dialog.size();
        auto* Name = Dialog.findChild<QLineEdit*>("hc.workspace.create.name");
        auto* Folder = Dialog.findChild<QLineEdit*>("hc.workspace.create.folder");
        auto* Accept = Dialog.findChild<QPushButton*>("hc.workspace.create.accept");
        QCOMPARE(Name->text(), "파일 관리 2");          // 같은 이름이 있으면 번호를 붙인다
        QCOMPARE(Dialog.Result().folder_, "C:/Users/DevTester");
        Dialog.Choose(Template::Git);
        QCOMPARE(Dialog.size(), Size);                  // 틀이 바뀌어도 창은 흔들리지 않는다
        QCOMPARE(Name->text(), "PhotoNote");
        QCOMPARE(Dialog.Result().icon_, "git");
        QVERIFY(Dialog.Result().withFiles_);
        Folder->setText("D:\\Work\\tool");
        QCOMPARE(Name->text(), "tool");
        QCOMPARE(Dialog.Result().folder_, "D:/Work/tool");
        Folder->clear();
        QVERIFY(!Accept->isEnabled());
        Folder->setText("D:\\Work\\tool");
        Dialog.Choose(Template::Terminal);
        QCOMPARE(Dialog.findChild<QComboBox*>("hc.workspace.create.connection")->count(), 1);
        QCOMPARE(Name->text(), "web01");
        QCOMPARE(Dialog.Result().connection_, "conn1");
        QVERIFY(Dialog.Result().folder_.isEmpty());
        QTest::keyClicks(Name, "!");
        Dialog.Choose(Template::Git);
        QCOMPARE(Name->text(), "web01!");               // 직접 고친 이름은 지킨다
        QCOMPARE(Folder->text(), "D:\\Work\\tool");     // 틀을 오가도 적은 폴더가 남는다
        Name->clear();
        QVERIFY(!Accept->isEnabled());
        Dialog.Choose(Template::Duplicate);
        QCOMPARE(Name->text(), "파일 관리 2");
        QCOMPARE(Dialog.Result().source_, "ws1");
        QCOMPARE(Dialog.size(), Size);
        QTest::mouseClick(Accept, Qt::LeftButton);
        QCOMPARE(Dialog.result(), int(QDialog::Accepted));
    }

    void createKeys()
    {
        // 저장한 연결이 없어 터미널을 만들 수 없는 PC. 그래도 모든 카드를 보이는 차례로 지난다.
        CreateOptions Options;
        Options.gitAvailable_ = true;
        Options.nextNumber_ = 2;
        Options.homeFolder_ = "C:/Users/DevTester";
        Options.usedNames_ = {"파일 관리"};
        Options.recentFolders_ = {"C:/Projects"};
        Options.recentRepositories_ = {"C:/Projects/PhotoNote"};
        Options.current_ = FiveEntries()[0];
        CWorkspaceCreateDialog Dialog(Options);
        Dialog.show();
        QVERIFY(QTest::qWaitForWindowActive(&Dialog));
        const auto Card = [&] { return Dialog.focusWidget() ? Dialog.focusWidget()->objectName().section("card.", 1) : QString(); };
        const auto Press = [&](int Key) {
            QTest::keyClick(Dialog.focusWidget(), Qt::Key(Key));
            // 포커스와 고른 틀은 늘 같은 카드다.
            return Card() == QString::number(int(Dialog.Result().kind_)) ? Card() : QStringLiteral("어긋남");
        };
        QCOMPARE(Card(), "0");                          // 열자마자 고른 카드에 있다
        for (const auto* Next : {"1", "2", "3", "6", "4", "5", "5"}) QCOMPARE(Press(Qt::Key_Right), Next);
        for (const auto* Next : {"4", "6", "3", "2", "1", "0", "0"}) QCOMPARE(Press(Qt::Key_Left), Next);
        QCOMPARE(Press(Qt::Key_Up), "0");
        QCOMPARE(Press(Qt::Key_Down), "3");
        QCOMPARE(Press(Qt::Key_Down), "5");
        QCOMPARE(Press(Qt::Key_End), "5");
        QCOMPARE(Press(Qt::Key_Up), "3");
        QCOMPARE(Press(Qt::Key_Home), "0");
        // Tab 은 카드 묶음에 한 번만 머물고, 만들고 열기 · 취소 다음에 카드로 돌아온다. 제목 줄 단추에는 가지 않는다.
        const auto Stops = [&](int Key) {
            QStringList Names;
            auto* From = Dialog.focusWidget();
            for (int At = 0; At < 20; ++At) {
                QTest::keyClick(Dialog.focusWidget(), Qt::Key(Key), Key == Qt::Key_Backtab ? Qt::ShiftModifier : Qt::NoModifier);
                auto* Now = Dialog.focusWidget();
                if (Now == From) break;
                const auto* Button = qobject_cast<QPushButton*>(Now);
                Names.append(Now->objectName().isEmpty() && Button ? Button->text() : Now->objectName().section('.', -1));
            }
            return Names;
        };
        const QStringList Forward{"name", "icon", "folder", "recent", "browse", "accept", "취소(&C)"};
        QCOMPARE(Stops(Qt::Key_Tab), Forward);
        QCOMPARE(Stops(Qt::Key_Backtab), QStringList(Forward.rbegin(), Forward.rend()));
        QCOMPARE(Press(Qt::Key_Right), "1");
        QCOMPARE(Stops(Qt::Key_Tab), (QStringList{"name", "icon", "folder", "recent", "browse", "withFiles", "accept", "취소(&C)"}));
        // 만들 수 없는 틀에서는 Enter 를 눌러도 아무 일이 없고, 다른 틀에서는 바로 만든다.
        QCOMPARE(Press(Qt::Key_Right), "2");
        QVERIFY(Shoot(Dialog.grab().toImage(), "create-unreachable", false));
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Return);
        QVERIFY(Dialog.isVisible());
        QCOMPARE(Press(Qt::Key_Right), "3");
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Return);
        QCOMPARE(Dialog.result(), int(QDialog::Accepted));
        QCOMPARE(Dialog.Result().kind_, Template::Document);
    }

    void renameDialog()
    {
        CWorkspaceRenameDialog Dialog(FiveEntries()[4]);
        Dialog.show();
        auto* Name = Dialog.findChild<QLineEdit*>("hc.workspace.rename.name");
        QCOMPARE(Name->selectedText(), "사진 정리");
        Commit(Name, "  앨범 ");
        QCOMPARE(Dialog.Name(), "앨범");
        QCOMPARE(Dialog.Icon(), "picture");
        QTest::keyClick(Name, Qt::Key_Return);
        QCOMPARE(Dialog.result(), int(QDialog::Accepted));
    }

    // ------------------------------------------------------------ 확인 창 · 되돌리기

    void confirmDialogs()
    {
        const auto Server = FiveEntries()[2];
        using Kind = RunningItem::Kind;
        const auto Title = [&](const QList<RunningItem>& Items) { CWorkspaceDeleteDialog Dialog(Server, Items); return Dialog.findChild<QPushButton*>("hc.workspace.delete.accept")->text(); };
        QCOMPARE(Title({{Kind::Shell}}), "셸을 끝내고 삭제(&D)");
        QCOMPARE(Title({{Kind::Copy}}), "복사를 중단하고 삭제(&D)");
        QCOMPARE(Title({{Kind::Shell}, {Kind::Copy}}), "중단하고 삭제(&D)");
        CWorkspaceDeleteDialog Delete(Server, {{Kind::Shell, "ws3", "terminal", "web01", "셸 1개"}});
        QCOMPARE(Delete.windowTitle(), "‘서버’를 삭제할까요?");
        // Enter 로 바로 지워지지 않는다.
        Delete.show();
        QTest::keyClick(&Delete, Qt::Key_Return);
        QCOMPARE(Delete.result(), int(QDialog::Rejected));
        auto Named = Server;
        Named.name_ = "사진";
        CWorkspaceDeleteDialog Other(Named, {});
        QCOMPARE(Other.windowTitle(), "‘사진’을 삭제할까요?");

        QList<RunningItem> Items;
        for (int At = 1; At <= 12; ++At) Items.append({At % 2 ? Kind::Shell : Kind::Copy, QStringLiteral("w%1").arg(At), "terminal", QStringLiteral("아주 긴 이름의 워크스페이스 %1 ").arg(At).repeated(4), "셸 1개 실행 중"});
        CQuitDialog Quit(Items);
        Quit.show();
        QVERIFY(Quit.height() < 640);
        QVERIFY(Shoot(Quit.grab().toImage(), "quit-many", false));
        QCOMPARE(Quit.findChild<QPushButton*>("hc.quit.show.9")->text(), "보기(&9)");
        QCOMPARE(Quit.findChild<QPushButton*>("hc.quit.show.10")->text(), "보기");
        QSignalSpy Show(&Quit, &CQuitDialog::showRequested);
        Quit.findChild<QPushButton*>("hc.quit.show.2")->click();
        QCOMPARE(Show.size(), 1);
        QCOMPARE(Show[0][0].toString(), "w2");
        QVERIFY(!Quit.isVisible());
        QCOMPARE(Quit.result(), int(QDialog::Rejected));

        // 보관할 수 없는 문서는 같은 창에 줄로 적고, 고친 내용이 사라지는 쪽이 Enter 로 눌리지 않는다.
        const RunningItem Text{Kind::Document, "w1", "document", "문서", "계획.md · 고친 내용을 보관할 수 없음"};
        CQuitDialog Lost({Text, {Kind::Document, "w2", "document", "서버", "설정.md · 고친 내용을 보관할 수 없음"}});
        Lost.show();
        QVERIFY(Shoot(Lost.grab().toImage(), "quit-documents", false));
        QCOMPARE(Lost.windowTitle(), "저장하지 않은 내용이 있습니다");
        QCOMPARE(Lost.findChild<QPushButton*>("hc.quit.accept")->text(), "저장하지 않고 끝내기(&O)");
        QTest::keyClick(&Lost, Qt::Key_Return);
        QCOMPARE(Lost.result(), int(QDialog::Rejected));
        CQuitDialog Both({Text, Items[0]});
        Both.show();
        QVERIFY(Shoot(Both.grab().toImage(), "quit-documents-shell", false));
        QCOMPARE(Both.windowTitle(), "끝나지 않은 일이 있습니다");
        QCOMPARE(Both.findChild<QPushButton*>("hc.quit.accept")->text(), "중단하고 끝내기(&O)");
        QVERIFY(!Both.findChild<QPushButton*>("hc.quit.accept")->isDefault());
    }

    void undoLine()
    {
        QWidget Host;
        Host.resize(600, 40);
        const auto Screen = Host.screen()->availableGeometry();
        Host.move(Screen.left() + 40, QCursor::pos().y() < Screen.center().y() ? Screen.bottom() - 110 : Screen.top() + 80);
        CUndoLine Line(&Host);
        Line.setGeometry(8, 8, 560, 24);
        Host.show();
        QCOMPARE(CUndoLine::Keep, 10000);
        QSignalSpy Undo(&Line, &CUndoLine::undoRequested), Expired(&Line, &CUndoLine::expired);
        QTimer Deadline;
        Deadline.setSingleShot(true);
        Deadline.setTimerType(Qt::PreciseTimer);
        connect(&Deadline, &QTimer::timeout, &Line, &CUndoLine::Finish);
        connect(&Line, &CUndoLine::undoRequested, &Deadline, [&] {
            Line.Withdraw();
            Deadline.stop();
        });
        const auto Show = [&](const QString& Token, const QString& Label, int Milliseconds) {
            Deadline.start(Milliseconds);
            Line.Present(Token, Label, false, &Deadline);
        };
        Show("a", "‘서버’ 워크스페이스를 삭제했습니다.", 200);
        QVERIFY(Line.isVisible() && Line.IsWaiting());
        QVERIFY(Shoot(Host.grab().toImage(), "undo", false));
        Line.findChild<QPushButton*>("hc.workspace.undo.button")->click();
        QCOMPARE(Undo.size(), 1);
        QVERIFY(!Line.isVisible());
        QTest::qWait(300);
        QCOMPARE(Expired.size(), 0);
        Show("b", "둘째", 100);
        auto* Button = Line.findChild<QPushButton*>("hc.workspace.undo.button");
        QVERIFY(Button);
        // 오프스크린의 초기 커서가 줄 안에 놓인다. 자동 만료를 살필 때에는 줄 밖으로 옮긴다.
        Host.setFocusPolicy(Qt::StrongFocus);
        Host.setFocus();
        QEvent Leave(QEvent::Leave);
        QApplication::sendEvent(&Line, &Leave);
        QVERIFY(!Line.underMouse());
        QVERIFY(!Button->hasFocus());
        QTRY_COMPARE_WITH_TIMEOUT(Expired.size(), 1, 1000);
        QCOMPARE(Expired[0][0].toString(), "b");
        // 새 알림을 보일 때 앞의 알림은 사라져도 앱이 가진 시한은 남아 있다.
        QTimer Earlier;
        Earlier.setSingleShot(true);
        Earlier.start(5000);
        Line.Present("c", "셋째", false, &Earlier);
        Show("d", "넷째", 5000);
        QVERIFY(Earlier.isActive() && Line.Shows("d"));
        QCOMPARE(Expired.size(), 1);
        // 초점을 둔 동안은 멈추고 돌려주면 남은 시간만큼만 기다린다.
        Line.Finish();
        Show("focus", "초점", 150);
        Button->setFocus();
        QTRY_VERIFY(Button->hasFocus());
        QTest::qWait(300);
        QVERIFY(Line.IsWaiting());
        Host.setFocus();
        QTRY_COMPARE_WITH_TIMEOUT(Expired.last()[0].toString(), "focus", 1000);
        // 마우스를 올린 동안에는 끝나지 않는다.
        Line.Finish();
        Show("e", "다섯째", 150);
        QEnterEvent Enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QApplication::sendEvent(&Line, &Enter);
        QTest::qWait(300);
        QVERIFY(Line.IsWaiting());
        Line.Finish();
        QCOMPARE(Expired.last()[0].toString(), "e");
    }

    // ------------------------------------------------------------ 설정

    void settingsCommon()
    {
        CWorkspaceSettingsPage Page;
        QSignalSpy Edited(&Page, &CWorkspaceSettingsPage::edited);
        const auto Uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto Items = Setups();
        Items[2].id_ = Uuid;
        QJsonObject General{{"other", 1}, {"workspaces", QJsonObject{{"version", 1}, {"menu", "expanded"}, {"pictures", false}, {"startup", Uuid}, {"lastTab", "newTab"}, {"sleepMinutes", 0}, {"draftDays", -1}, {"later", "keep"}}}};
        // 어느 쪽을 먼저 넣어도 값이 남는다.
        Page.Load(General);
        Page.SetWorkspaces(Items);
        QCOMPARE(Edited.size(), 0);
        auto Saved = QJsonObject{{"other", 1}, {"workspaces", QJsonObject{{"version", 1}, {"later", "keep"}}}};
        Page.Store(Saved);
        hc::workspace::WriteSettings(General, hc::workspace::ReadSettings(General));
        QCOMPARE(Saved, General);
        Page.findChild<QComboBox*>("hc.settings.workspace.menu")->setCurrentIndex(0);
        QCOMPARE(Edited.size(), 1);
        QVERIFY(!Page.IsChanged());
        Page.Store(Saved);
        QCOMPARE(Saved["workspaces"].toObject()["menu"].toString(), "button");
        // 다른 버전의 값은 건드리지 않는다.
        const QJsonObject Later{{"workspaces", QJsonObject{{"version", 2}, {"menu", "future"}}}};
        Page.Load(Later);
        auto Same = Later;
        Page.Store(Same);
        QCOMPARE(Same, Later);
        QVERIFY(!Page.findChild<QComboBox*>("hc.settings.workspace.menu")->isEnabled());
        QVERIFY(Page.findChild<QListWidget*>("hc.settings.workspace.list")->isEnabled());
        QSignalSpy Clear(&Page, &CWorkspaceSettingsPage::draftsClearRequested);
        Page.Load({});
        QVERIFY(!Page.findChild<QPushButton*>("hc.settings.workspace.clearDrafts")->isEnabled());
        Page.SetDraftCount(3);
        Page.findChild<QPushButton*>("hc.settings.workspace.clearDrafts")->click();
        QCOMPARE(Clear.size(), 1);
    }

    void directionParticle()
    {
        // 옮길 곳의 조사. ㄹ 받침과 1 · 7 · 8 은 '로'이고, 닫는 괄호는 읽지 않는다.
        const std::pair<const char*, const char*> Cases[] = {{"문서", "로"}, {"작업실", "로"}, {"그림", "으로"}, {"자료 1", "로"}, {"자료 2", "로"}, {"자료 3", "으로"},
            {"자료 6", "으로"}, {"자료 7", "로"}, {"자료 8", "로"}, {"자료(파일)", "로"}, {"자료(그림)", "으로"}, {"묶음.zip", "으로"}, {"목록.xml", "로"}, {"!!", "(으)로"}};
        for (const auto& [Word, Particle] : Cases) QVERIFY2(hc::ui::DirectionParticle(QString::fromUtf8(Word)) == QString::fromUtf8(Particle), Word);
    }

    void settingsEdits()
    {
        // 설정 창처럼 스크롤 영역에 넣는다. 패널이 여섯이면 화면이 길어진다.
        QScrollArea Scroll;
        Scroll.setFrameShape(QFrame::NoFrame);
        Scroll.setWidgetResizable(true);
        Scroll.resize(1012, 700);
        auto& Page = *new CWorkspaceSettingsPage;
        Scroll.setWidget(&Page);
        Page.SetWorkspaces(Setups(), "ws5");
        Scroll.show();
        QSignalSpy Applied(&Page, &CWorkspaceSettingsPage::workspacesApplied);
        Page.Apply();
        QCOMPARE(Applied.size(), 0);                    // 고친 것이 없으면 알리지 않는다
        auto* List = Page.findChild<QListWidget*>("hc.settings.workspace.list");
        auto* Panels = Page.findChild<QListWidget*>("hc.settings.workspace.panels");
        auto* Name = Page.findChild<QLineEdit*>("hc.settings.workspace.name");
        QCOMPARE(List->currentRow(), 4);
        // 순서: Alt+위로 옮기면 번호도 바뀐다.
        QTest::keyClick(List, Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(Page.Workspaces()[3].id_, "ws5");
        QCOMPARE(Name->text(), "사진 정리");
        QVERIFY(Page.IsChanged());
        QCOMPARE(Applied.size(), 0);
        // 이름
        Name->selectAll();
        Commit(Name, "앨범");
        QCOMPARE(Page.Workspaces()[3].name_, "앨범");
        QCOMPARE(List->item(3)->text(), "앨범");
        Name->clear();
        QTest::keyClick(Name, Qt::Key_Return);
        QCOMPARE(Name->text(), "앨범");
        // 패널: 이름, 대상, 나누기, 닫기
        Panels->setCurrentRow(1);
        Page.findChild<QCheckBox*>("hc.settings.workspace.target")->click();
        QCOMPARE(Page.Workspaces()[3].target_, "ws5-p2");
        Page.findChild<QPushButton*>("hc.settings.workspace.renamePanel")->click();
        auto* Edit = Panels->findChild<QLineEdit*>("hc.settings.workspace.panelName");
        QVERIFY(Edit);
        QCOMPARE(Edit->text(), "고른 사진");
        Edit->clear();
        QTest::keyClick(Edit, Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(Page.Workspaces()[3].panels_[1].name_, "");
        QCOMPARE(Panels->item(1)->text(), "오른쪽 위 패널");       // 비우면 자리 이름
        QVERIFY(Page.Split(hc::workspace::Edge::Bottom));
        QCOMPARE(Panels->count(), 4);
        QCOMPARE(Panels->currentRow(), 2);
        QVERIFY(Page.Workspaces()[3].panels_[2].isNew_);
        QVERIFY(Page.ClosePanel());                    // 방금 만든 것은 흔적이 남지 않는다
        QVERIFY(Page.Workspaces()[3].closed_.isEmpty());
        QCOMPARE(Panels->count(), 3);
        // 탭이 여럿인 패널을 닫으면 묻는다.
        int Asked = 0;
        auto Answer = CWorkspaceSettingsPage::CloseAnswer::Cancel;
        Page.SetCloseQuestion([&](const QString& Workspace, const QString&, int Tabs, const QString&) { ++Asked; if (Workspace != "앨범" || Tabs != 2) Asked = -99; return Answer; });
        Panels->setCurrentRow(2);
        QVERIFY(!Page.ClosePanel());
        QCOMPARE(Asked, 1);
        Answer = CWorkspaceSettingsPage::CloseAnswer::Move;
        QVERIFY(Page.ClosePanel());
        QCOMPARE(Page.Workspaces()[3].closed_.size(), 1);
        QCOMPARE(Page.Workspaces()[3].closed_[0].id_, "ws5-p3");
        QCOMPARE(Page.Workspaces()[3].closed_[0].into_, "ws5-p2");
        QCOMPARE(Page.Workspaces()[3].panels_[1].tabs_, 4);
        // 배치를 줄이면 탭은 남는 패널에 모이고 대상이 사라진다.
        // 모은 탭이 한도를 넘으면 바꾸지 않고 까닭을 알린다.
        {
            const auto Before = Page.Workspaces();
            auto Many = Before;
            Many[3].panels_[0].tabs_ = 63;
            Page.SetWorkspaces(Many, Many[3].id_);
            QStringList Told;
            Page.SetNotice([&](const QString& Text) { Told.append(Text); });
            Page.SetPreset(Preset::One);
            QCOMPARE(Told.size(), 1);
            QVERIFY(Told[0].contains("67"));
            QCOMPARE(Page.Workspaces()[3].panels_.size(), 2);
            QVERIFY(Page.Workspaces()[3].layout_ == Many[3].layout_);
            Panels->setCurrentRow(1);
            QVERIFY(!Page.ClosePanel());
            QCOMPARE(Told.size(), 2);
            Page.SetNotice({});
            Page.SetWorkspaces(Before, Before[3].id_);
        }
        Page.SetPreset(Preset::One);
        const auto Item = Page.Workspaces()[3];
        QCOMPARE(Item.panels_.size(), 1);
        QCOMPARE(Item.panels_[0].tabs_, 6);
        QVERIFY(Item.target_.isEmpty());
        QCOMPARE(Item.closed_.size(), 2);
        QVERIFY(!Page.findChild<QPushButton*>("hc.settings.workspace.closePanel")->isEnabled());
        Page.SetPreset(Preset::Four);
        for (int At = 0; At < 2; ++At) QVERIFY(Page.Split(hc::workspace::Edge::Right));
        QVERIFY(!Page.Split(hc::workspace::Edge::Right));       // 여섯 개까지
        QVERIFY(!Page.findChild<QPushButton*>("hc.settings.workspace.splitRight")->isEnabled());
        QCoreApplication::processEvents();
        QVERIFY(Shoot(Page.grab().toImage(), "settings-six", false));
        Page.Apply();
        QCOMPARE(Applied.size(), 1);
        QCOMPARE(Applied[0][0].value<QList<WorkspaceSetup>>().size(), 5);
        Page.Apply();
        QCOMPARE(Applied.size(), 1);
    }

    void settingsAddsAndRemoves()
    {
        CWorkspaceSettingsPage Page;
        Page.SetWorkspaces(Setups(), "ws1");
        Page.Duplicate();
        QCOMPARE(Page.Workspaces().size(), 6);
        QCOMPARE(Page.Workspaces()[1].name_, "파일 관리 2");
        QCOMPARE(Page.Workspaces()[1].source_, "ws1");
        QVERIFY(Page.Workspaces()[1].isNew_);
        CreateRequest Request;
        Request.kind_ = Template::Terminal;
        Request.name_ = "web01";
        Request.icon_ = "terminal";
        Request.connection_ = "conn1";
        Page.Add(Request);
        const auto Added = Page.Workspaces().last();
        QCOMPARE(Added.panels_.size(), 3);
        QCOMPARE(Added.layout_.Matches(), Preset::OneAndTwo);
        QCOMPARE(Added.create_->connection_, "conn1");
        // 있던 것을 지우면 사라지는 것을 물으며, 그만두면 남는다. 새로 더한 것은 묻지 않는다. 마지막 하나는 지울 수 없다.
        int Asked = 0;
        Page.SetLossQuestion([&](const QString&, const QStringList&, const QString&) { ++Asked; return std::optional<hc::ui::UnsavedItems>(); });
        QVERIFY(Page.Remove());
        QCOMPARE(Asked, 0);
        Page.SetWorkspaces(Setups(), "ws1");
        QVERIFY(!Page.Remove());
        QCOMPARE(Asked, 1);
        QCOMPARE(Page.Workspaces().size(), 5);
        QStringList Seen;
        Page.SetLossQuestion([&](const QString& Workspace, const QStringList& Panels, const QString& Title) {
            ++Asked;
            Seen.append(Workspace + '|' + Panels.join(',') + '|' + Title);
            return std::optional(hc::ui::UnsavedItems{{hc::ui::UnsavedItem::Kind::Session, "session-" + Workspace}});
        });
        const auto Name = Page.Workspaces()[0].name_;
        while (Page.Workspaces().size() > 1) QVERIFY(Page.Remove());
        QCOMPARE(Seen.first(), "ws1||" + Name);
        QCOMPARE(Page.Workspaces().size(), 1);
        QVERIFY(!Page.Remove());
        QVERIFY(!Page.findChild<QPushButton*>("hc.settings.workspace.remove")->isEnabled());
        // 버리기로 답한 내용을 적용할 때 함께 넘기고, 다음에는 다시 비운다.
        QSignalSpy Applied(&Page, &CWorkspaceSettingsPage::workspacesApplied);
        Page.Apply();
        QCOMPARE(Applied.size(), 1);
        const auto Approved = Applied[0][1].value<hc::ui::UnsavedItems>();
        QCOMPARE(Approved.size(), 4);
        QVERIFY(Approved.contains(hc::ui::UnsavedItem{hc::ui::UnsavedItem::Kind::Session, "session-ws1"}));
        Page.Duplicate();
        Page.Apply();
        QCOMPARE(Applied.size(), 2);
        QVERIFY(Applied[1][1].isValid() && Applied[1][1].value<hc::ui::UnsavedItems>().isEmpty());
        // 패널을 탭까지 닫으면 그리로 옮기기로 한 패널까지 함께 묻는다. 그만두면 배치도 그대로다.
        Page.SetWorkspaces(Setups(), "ws1");
        Page.SetPreset(Preset::OneAndTwo);
        Page.Apply();
        auto Stored = Page.Workspaces();
        for (auto& Panel : Stored[0].panels_) { Panel.isNew_ = false; Panel.tabs_ = 2; }
        Page.SetWorkspaces(Stored, "ws1");
        Page.SetCloseQuestion([](const QString&, const QString&, int, const QString&) { return CWorkspaceSettingsPage::CloseAnswer::Move; });
        Seen.clear();
        QVERIFY(Page.ClosePanel());
        const auto Moved = Page.Workspaces()[0].closed_.first();
        QVERIFY(Seen.isEmpty() && !Moved.into_.isEmpty());
        Page.SetCloseQuestion([](const QString&, const QString&, int, const QString&) { return CWorkspaceSettingsPage::CloseAnswer::Close; });
        QVERIFY(Page.ClosePanel());
        QCOMPARE(Seen.size(), 1);
        QCOMPARE(Seen[0].section('|', 1, 1).split(','), (QStringList{Moved.into_, Moved.id_}));
        Page.SetWorkspaces(Stored, "ws1");
        Page.SetLossQuestion([](const QString&, const QStringList&, const QString&) { return std::optional<hc::ui::UnsavedItems>(); });
        QVERIFY(!Page.ClosePanel());
        QCOMPARE(Page.Workspaces()[0].panels_.size(), 3);
        QVERIFY(Page.Workspaces()[0].closed_.isEmpty());
        // 서른두 개도 목록 안에서 스크롤한다.
        QList<WorkspaceSetup> Many;
        for (int At = 0; At < 32; ++At) { auto Item = Setups()[At % 5]; Item.id_ = QStringLiteral("m%1").arg(At); Item.name_ += QString::number(At).rightJustified(40, '-'); Many.append(Item); }
        Page.SetWorkspaces(Many, "m31");
        Page.resize(995, 700);
        Page.show();
        QCoreApplication::processEvents();
        QVERIFY(Shoot(Page.grab().toImage(), "settings-many", false));
        QVERIFY(Page.findChild<QListWidget*>("hc.settings.workspace.list")->height() <= 6 * 40);
        QCOMPARE(Page.findChild<QListWidget*>("hc.settings.workspace.list")->currentRow(), 31);
    }

    void settingsKeepsWidth()
    {
        // 고른 워크스페이스의 배치 이름과 패널 수가 달라도 페이지 너비와 단추 자리가 그대로다.
        CWorkspaceSettingsPage Page;
        Page.SetWorkspaces(Setups(), "ws1");
        Page.show();
        const int Width = Page.minimumSizeHint().width();
        Page.resize(Width, 700);
        auto* List = Page.findChild<QListWidget*>("hc.settings.workspace.list");
        const auto Edges = [&](const char* Name) {
            auto* Button = Page.findChild<QWidget*>(Name);
            return QRect(Button->mapTo(&Page, QPoint()), Button->size());
        };
        const char* Names[] = {"hc.settings.workspace.name", "hc.settings.workspace.icon", "hc.settings.workspace.layout", "hc.settings.workspace.splitRight",
            "hc.settings.workspace.splitDown", "hc.settings.workspace.renamePanel", "hc.settings.workspace.open", "hc.settings.workspace.lastTab"};
        QCoreApplication::processEvents();
        QMap<QString, QRect> First;
        for (const auto* Name : Names) First[Name] = Edges(Name);
        for (int Row = 0; Row < List->count(); ++Row) {
            List->setCurrentRow(Row);
            QCoreApplication::processEvents();
            QCOMPARE(Page.minimumSizeHint().width(), Width);
            for (const auto* Name : Names) {
                const auto Now = Edges(Name);
                QVERIFY2(Now.left() == First[Name].left() && Now.width() == First[Name].width() && Now.right() < Page.width(), Name);
            }
        }
        QVERIFY(Shoot(Page.grab().toImage(), "settings-narrow", false));
    }

    void settingsDrag()
    {
        // 손잡이를 끌어 순서를 바꾼다.
        CWorkspaceSettingsPage Page;
        Page.SetWorkspaces(Setups(), "ws1");
        Page.resize(995, 700);
        Page.show();
        auto* List = Page.findChild<QListWidget*>("hc.settings.workspace.list");
        const auto At = [&](int Row) { return QPoint(16, List->visualItemRect(List->item(Row)).center().y()); };
        QTest::mousePress(List->viewport(), Qt::LeftButton, {}, At(0));
        QTest::mouseMove(List->viewport(), At(1));
        QTest::mouseMove(List->viewport(), At(2) + QPoint(0, 12));
        QTest::mouseRelease(List->viewport(), Qt::LeftButton, {}, At(2) + QPoint(0, 12));
        QStringList Order;
        for (const auto& Item : Page.Workspaces()) Order.append(Item.id_);
        QCOMPARE(Order, (QStringList{"ws2", "ws3", "ws1", "ws4", "ws5"}));
        QVERIFY(Page.IsChanged());
    }
};

int main(int Argc, char** Argv)
{
    // 시안 크기의 창이 들어가는 화면을 준비한다. 상대 경로여야 드라이브 문자의 ':'에서 잘리지 않는다.
    QTemporaryFile Screen("hc-workspace-screen-XXXXXX");
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen") {
        const auto Scale = qMax(1., qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());
        const QJsonObject Display{{"name", "workspace"}, {"x", 0}, {"y", 0}, {"width", qRound(2200 * Scale)}, {"height", qRound(1300 * Scale)},
            {"logicalDpi", 96}, {"logicalBaseDpi", 96}, {"dpr", 1.0}};
        if (!Screen.open()) return 1;
        Screen.write(QJsonDocument(QJsonObject{{"screens", QJsonArray{Display}}}).toJson(QJsonDocument::Compact));
        Screen.close();
        qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QFileInfo(Screen.fileName()).fileName().toUtf8());
    }
    QApplication App(Argc, Argv);
    ManagerTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}

#include "managerTests.moc"
