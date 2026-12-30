#include "stdafx.h"
#include "HyperCommander/UIs/cmpPanelGit.hpp"
#include "UniqueLibs/gitDisplay.hpp"
#include "dlgMain.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/settings/openRequest.hpp"
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/tag/tagDetailView.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "startupTrace.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/documentTabs.hpp"
#include "UniqueLibs/columnAutoSelection.hpp"
#include "commonLibs/columns/flatProfile.hpp"
#include "UniqueLibs/qtitanColumnAdapter.hpp"
#include "commonLibs/Qt/windowGeometry.hpp"

#include "colorSchemeMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include <fmwidgets/WindowChrome.h>
#include <fmwidgets/CommandLine.h>
#include <fmwidgets/InputPopup.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/WatercolorChrome.h>
#include <QDir>
#include <QEvent>
#include <QFocusEvent>
#include <QDialog>
#include <QMouseEvent>
#include <QLineEdit>
#include <QLabel>
#include "UniqueLibs/commandLineExecution.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include <QToolButton>
#include <QToolBar>
#include <utility>
#include "Components/cmpView.hpp"
#include "Components/documentPage.hpp"
#include "UniqueLibs/document/documentFocusRestore.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "soloMode.hpp"
#include "workspaceDrafts.hpp"
#include "workspaceManager.hpp"
#include "workspaceList.hpp"
#include "workspacePage.hpp"
#include "workspaceUi.hpp"
#include "tabManager.hpp"
#include "previewFullscreen.hpp"
#include "UIs/dlgOpts.hpp"
#include "UIs/dlgFavoriteDir.hpp"

#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/cmnTypeDefs.hpp"
#include "UniqueLibs/externalEditorMgr.hpp"
#include "UniqueLibs/solTCPluginMgr.hpp"
#include "UniqueLibs/SHChangeNotify.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/solFavoriteDirMgr.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"

QMainUI::QMainUI( QWidget* parent, Qt::WindowFlags flags )
    : QMainUI( parent, flags, {} )
{
}

QMainUI::~QMainUI()
{
    if( qApp ) { qApp->removeEventFilter( this ); qApp->removeNativeEventFilter( this ); }
    if( auto* App = CAppWindows::Existing() ) App->unregisterWindow( this );
}

QMainUI::QMainUI( QWidget* parent, Qt::WindowFlags flags, const CAppWindows::Request& Start, CWorkspacePage* Initial )
    : QMainWindow( parent, flags )
{
    ui.setupUi( this );
    applyFonts(TyStColorSchemeMgr::GetInstance()->Current());
    ui.verticalLayout->setContentsMargins(4, 4, 4, 0);
    ui.verticalLayout->setSpacing(2);
    auto* Header = new QWidget(this); auto* HeaderLayout = new QVBoxLayout(Header);
    HeaderLayout->setContentsMargins(0, 0, 0, 0); HeaderLayout->setSpacing(0);
    HeaderLayout->addWidget(new fm::ui::WindowChrome(this, Header));
    // Caption clicks must keep the input widget, just like native title buttons.
    // 제목 줄은 Tab 순서에 넣지 않는다.
    for (const auto* Name : {"fm.window.minimize", "fm.window.maximize", "fm.window.close"})
        if (auto* Button = Header->findChild<QToolButton*>(Name)) Button->setFocusPolicy(Qt::NoFocus);
    auto* MenuRow = menuRow_ = new QWidget(Header); MenuRow->setObjectName("hc.menuRow");
    auto* MenuLayout = new QHBoxLayout(MenuRow);
    MenuLayout->setContentsMargins(0, 0, 0, 0); MenuLayout->setSpacing(4);
    // 종이색 HC 메뉴 · 도구 줄(시안 .mrow)은 메뉴 사이 8 — Editor · Viewer · Compare 메뉴 줄(간격 0)과 다르다.
    ui.menubar->setProperty(fm::style::props::kMenuBarItemSpacing, 8);
    // 메뉴 막대가 바라는 너비를 최소로 삼으면 좁은 창에서 옆 단추까지 함께 눌려 겹친다. 메뉴만 » 로 줄어들게 한다.
    auto MenuPolicy = ui.menubar->sizePolicy(); MenuPolicy.setHorizontalPolicy(QSizePolicy::Preferred);
    ui.menubar->setSizePolicy(MenuPolicy);
    ui.menubar->setParent(MenuRow); MenuLayout->addWidget(ui.menubar, 1);
    HeaderLayout->addWidget(MenuRow);
    setMenuWidget(Header);

    // 이미 열린 패널을 붙이면 네이티브 자식 창 때문에 주창의 핸들도 만들어진다.
    // 그 전에 창 틀을 설치하고 메뉴를 제목 아래의 최종 부모에 붙여 둔다.
    initializePanels( Start, Initial );
    ui.frame_2->hide();
    commandLine_ = new fm::ui::CommandLine(ui.centralwidget); commandLine_->setObjectName("hc.commandLine");
    ui.verticalLayout->addWidget(commandLine_);
    commandLine_->setVisible(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
    connect(commandLine_, &fm::ui::CommandLine::commandEntered, this, [this](const QString& Command) { executeCommandLine(Command, false); });
    connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &QMainUI::syncCommandLine);
    refreshCommandHelp();
    initializePeerCommandLine();
    updateWindowFrame();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &QMainUI::updateWindowFrame);
    applyChromeMetrics();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &QMainUI::applyChromeMetrics);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &QMainUI::applyChromeMetrics);
    ui.verticalLayout_2->setContentsMargins(0, 0, 0, 0);
    ui.horizontalLayout->setContentsMargins(0, 4, 0, 0);
    ui.frame->setFrameShape(QFrame::NoFrame);
    ui.frame_2->setFrameShape(QFrame::NoFrame);

    setWindowTitle(QCoreApplication::applicationName());
    const auto Available = screen()->availableGeometry().size();
    resize(std::min(1360, Available.width() * 9 / 10), std::min(850, Available.height() * 9 / 10));
    initializeSolo();
    initializeTabs();
    bindPage(workspaces_->Current());
    syncSoloState();
    connect(workspaces_, &CWorkspaceManager::pageBuilt, this, &QMainUI::bindPage);
    connect(workspaces_, &CWorkspaceManager::leaving, this, &QMainUI::leavePage);
    connect(workspaces_, &CWorkspaceManager::arrived, this, &QMainUI::arrivePage);
    connect(workspaces_, &CWorkspaceManager::switched, this, &QMainUI::finishSwitch);
    connect(workspaces_, &CWorkspaceManager::changed, this, &QMainUI::syncWindowTitle, Qt::QueuedConnection);
    connect(&Windows(), &CAppWindows::windowsChanged, this, &QMainUI::syncWindowTitle, Qt::QueuedConnection);
    connect(workspaces_, &CWorkspaceManager::switched, this, [this] { queueSave(); });
    connect(workspaces_, &CWorkspaceManager::pageRemoving, this, [this](CWorkspacePage* Page) {
        if (Page->Panels()) for (auto* Panel : Page->Panels()->Shown()) releasePanel(Page, Panel);
    });

    // Restore the native window and panel layout before the caller's first show().
    // Panel tabs still start in initialize(), after commands and signals exist.
    if (restoreWorkspaceOnStartup_) {
        if (!CAppWindows::restorePlace(this))
            workspaceWindowWarning_ = tr("저장된 창 위치가 올바르지 않아 기본 위치를 사용합니다.");
        // Hidden widgets have not received their first resize/layout pass yet.
        // Give the panel tree the restored client width before it distributes sizes.
        if (layout()) layout()->activate();
        if (ui.centralwidget->layout()) ui.centralwidget->layout()->activate();
        if (session_.dropped_.contains("layout")) workspaceWindowWarning_ = tr("저장된 패널 배치가 올바르지 않아 기본 배치를 사용합니다.");
        if (!workspaceWindowWarning_.isEmpty()) statusBar()->showMessage(workspaceWindowWarning_);
    }
    workspaces_->Current()->Settle();

    QMetaObject::invokeMethod( this, "initialize", Qt::QueuedConnection );
}

void QMainUI::updateWindowFrame()
{
    const auto& Colors = fm::style::themeColorsFor(this);
    // Only Watercolor draws the thick blue window frame. Paper Fluent keeps the
    // Windows 11 border, which ThemeManager tints with the title wash.
    if (!Colors.isWatercolor()) { setStyleSheet({}); return; }
    const auto& Chrome = fm::style::watercolorChrome(Colors.variant());
    // The custom frame is inside the client area, so Windows cannot clip it on maximize.
    const int BorderWidth = isMaximized() || isFullScreen() ? 0 : 3;
    setStyleSheet(QString("QMainUI { border: %1px solid %2; }").arg(BorderWidth).arg(Chrome.frame.name()));
}

void QMainUI::applyChromeMetrics()
{
    // 종이색 메인 창 띠(Carbon 시안 SPEC 8 · kit bases/main.html): 메뉴 · 도구 줄 40(메뉴 막대 32 + 위아래 4, 오른쪽 8,
    // 찾기 · 단추 sm 32 · 사이 8) · 줄 아래 8 띄우고 패널 · 패널과 명령 줄 · 기능 키 막대 사이 0 · 상태 표시줄 24(12 px).
    // 다른 디자인은 예전 값(줄 32 · 위 4 · 간격 2 · 상태 표시줄 내용 높이).
    const bool Paper = fm::style::themeColorsFor(this).isPaperFluent();
    if (auto* Row = findChild<QWidget*>("hc.menuRow"); Row && Row->layout()) {
        Row->layout()->setContentsMargins(Paper ? QMargins(0, 4, 8, 4) : QMargins());
        Row->layout()->setSpacing(Paper ? 8 : 4);
    }
    if (auto* Actions = findChild<QWidget*>("hc.headerActions"); Actions && Actions->layout())
        Actions->layout()->setSpacing(Paper ? 8 : 4);
    // 미리 보기 전체 화면은 모니터 끝까지 채운다.
    const bool Bare = solo_ && solo_->Fullscreen().Active();
    ui.verticalLayout->setContentsMargins(Bare ? QMargins() : QMargins(4, Paper ? 8 : 4, 4, 0));
    ui.verticalLayout->setSpacing(Bare || Paper ? 0 : 2);
    // QStatusBar 높이 = 숨은 항목까지 포함한 가장 큰 항목 + 5(Qt 고정 여백) — 숨은 '정책 작업 취소' 단추(32) 때문에 37 이었다.
    // 명시 최소 높이는 레이아웃이 덮지 않으므로 24 로 둔다(0 으로 되돌리면 명시 표시가 풀려 예전처럼 내용 높이를 따른다).
    auto* Status = statusBar();
    if (Paper) Status->setFont(fm::style::pixelFont(font(), 12));
    else if (Status->testAttribute(Qt::WA_SetFont)) { Status->setFont(QFont()); Status->setAttribute(Qt::WA_SetFont, false); }
    const auto* Undo = Status->findChild<hc::ui::workspace::CUndoLine*>();
    const int Height = Undo && !Undo->isHidden() ? qMax(24, Undo->sizeHint().height() + 5) : 24;
    Status->setMinimumHeight(Paper ? Height : 0);
    Status->setMaximumHeight(Paper ? Height : QWIDGETSIZE_MAX);
}

void QMainUI::fitMenuRow()
{
    auto* Items = headerActions_ ? headerActions_->layout() : nullptr;
    auto* Row = menuRow_ ? menuRow_->layout() : nullptr;
    if( !Items || !Row ) return;
    using Form = hc::ui::workspace::CWorkspaceButton::Form;
    auto* Admin = headerActions_->findChild<QLabel*>( "hc.adminIndicator" );
    auto* Button = headerActions_->findChild<hc::ui::workspace::CWorkspaceButton*>( "hc.workspace.button" );
    auto* Jobs = headerActions_->findChild<QPushButton*>( "hc.jobs.indicator" );
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    auto* JobUi = Bridge ? Bridge->FileJobs() : nullptr;
    auto* Find = headerActions_->findChild<QWidget*>( "hc.mainFind" );
    constexpr int Last = 4, FindWidth = 120, FindIcon = 40;
    const auto AdminText = [&]( int Step ) { return Step ? Admin->property( "hc.short" ).toString() : Admin->accessibleName(); };
    const auto FormOf = []( int Step ) { return Step < 2 ? Form::Whole : Step == 2 ? Form::Single : Form::Compact; };
    // 찾기 칸을 가장 좁게 했을 때 단추 줄의 너비. 지금 모습을 재면 줄였다 늘렸다 하므로 단계마다 같은 식으로 잰다.
    const auto WidthAt = [&]( int Step ) {
        int Width = 0;
        for( int Index = 0; Index < Items->count(); ++Index )
        {
            auto* Item = Items->itemAt( Index );
            if( Item->isEmpty() ) continue;
            int Part = Item->minimumSize().width();
            if( Admin && Item->widget() == Admin )
            {
                const auto Measure = [Lines = Admin->fontMetrics()]( const QString& Text ) { return Lines.boundingRect( QRect( 0, 0, 2000, 2000 ), Qt::AlignLeft | Qt::AlignVCenter, Text ).width(); };
                Part = Admin->sizeHint().width() - Measure( Admin->text() ) + Measure( AdminText( Step ) );
            }
            else if( Find && Item->widget() == Find ) Part = FindWidth;
            else if( Button && Item->widget() == Button ) Part = Button->WidthOf( FormOf( Step ) );
            else if( JobUi && Jobs && Item->widget() == Jobs ) Part = JobUi->IndicatorWidth( Step == Last, this );
            Width += Part + ( Width ? Items->spacing() : 0 );
        }
        return Width;
    };
    const int Room = menuRow_->contentsRect().marginsRemoved( Row->contentsMargins() ).width() - Row->spacing() - ui.menubar->sizeHint().width();
    int Step = 0;
    while( Step < Last && WidthAt( Step ) > Room ) ++Step;
    if( Admin && Admin->text() != AdminText( Step ) ) Admin->setText( AdminText( Step ) );
    if( Button ) Button->ShowAs( FormOf( Step ) );
    if( JobUi && Jobs ) JobUi->SetIndicatorCompact( Step == Last, this );
    // 모두 줄여도 모자라면 메뉴가 » 안으로 들어간다. 첫 메뉴와 » 만 남고도 모자라면 찾기 칸이 그림만 남을 때까지 줄어든다.
    const int Lack = Find ? qBound( 0, WidthAt( Step ) + ui.menubar->minimumSizeHint().width() - Room - ui.menubar->sizeHint().width(), FindWidth - FindIcon ) : 0;
    if( Find ) Find->setMinimumWidth( FindWidth - Lack );
    // 남는 자리만 찾기 칸에 준다.
    headerActions_->setMaximumWidth( qMax( WidthAt( Step ) - Lack, qMin( Room, headerActions_->sizeHint().width() ) ) );
}

void QMainUI::changeEvent( QEvent* Event )
{
    QMainWindow::changeEvent(Event);
    if (panels_ && Event->type() == QEvent::WindowStateChange) {
        updateWindowFrame();
        if (isMinimized() && !static_cast<QWindowStateChangeEvent*>(Event)->oldState().testFlag(Qt::WindowMinimized))
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->MinimizeVideo();
    }
}

void QMainUI::resetInputFocus()
{
    ++focusGeneration_;
    inputFocusRestorePending_ = false;
    focusAfterMove_.clear();
    activationFocusPanel_.clear();
    lastInputFocus_.clear();
    fileInputPanel_.clear();
    fileInputWindow_.clear();
}

void QMainUI::saveMoveFocus( CWorkspacePage* Page )
{
    auto* Tree = Page->Tree();
    auto* Held = focusWidget();
    if( !Held || !Tree->isAncestorOf( Held ) ) Held = lastInputFocus_;
    Page->focus_ = Held && Tree->isAncestorOf( Held ) ? Held : nullptr;
    Page->entered_.clear();
    for( auto* Panel : Page->Panels()->Shown() )
    {
        auto* View = Panel->GetFocusView( Panel->CurrentTabIndex() );
        if( !View || !View->isVisibleTo( this ) ) continue;
        const auto* Quick = qobject_cast<CQuickView*>( View );
        const auto* Doc = Panel->Document();
        if( ( Quick && Quick->HasKeyboard() ) || ( Doc && ( Doc->Document()->HasInputFocus()
            || ( Page->focus_ && ( Held == Doc || Doc->isAncestorOf( Held ) ) ) ) ) )
        {
            Page->entered_ = View;
            break;
        }
    }
    resetInputFocus();
    Page->Solo()->Fullscreen().Leave();
}

void QMainUI::requestInputFocusRestore(bool Activating)
{
    // Capture the command source before Qt restores its previous focus widget.
    if (Activating && !activationFocusPanel_) activationFocusPanel_ = retrieveSrcPanel();
    if (inputFocusRestorePending_) return;
    inputFocusRestorePending_ = true;
    QTimer::singleShot(0, this, [this, Generation = focusGeneration_] {
        if (Generation != focusGeneration_) return;
        inputFocusRestorePending_ = false;
        restoreInputFocus();
    });
}

void QMainUI::KeepInputFocus()
{
    fileInputWindow_.clear();
    fileInputPanel_ = nullptr;
    // The popup had the activation, which comes back with the panel it was opened from.
    activationFocusPanel_ = nullptr;
}

void QMainUI::restoreInputFocus()
{
    if (!panels_ || !isVisible() || isMinimized() || !isEnabled() || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
    const auto Root = reinterpret_cast<HWND>(winId());
    // Recover input only when Windows already has HC in front. Never activate
    // HC over another application or one of its still-open command windows.
    if (GetForegroundWindow() != Root) return;
    // 외부 뷰어의 스레드가 이미 키 입력을 받았으면 창 활성화 알림이 뒤늦게 와도 빼앗지 않는다.
    if (const auto Key = hc::document::KeyboardFocusWindow(); Key && IsChild(Root, Key) && IsWindowVisible(Key)) {
        DWORD Process = 0;
        GetWindowThreadProcessId(Key, &Process);
        if (Process != GetCurrentProcessId()) {
            activationFocusPanel_.clear();
            focusAfterMove_.clear();
            return;
        }
    }
    // Console exit and repeated native activation can leave Qt inactive even
    // though Windows already returned HC to the foreground. setFocus alone
    // only remembers the input widget while Qt still considers us inactive.
    if (QApplication::activeWindow() != this) QApplication::setActiveWindow(this);
    if (GetActiveWindow() != Root) SetActiveWindow(Root);
    if (auto Page = std::exchange(focusAfterMove_, {}); Page && Page == workspaces_->Current()) {
        activationFocusPanel_.clear();
        auto* Held = Page->focus_.data();
        auto* Entered = qobject_cast<CViewT*>(Page->entered_.data());
        if (Entered && Entered->isVisible() && Entered->window() == this) {
            // Qt가 문서 위젯을 기억한 상태면 setFocus가 FocusIn을 보내지 않아 외부 뷰어가 요청을 못 받는다.
            if (auto* Old = QApplication::focusWidget(); Old && (Old == Entered || Entered->isAncestorOf(Old)))
                Old->clearFocus();
            Entered->EnsureKeyboardFocusOnView();
        } else if (Held && Held->isVisible() && Held->isEnabled() && Held->window() == this) {
            if (auto* Panel = panels_->PanelOf(Held)) setActivePanel(Panel);
            Held->setFocus(Qt::OtherFocusReason);
        } else if (auto* Active = panels_->Active()) Active->SetFocusView(Active->CurrentTabIndex());
        lastInputFocus_ = QApplication::focusWidget();
        return;
    }
    const auto Current = QApplication::focusWidget();
    const auto Native = GetFocus();
    const bool CurrentValid = Current && Current != this && Current->window() == this && Current->isVisible() && Current->isEnabled();
    CmpPanel* Panel = std::exchange(activationFocusPanel_, nullptr);
    if (fileInputPanel_ && !fileInputWindow_) {
        CmpPanel* Source = std::exchange(fileInputPanel_, nullptr);
        if (qobject_cast<CGridView*>(Source->GetFocusView(Source->CurrentTabIndex()))) Panel = Source;
    }
    // 전체 화면에서는 미리 보기가 목록을 덮어도 목록의 isVisible()은 참이다. 창을 다시 활성화하면 문서에 키보드를 돌려준다.
    auto* FullscreenPanel = Panel && solo_ && solo_->Fullscreen().Active() ? solo_->Fullscreen().PreviewPanel() : nullptr;
    if (FullscreenPanel) Panel = FullscreenPanel;
    auto* View = Panel ? Panel->GetFocusView(Panel->CurrentTabIndex()) : nullptr;
    // 셸에 입력 중일 때도 도구 안의 실제 포커스를 지킨다. 늦게 온 활성화가 반대편 목록으로 돌려서는 안 된다.
    const bool SystemInput = View && (View->GetViewMode() == CViewT::VM_SYSTEM || View->GetViewMode() == CViewT::VM_DETAIL
        || View->GetViewMode() == CViewT::VM_TERMINAL);
    const auto* Quick = qobject_cast<CQuickView*>(View);
    // 외부 명령 창에서 돌아왔을 때 문서 탭은 계속 명령을 받는다. 미리 보기만 파일 목록으로 돌려보낸다.
    if (Panel && !FullscreenPanel && !Panel->Document() && !SystemInput && !qobject_cast<CGridView*>(View) && !(Quick && Quick->HasVideo())) {
        auto* Other = listBeside(Panel);
        auto* Files = Other ? qobject_cast<CGridView*>(Other->GetFocusView(Other->CurrentTabIndex())) : nullptr;
        if (Files && Files->isVisible()) Panel = Other;
    }
    if (!Panel && Native && IsWindowVisible(Native) && (Native == Root || IsChild(Root, Native))) {
        // Keys sent to an HWND reach the focus widget inside that HWND's own
        // widget. The main window HWND reaches every widget, but a native child
        // (the panel tree has HWNDs) keeps them inside its subtree: a click that
        // moved Qt focus to the other panel while activating HC left the native
        // focus, and every key, in the previous panel.
        const QWidget* Owner = Native == Root ? this : QWidget::find(reinterpret_cast<WId>(Native));
        if (!Owner) {
            DWORD Process = 0; GetWindowThreadProcessId(Native, &Process);
            if (CurrentValid || Process != GetCurrentProcessId()) return; // Preserve an embedded native viewer too.
        } else if (CurrentValid && (Owner == Current || Owner->isAncestorOf(Current))) return;
    }
    const auto Previous = lastInputFocus_;
    QPointer<QWidget> Target = CurrentValid ? Current : Previous.data();
    // setFocus alone can be a no-op when Qt remembers the widget but the native
    // input queue has lost its receiver after a dialog/host disappears. Give the
    // keyboard to the main window HWND, as Qt itself does when focusing a widget;
    // the native child that contains the widget would keep it there once Qt
    // moves focus elsewhere before it sees the native focus change.
    if (GetFocus() != Root) SetFocus(Root);
    if (Panel) {
        setActivePanel(Panel);
        if (SystemInput && Previous && (View == Previous || View->isAncestorOf(Previous))
            && Previous->window() == this && Previous->isVisible() && Previous->isEnabled())
            Previous->setFocus(Qt::OtherFocusReason);
        else
            Panel->SetFocusView(Panel->CurrentTabIndex());
        lastInputFocus_ = QApplication::focusWidget();
    } else if (Target && Target->window() == this && Target->isVisible() && Target->isEnabled()) Target->setFocus(Qt::OtherFocusReason);
    else if (auto* Source = retrieveSrcPanel()) Source->SetFocusView(Source->CurrentTabIndex());
}

bool QMainUI::nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result)
{
    if (Type != "windows_generic_MSG") return false;
    const auto* Native = static_cast<MSG*>(Message);
    const auto Root = reinterpret_cast<HWND>(internalWinId());
    // Qt can suppress a duplicate activation for its remembered focus window.
    // Recover after native dispatch, including when no WindowActivate is sent.
    if (Root && Native->hwnd == Root) {
        if (Native->message == WM_ACTIVATE && LOWORD(Native->wParam) == WA_INACTIVE)
            activationFocusPanel_ = nullptr;
        // A popup of this window hands the focus back itself; only a return from elsewhere needs the panel.
        else if ((Native->message == WM_ACTIVATE && !fm::ui::InputPopup::returnsFrom(Native->lParam))
            || (Native->message == WM_ACTIVATEAPP && Native->wParam))
            requestInputFocusRestore(true);
    }
    if (Root && (Native->hwnd == Root || IsChild(Root, Native->hwnd))
        && (Native->message == WM_SETFOCUS || Native->message == WM_KILLFOCUS)) requestInputFocusRestore();
    // 키보드 미디어 키. 미리 듣기 중일 때만 받고, 아니면 다른 재생 앱이 받도록 넘긴다.
    if (Native->message == WM_APPCOMMAND && Root && (Native->hwnd == Root || IsChild(Root, Native->hwnd))) {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Audio = Bridge ? Bridge->Audio() : nullptr;
        if (!Audio || !Audio->IsActive()) return false;
        using hc::audio::SessionState;
        switch (GET_APPCOMMAND_LPARAM(Native->lParam)) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: Audio->PlayPause(); break;
        case APPCOMMAND_MEDIA_PLAY: if (Audio->State() == SessionState::Paused) Audio->PlayPause(); break;
        case APPCOMMAND_MEDIA_PAUSE: if (Audio->State() == SessionState::Playing) Audio->PlayPause(); break;
        case APPCOMMAND_MEDIA_STOP: Audio->Stop(); break;
        case APPCOMMAND_MEDIA_NEXTTRACK: Audio->Next(); break;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: Audio->Previous(); break;
        default: return false;
        }
        if (Result) *Result = TRUE;
        return true;
    }
    return false;
}

void QMainUI::OnDriveAdd( const QString& Root )
{
    for (auto* Panel : CPanelSet::All(this)) Panel->RefreshVolumeList();
}

void QMainUI::OnDriveRemoved( const QString& Root )
{
    for (auto* Panel : CPanelSet::All(this)) Panel->NotifyDriveRemoved(Root);
}

void QMainUI::OnMediaInserted( const QString& ItemIDDisplayName )
{
    qDebug() << __FUNCTION__ << " : " << ItemIDDisplayName;
}

void QMainUI::OnMediaRemoved( const QString& Root )
{
    OnDriveRemoved(Root);

}

void QMainUI::applyFonts(const TyColorScheme& ColorScheme)
{
    setFont(ColorScheme.Dialog_Font);
#ifdef HC_INSPECTOR_ENABLED
    setProperty("hc.inspector.fontRole",QStringLiteral("대화상자 · appearance/fonts/dialog"));
#endif
    ui.menubar->setFont(ColorScheme.Menu_Font);
#ifdef HC_INSPECTOR_ENABLED
    ui.menubar->setProperty("hc.inspector.fontRole",QStringLiteral("메뉴 · appearance/fonts/menu"));
#endif
}

void QMainUI::OnColorSchemeChanged( const TyColorScheme& ColorScheme )
{
    applyFonts(ColorScheme);

    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    if (auto* Toolbar = findChild<QToolBar*>("hc.navigationToolbar")) Toolbar->setVisible(General["showMainToolbar"].toBool(hc::defaults::DefaultValue("general/showMainToolbar").toBool()));
    if (!commandLine_->property("hc.booksOnly").toBool())
        commandLine_->setVisible(General["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
    if (auto* Bar = findChild<QWidget*>("hc.functionBar")) Bar->setVisible(General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
    for (auto* Panel : CPanelSet::All(this)) Panel->OnColorSchemeChanged( ColorScheme );
}

////////////////////////////////////////////////////////////////////////////
/// 명령 핸들러

DEFINE_HC_COMMAND( QMainUI, TabNew )
{
    // 탭을 추가하면서 Qt 가 자동적으로 엉뚱한 곳으로 포커스를 옮기는 행동이 일어날 때가 있다. 이에 대해 보정한다. 
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->AddTab();
    setActivePanel(Pane);
}

DEFINE_HC_COMMAND( QMainUI, TabPrevious )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->PrevTab();
}

DEFINE_HC_COMMAND( QMainUI, TabNext )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->NextTab();
}

DEFINE_HC_COMMAND( QMainUI, TabClose )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->CloseTab();
    setActivePanel(Pane);
}

DEFINE_HC_COMMAND( QMainUI, ViewerQuick )
{
    const auto Src = retrieveSrcPanel();
    const auto Dst = retrieveDstPanel();
    Q_ASSERT( Src != nullptr );
    Q_ASSERT( Dst != nullptr );

    if( Src == nullptr || Dst == nullptr )
        return;

    /*!
        Dst 의 현재 뷰가 QuickView 인지 확인. 그렇다면 이전 뷰로 되돌리고 끝낸다. ( QuickView 종료 )

        Src 에서 현재 커서가 위치한 대상 파일이름 획득한다.
        해당 파일명을 Dst 에 전달
        Dst : 현재 포커스가 있는 뷰를 전환한다. 
     */

    const auto DstView = Dst->GetFocusView( Dst->CurrentTabIndex() );
    if( DstView->GetViewMode() == CViewT::VM_QUICK )
    {
        Dst->CloseQuickView( Dst->CurrentTabIndex() );
        return;
    }

    const auto SrcView = Src->GetFocusView( Src->CurrentTabIndex() );
    Q_ASSERT( SrcView->GetViewMode() == CViewT::VM_GRID );

    QModelIndex SrcIndex = CursorIndex;
    const auto Proxy = qobject_cast< const QAbstractProxyModel* >( CursorIndex.model() );
    if( Proxy != nullptr )
        SrcIndex = Proxy->mapToSource( CursorIndex );

    const auto FilePath = static_cast< CGridView* >( SrcView )->BaseModel()->GetFileFullPath( SrcIndex );

    Dst->OpenQuickView( Dst->CurrentTabIndex(), FilePath );
}

DEFINE_HC_COMMAND( QMainUI, FileCopy )
{
    const auto Src = retrieveSrcPanel();
    const auto Dst = retrieveDstPanel();
    Q_ASSERT( Src != nullptr );
    Q_ASSERT( Dst != nullptr );

    if( Src == nullptr || Dst == nullptr )
        return;

    // Src->FileCopyToOtherPanel( Dst );
}

DEFINE_HC_COMMAND( QMainUI, FileRename )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    // Pane->RenameFileName( CursorIndex );
}

DEFINE_HC_COMMAND( QMainUI, ViewerOpen )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    // Pane->ViewOnLister( CursorIndex );
}
DEFINE_HC_COMMAND( QMainUI, NavigateOpen )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->ReturnOnCurrentTab( CursorIndex );
}

DEFINE_HC_COMMAND( QMainUI, FileNormalize )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    // Pane->FileNormalization( CursorIndex );
}

DEFINE_HC_COMMAND( QMainUI, FileAttributes )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    // Pane->FileSetAttrib( CursorIndex );
}

DEFINE_HC_COMMAND( QMainUI, SelectionInvert )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;
    
    Pane->SelectRowOnCurrentTab( CursorIndex, true );
}

DEFINE_HC_COMMAND( QMainUI, FileBatchRename )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    //const auto View = Pane->retrieveFocusView();
    //const auto Selection = View->modelController()->selection();
    //if( Selection->isEmpty() == true )
    //{
    //    QMessageBox::information( nullptr, tr( "HyperCommander" ), tr( "이름을 변경할 파일을 선택해 주세요." ) );
    //    return;
    //}

    //QVector< QString > VecFiles;
    //const auto ProxyModel = qobject_cast< FSProxyModel* >( View->model() );
    //const auto FsModel = qobject_cast< FSModel* >( ProxyModel->sourceModel() );

    //for( const auto& Item : Selection->selectedRowIndexes() )
    //{
    //    qDebug() << FsModel->GetFileFullPath( ProxyModel->mapToSource( Item ) );
    //    VecFiles.push_back( FsModel->GetFileFullPath( ProxyModel->mapToSource( Item ) ) );
    //}

}

DEFINE_HC_COMMAND( QMainUI, ViewHidden )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    const auto State = Pane->retrieveFocusState();
    bool IsShow = false;

    QMetaObject::invokeMethod( ( QObject* )State->ProxyModel, "GetHiddenSystem", qReturnArg( IsShow ) );
    QMetaObject::invokeMethod( ( QObject* )State->ProxyModel, "SetHiddenSystem", !IsShow );
}

DEFINE_HC_COMMAND( QMainUI, NavigateRefresh )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->RefreshSource( Pane->CurrentTabIndex() );
}

DEFINE_HC_COMMAND( QMainUI, NavigateFavorites )
{
    const auto StFavoriteDirMgr = TyStFavoriteDirMgr::GetInstance();

    const auto Pane = retrieveSrcPanel();
    if (!Pane) return;
    QWidget* Anchor = Pane->GetFocusView(Pane->CurrentTabIndex());
    if (!Anchor) Anchor = Pane;

    const QPointer<QWidget> PreviousInput = QApplication::focusWidget();
    QMenu Menu(this);
    Menu.setObjectName("hc.directoryHotList");
    StFavoriteDirMgr->ConstructDirMenu(&Menu);
    Menu.ensurePolished();
    const auto Size = Menu.sizeHint();
    const auto* Grid = qobject_cast<CGridView*>(Anchor);
    auto Position = Grid ? Grid->ListContentTopLeft() : Anchor->mapToGlobal(QPoint());
    const auto Available = Anchor->screen()->availableGeometry();
    Position.setX(std::clamp(Position.x(), Available.left(), std::max(Available.left(), Available.right() - Size.width() + 1)));
    Position.setY(std::clamp(Position.y(), Available.top(), std::max(Available.top(), Available.bottom() - Size.height() + 1)));
    QTimer::singleShot(0, &Menu, [&Menu] {
        // Keep the file grid's logical keyboard target while the popup owns input.
        Menu.setFocus(Qt::PopupFocusReason);
        for (auto* Action : Menu.actions()) {
            // setActiveAction은 하위 메뉴(드라이브·셸 경로·시스템 도구)를 바로 펼친다. 첫 강조는 일반 항목에 둔다.
            if (Action->isVisible() && Action->isEnabled() && !Action->isSeparator() && !Action->menu()) {
                Menu.setActiveAction(Action);
                break;
            }
        }
    });
    if (!Menu.exec(Position)) {
        // Qt restores its focus widget on Escape, but the native receiver can
        // remain on the main HWND. Wait until the popup has been destroyed.
        QTimer::singleShot(0, this, [this, PreviousInput] {
            if (!PreviousInput || !PreviousInput->isVisible() || !PreviousInput->isEnabled()
                || QApplication::activeModalWidget() || QApplication::activePopupWidget()
                || GetForegroundWindow() != reinterpret_cast<HWND>(winId())) return;
            const auto Current = QApplication::focusWidget();
            if (Current && Current != PreviousInput) return; // Preserve input chosen by an outside click.
            PreviousInput->setFocus(Qt::PopupFocusReason);
            SetFocus(reinterpret_cast<HWND>(PreviousInput->effectiveWinId()));
        });
    }
}

bool QMainUI::NavigateFromSystemTool(const QString& Path)
{
    auto* Panel = retrieveSrcPanel();
    const auto* View = Panel ? Panel->GetFocusView(Panel->CurrentTabIndex()) : nullptr;
    if (!View || (View->GetViewMode() != CViewT::VM_SYSTEM && View->GetViewMode() != CViewT::VM_DETAIL))
        return false;

    // The command bridge requires a visible file model. The panel owns the
    // underlying file tab and handles closing the tool or its detail editor.
    Panel->ChangeCurrentPath(Path, {});
    return true;
}

DEFINE_HC_COMMAND_EX( QMainUI, NavigateDrive )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->ChangeVolume( Parameter.toString() );
}

DEFINE_HC_COMMAND_EX( QMainUI, NavigatePath )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    const auto Args = Parameter.toStringList();
    if( Args.isEmpty() == true )
        return;

    if( tabs_ && tabs_->ShowExisting( Args[ 0 ] ) )
        return;

    Pane->ChangeCurrentPath( Args[ 0 ], Args.size() == 2 ? Args[1] : "" );
}

DEFINE_HC_COMMAND( QMainUI, PanelSwitch )
{
    if( solo_ && !solo_->ParkDetail() ) return;
    auto* Next = panels_->Target();
    // 패널이 하나면 옆에 열린 미리 보기나 상세와 오간다.
    if( auto* Beside = panels_->Temporary(); !Next && Beside && Beside->HasOverlay() ) Next = Beside;
    if( Next && Next != panels_->Active() ) activatePanel( Next );
}

QWidget* QMainUI::TargetPanel() const { return retrieveDstPanel(); }

void QMainUI::activatePanel( CmpPanel* Panel )
{
    if( !Panel ) return;
    // 숨은 패널은 포커스를 받지 못한다. 먼저 활성으로 바꾸면 단독 모드가 그 패널을 보인다.
    if( solo_ && solo_->IsHidden( Panel ) ) setActivePanel( Panel );
    Panel->setFocus( Qt::MouseFocusReason );
    Panel->SetFocusView( Panel->CurrentTabIndex() );
    setActivePanel( Panel );
}

CmpPanel* QMainUI::listBeside( const CmpPanel* Panel ) const
{
    const auto Shown = panels_->Shown();
    // 둘이면 짝은 언제나 다른 쪽이다.
    if( Shown.size() == 2 && Shown.contains( Panel ) ) return Shown[Shown[0] == Panel ? 1 : 0];
    const auto& Quick = panels_->Quick();
    if( Quick.panel_ == Panel && Quick.source_ ) return Quick.source_;
    if( const auto* Detail = Panel ? Panel->TagDetail() : nullptr ) return panels_->PanelOf( Detail->Source() );
    return panels_->Target( Panel );
}

// 패널을 다시 만들지 않고 배치에서 자리만 바꾼다. 탭 · 선택 · 스크롤 · 재생 · 터미널과 미리 보기가 따라가는 목록의 짝은
// 패널이 들고 있어 그대로 따라온다. '왼쪽 · 오른쪽'은 볼 때마다 자리에서 정한다.
bool QMainUI::SwapPanels()
{
    if( !solo_ || !solo_->CanExchange() || !panels_->Exchange( panels_->Active(), panels_->Target() ) ) return false;
    queueSave();
    return true;
}

void QMainUI::initializePanels( const CAppWindows::Request& Start, CWorkspacePage* Initial )
{
    if( Initial )
    {
        auto& App = Windows();
        session_ = App.session_;
        workspaces_ = new CWorkspaceManager( this, ui.workspaces, App.List() );
        workspaces_->Attach( App.List(), Initial );
        usePage( Initial );
        return;
    }
    session_ = hc::workspace::LoadSession( hc::settings::WorkspaceSettings() );
    const auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
    restoreWorkspaceOnStartup_ = session_.exists_ && session_.writable_
        && General["restoreWorkspace"].toBool( hc::defaults::DefaultValue( "general/restoreWorkspace" ).toBool() );
    workspaces_ = new CWorkspaceManager( this, ui.workspaces );
    auto Saved = restoreWorkspaceOnStartup_ ? session_.state_ : homeSession( session_.state_ );
    QStringList Ids;
    for( const auto& Value : Saved.workspaces_ ) Ids.append( Value.id_ );
    const auto Settings = hc::workspace::ReadSettings( General );
    auto First = Start.InitialWorkspace( Ids, Settings.startup_ );
    const bool New = Start.action_ == hc::settings::InstanceRequest::Action::NewWindow
        && Saved.workspaces_.size() + session_.skipped_.size() < CWorkspaceManager::MaxWorkspaces;
    if( New )
    {
        auto Value = CAppWindows::blank( tr( "새 워크스페이스" ) );
        First = Value.id_;
        Saved.workspaces_.append( std::move( Value ) );
    }
    CAppWindows::prepareRestore( this, Saved, First, Settings.restoreWindows_, New );
    if( Start.action_ == hc::settings::InstanceRequest::Action::Workspace ) windowState_.minimized_ = false;
    workspaces_->Load( Saved, First );
    usePage( workspaces_->Current() );
}

hc::workspace::Session QMainUI::homeSession( hc::workspace::Session Saved )
{
    using hc::workspace::PanelLayout;
    // 이름을 붙이거나 나누지 않은 하나뿐이면 처음 설치한 모습이다.
    if( Saved.workspaces_.size() == 1 && Saved.workspaces_[0].panels_.size() == 2 )
    {
        const auto Seats = CPanelSet::FirstSeats();
        auto& Only = Saved.workspaces_[0];
        Only.layout_ = PanelLayout::Make( PanelLayout::Preset::SideBySide, { Seats[0].id_, Seats[1].id_ } );
        for( const int Index : { 0, 1 } ) Only.panels_[Index] = { Seats[Index].id_, {}, Seats[Index].columnKey_, {}, 0 };
        Only.activePanel_ = Seats[0].id_;
        Only.target_.clear();
        Only.solo_ = {};
        Saved.defaults_ = {};
    }
    for( auto& Each : Saved.workspaces_ )
        for( auto& Panel : Each.panels_ )
        {
            hc::workspace::TabState Home;
            Home.id_ = CWorkspaceManager::NewId();
            Home.location_ = { hc::storage::LocatorKind::Local, QDir::toNativeSeparators( QDir::homePath() ).toStdString() };
            Panel.tabs_ = { Home };
            Panel.active_ = 0;
        }
    return Saved;
}

void QMainUI::usePage( CWorkspacePage* Page )
{
    panels_ = Page ? Page->Panels() : nullptr;
    solo_ = Page ? Page->Solo() : nullptr;
    if( tabs_ ) tabs_->Use( solo_, panels_ );
    if( !Page )
    {
        tabs_ = nullptr;
        resetInputFocus();
    }
}

// 숨은 워크스페이스에서도 신호는 온다. 창에 하나뿐인 것(제목 · 상태 줄 · 명령 줄)은 보이는 쪽의 신호만 따른다.
void QMainUI::unbindPage( CWorkspacePage* Page )
{
    auto History = tabs_->Detach( Page );
    Page->restoreTabs_ = [Page, History = std::move( History )]( CTabManager* Tabs ) mutable {
        Tabs->Attach( Page, std::move( History ) );
    };
    Page->Tree()->removeEventFilter( workspaces_ );
    Page->Tree()->disconnect( this );
    Page->Panels()->disconnect( this );
    auto* Solo = Page->Solo();
    Solo->disconnect( this );
    Solo->Fullscreen().disconnect( this );
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() )
        if( auto* Owner = Bridge->For( this ) )
        {
            Solo->disconnect( Owner );
            Solo->Fullscreen().disconnect( Owner );
        }
    for( auto* Panel : Page->Panels()->Shown() ) Panel->disconnect( this );
}

void QMainUI::bindPage( CWorkspacePage* Page )
{
    if( Page == workspaces_->Current() ) usePage( Page );
    auto* Set = Page->Panels();
    auto* Solo = Page->Solo();
    const auto Here = [this, Set] { return Set == panels_; };
    connect( Set, &CPanelSet::activeChanged, this, [this, Here] { if( Here() ) applyActivePanel(); } );
    connect( Solo, &CSoloMode::panelRequested, this, &QMainUI::activatePanel );
    connect( Solo, &CSoloMode::switchRequested, this, [this] { PanelSwitch( {} ); } );
    connect( Solo, &CSoloMode::noticeRequested, this, [this]( const QString& Text ) { statusBar()->showMessage( Text, 4000 ); } );
    connect( Solo, &CSoloMode::detailRequested, this, [this]( QWidget* Source ) {
        auto* Panel = retrieveSrcPanel();
        if( auto* Tags = qobject_cast<hc::tag::TagView*>( Source ) ) emit Panel->sigTagDetailRequested( Tags, true );
        else if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->ExecuteFrom( this, "hc.viewer.quick" );
    } );
    connect( &Solo->Fullscreen(), &CPreviewFullscreen::activeChanged, this, &QMainUI::applyChromeMetrics );
    connect( Solo, &CSoloMode::changed, this, [this, Here] {
        if( Here() ) syncSoloState();
        queueSave( hc::workspace::SessionWriter::Change::View );
    } );
    connect( Set, &CPanelSet::targetChanged, this, [Set, Solo] { if( Set->Count() > 2 ) Solo->TargetChanged(); } );
    connect( Set, &CPanelSet::panelsChanged, this, [this, Page, Set, Solo] {
        Solo->PanelsChanged();
        syncPanelPlaces( Set );
        // 마주 보던 패널이 닫히거나 새 패널이 끼어들면 커밋 비교의 짝도 다시 정한다.
        for( auto* Panel : Set->Panels() ) if( Panel->Git() ) Panel->Git()->PanelsChanged();
        queueSave();
    } );
    connect( Page->Tree(), &CPanelTree::layoutChanged, this, [this] { queueSave(); } );
    connect( Set, &CPanelSet::focusRequested, this, [this]( CmpPanel* Panel ) {
        KeepInputFocus();
        activatePanel( Panel );
    } );
    for( auto* Panel : Set->Shown() ) adoptPanel( Page, Panel );
    if( Page->restoreTabs_ ) std::exchange( Page->restoreTabs_, {} )( tabs_ );
    connect( Set, &CPanelSet::panelAdded, this, [this, Page]( CmpPanel* Panel ) { adoptPanel( Page, Panel ); } );
    connect( Set, &CPanelSet::panelRemoving, this, [this, Page]( CmpPanel* Panel ) { releasePanel( Page, Panel ); } );
    if( auto* Bridge = workspaceLoaded_ ? TyStCommandMgr::GetInstance()->Bridge() : nullptr ) Bridge->RunFrom( this, [&]( CommandWindow* ) { Bridge->BindSolo( Solo ); } );
}

void QMainUI::leavePage( CWorkspacePage* Page )
{
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->RunFrom( this, [&]( CommandWindow* ) { Bridge->LeaveWorkspace(); } );
    Page->Solo()->Fullscreen().Leave();
    tabs_->Leave();
    resetInputFocus();
}

void QMainUI::arrivePage( CWorkspacePage* Page )
{
    usePage( Page );
    applyActivePanel();
    syncSoloState();
}

void QMainUI::finishSwitch()
{
    // 처음 연 곳은 이제야 탭이 있다. 제목과 명령 줄, 명령의 사용 가능 상태를 다시 맞춘다.
    applyActivePanel();
    lastInputFocus_ = QApplication::focusWidget();
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->RunFrom( this, [&]( CommandWindow* ) { Bridge->EnterWorkspace(); } );
}

void QMainUI::queueSave( hc::workspace::SessionWriter::Change Type )
{
    if( writer_ && workspaceLoaded_ ) writer_->Changed( Type );
}

void QMainUI::adoptPanel( CWorkspacePage* Page, CmpPanel* Panel )
{
    bindTerminal( Panel );
    connect( Panel, &CmpPanel::sigTerminalChanged, this, &QMainUI::syncPeerCommandLine );
    connect( Panel, &CmpPanel::sigTerminalChanged, this, &QMainUI::syncWindowTitle );
    connect( Panel, &CmpPanel::sigTitleChanged, this, &QMainUI::syncWindowTitle );
    Page->Solo()->Bind( Panel );
    tabs_->Bind( Panel );
    connect( Panel, &CmpPanel::sig_NotifyCurrentDirectory, this, [this, Panel] {
        if( !Panel->IsTemporary() ) queueSave();
        if( Panel == panels_->Active() )
        {
            syncCommandLine();
            syncPeerCommandLine();
            syncWindowTitle();
        }
        // 셋 이상이면 상태 줄이 대상 패널의 폴더를 보인다.
        else if( Panel == panels_->Target() ) syncSoloState();
    } );
    connect( Panel, &CmpPanel::sigTagDetailRequested, this, [this, Panel]( hc::tag::TagView* Source, bool On ) { toggleTagDetail( Panel, Source, On ); } );
    connect( Panel, &CmpPanel::sig_NotifyPanelActivated, this, [this, Panel] { setActivePanel( Panel ); } );
    // 임시 칸은 저장하지 않는다.
    using Change = hc::workspace::SessionWriter::Change;
    const auto Save = [this, Panel]( Change Type ) { return [this, Panel, Type] { if( !Panel->IsTemporary() ) queueSave( Type ); }; };
    connect( Panel, &CmpPanel::sigViewSettingsChanged, this, Save( Change::Structure ) );
    connect( Panel, &CmpPanel::sigDeferredWorkspaceSave, this, Save( Change::Structure ) );
    // 같은 이름으로 다른 폴더에 저장하면 탭 제목이 그대로여도 실행 위치는 바뀐다.
    connect( Panel, &CmpPanel::sigDeferredWorkspaceSave, this, [this, Panel] {
        if( Panel == retrieveSrcPanel() && Panel->Document() ) { syncCommandLine(); syncPeerCommandLine(); }
    } );
    connect( Panel, &CmpPanel::sigTabsChanged, this, Save( Change::Structure ) );
    connect( Panel, &CmpPanel::sigTabsChanged, this, [this] { if( drafts_ ) drafts_->Queue(); } );
    connect( Panel, &CmpPanel::sigContentChanged, this, Save( Change::View ) );
    connect( Panel, &CmpPanel::sigContentChanged, this, [this] { if( drafts_ ) drafts_->Queue(); } );
    // 고른 것과 스크롤, 펼친 것.
    connect( Panel, &CmpPanel::sigNavigationStateChanged, this, Save( Change::View ) );
    // 시작할 때의 두 패널은 initialize() 와 명령 브리지가 만들어질 때 받는다.
    if( !workspaceLoaded_ ) return;
    Panel->setActivePanel( Panel == Page->Panels()->Active() );
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->RunFrom( this, [&]( CommandWindow* ) { Bridge->BindPanel( Panel ); } );
}

void QMainUI::releasePanel( CWorkspacePage* Page, CmpPanel* Panel )
{
    if( auto* Bridge = workspaceLoaded_ ? TyStCommandMgr::GetInstance()->Bridge() : nullptr ) Bridge->RunFrom( this, [&]( CommandWindow* ) { Bridge->ReleasePanel( Panel ); } );
    Page->Solo()->Release( Panel );
    tabs_->Release( Panel );
    if( activationFocusPanel_ == Panel ) activationFocusPanel_ = nullptr;
    if( fileInputPanel_ == Panel ) fileInputPanel_ = nullptr;
    // 없어질 패널에 있던 키 입력은 활성 패널이 받는다. 그대로 두면 Qt 가 명령 줄 같은 다음 위젯으로 옮긴다.
    auto* Focus = QApplication::focusWidget();
    auto* Active = Page->Panels()->Active();
    if( Focus && ( Focus == Panel || Panel->isAncestorOf( Focus ) ) && Active && Active != Panel ) Active->SetFocusView( Active->CurrentTabIndex() );
    Panel->disconnect( this );
}

// 상세는 원본의 대상 패널을 덮는다. 이미 열려 있으면 그 패널이 받는다.
void QMainUI::toggleTagDetail( CmpPanel* From, hc::tag::TagView* Source, bool On )
{
    auto* Set = Source ? CPanelSet::Owner( Source ) : nullptr;
    if( !Set ) return;
    for( auto* Panel : Set->Shown() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
            if( const auto* Detail = Panel->TagDetail( Index ); Detail && Detail->Source() == Source ) { Panel->ToggleTagDetail( Source, On ); return; }
    // 다시 켠 뒤에는 저장할 때 상세가 있던 패널에 연다.
    auto* Into = On ? CWorkspaceDrafts::SavedPlace( Set, From ) : nullptr;
    if( On && ( !Into || Into->HasOverlay() ) ) Into = Set->TargetOrTemporary( From );
    if( Into ) Into->ToggleTagDetail( Source, On );
    else Source->SetDetail( false );
}

// 태그 화면의 '왼쪽 패널의 선택' 같은 글은 지금 자리를 따른다.
void QMainUI::syncPanelPlaces( const CPanelSet* Set )
{
    for( auto* Panel : Set->Panels() )
        for( auto* View : Panel->findChildren<hc::tag::TagView*>() )
        {
            View->setProperty( "fromLeft", Set->IndexOf( Panel ) == 0 );
            View->setProperty( "hc.place", Set->DisplayName( Panel ) );
        }
    for( auto* Panel : Set->Shown() )
        for( auto* Detail : Panel->findChildren<hc::tag::TagDetailView*>() ) Detail->ShowSource();
}

void QMainUI::syncSoloState()
{
    if( !soloState_ || !solo_ ) return;
    soloState_->setText( solo_->StatusText() );
    if( isVisible() ) syncWindowTitle();
}

void QMainUI::initializeSolo()
{
    soloState_ = new QLabel( statusBar() );
    soloState_->setObjectName( "hc.soloState" );
    // 위의 명령 줄·기능 키 막대와 왼쪽 끝을 맞춘다.
    soloState_->setContentsMargins( 10, 0, 0, 0 );
    statusBar()->addWidget( soloState_, 1 );
    // 상태 줄이 접힌 동안(전체 화면) 온 메시지는 라벨을 스스로 밀어내지 못한다. 다시 펼쳤을 때 두 글이 겹치지 않게 여기서 감춘다.
    connect( statusBar(), &QStatusBar::messageChanged, soloState_, [this]( const QString& Text ) { soloState_->setVisible( Text.isEmpty() ); } );
    connect( this, &QMainUI::sigActivePanelChanged, this, &QMainUI::syncSoloState );
}

void QMainUI::initializeTabs()
{
    tabs_ = new CTabManager( this, solo_, panels_ );
    connect( tabs_, &CTabManager::panelRequested, this, [this]( CmpPanel* Panel ) {
        // 메뉴나 팝업이 닫히면서 돌아오는 포커스 복구가 이 요청을 되돌리지 않게 한다.
        KeepInputFocus();
        activatePanel( Panel );
    } );
    connect( tabs_, &CTabManager::settingsRequested, this, [this] { ShowSearchSettings( "tabs" ); } );
}

DEFINE_HC_COMMAND( QMainUI, FileEdit )
{
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->ExternalEditorMenu( CursorIndex );
}

void QMainUI::OnAddCurrentDirToFavorite()
{
    const auto Src = retrieveSrcPanel();
    if (!Src) return;
    const auto View = Src->GetFocusView( Src->CurrentTabIndex() );
    
    if( View == nullptr )
        return;

    if( View->GetViewMode() != CViewT::VM_GRID )
        return;

    const auto Model = ( ( CGridView* )View )->BaseModel();
    if( Model == nullptr )
        return;

    auto Current = Model->GetCurrentPathWithRoot();
    QString RemoteName;
    if (const auto* Fs = qobject_cast<CFSModel*>(Model); Fs && hc::git::IsGit(Fs->WorkspaceLocation())) {
        Current = QString::fromStdString(Fs->WorkspaceLocation().root_);
        if (const auto At = hc::git::ParseLocation(Current)) {
            const auto Known = hc::git::RepositoryRegistry::Shared().Find(At->repository_);
            const auto Folder = At->path_.isEmpty() && Known ? Known->name_ : hc::git::DisplayPath(At->path_).section('/', -1);
            RemoteName = Folder + " @ " + hc::git::ShortId(At->commit_);
        }
    }
    if (const auto* Fs = qobject_cast<CFSModel*>(Model);
        Fs && hc::remote::panel::IsRemote(Fs->WorkspaceLocation())) {
        Current = hc::remote::panel::Path(Fs->WorkspaceLocation());
        RemoteName = hc::remote::panel::TabText(Fs->WorkspaceLocation(),
            hc::settings::AppSettings().Read(hc::settings::Section::Connections).toObject());
    }
    if (const auto* FileModel = qobject_cast<CFSModel*>(Model);
        FileModel && FileModel->WorkspaceLocation().kind_ == hc::storage::LocatorKind::Shell)
        Current = QString::fromStdString(FileModel->WorkspaceLocation().root_);

    hc::ui::InputDialog Ui(this);
    Ui.setWindowTitle(tr("현재 폴더 추가"));
    Ui.setLabelText( tr( "항목의 이름을 지정해 주세요:" ) );
    Ui.setOkButtonText( tr( "확인(&O)" ) );
    Ui.setCancelButtonText( tr( "취소(&C)" ) );
    auto Leaf = RemoteName.isEmpty() ? QFileInfo(QDir::cleanPath(QDir::fromNativeSeparators(Current))).fileName() : RemoteName;
    if (Current.startsWith("::{")) {
        for (const auto& Choice : CFavoriteDirMgr::ShellPathChoices())
            if (CFavoriteDirMgr::ResolveShellPath(Choice.Id).compare(Current, Qt::CaseInsensitive) == 0) { Leaf = Choice.Name; break; }
    }
    Ui.setTextValue(Leaf.isEmpty() ? Current : Leaf);
    QTimer::singleShot(0, &Ui, [&Ui] {
        if (auto* Edit = Ui.findChild<QLineEdit*>()) { Edit->setFocus(Qt::OtherFocusReason); Edit->selectAll(); }
    });
    Ui.setInputMode( QInputDialog::TextInput );
    if( Ui.exec() == QDialog::Rejected )
        return;

    const auto StFavorites = TyStFavoriteDirMgr::GetInstance();
    CFavoriteDirMgr::TyFavoriteDir CurrentCMD;
    CurrentCMD.Name = Ui.textValue().trimmed();
    if (CurrentCMD.Name.isEmpty()) return;
    CurrentCMD.Command = QString( R"(cd %1)" ).arg( Current );
    CurrentCMD.Path = Current;
    StFavorites->SetItem( CurrentCMD );
}

void QMainUI::on_acShowMainOpts_triggered( bool checked )
{
    QMainOpts Opts(this);
    if (auto* Panel = retrieveSrcPanel())
        Opts.SetListView(qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())));
    Opts.exec();

}

void QMainUI::setActivePanel( CmpPanel* Panel )
{
    panels_->SetActive( Panel );
}

void QMainUI::applyActivePanel()
{
    auto* Panel = panels_->Active();
    for( auto* Each : panels_->Shown() ) Each->setActivePanel( Each == Panel );
    // 단독 모드면 화면을 쓰는 패널도 여기서 바뀐다.
    if( solo_ ) solo_->SetCurrentPanel( Panel );
    syncCommandLine();
    syncPeerCommandLine();
    syncWindowTitle();
    emit sigActivePanelChanged( Panel );
}

bool QMainUI::goesToTray() const
{
    const auto* Background = hc::rules::BackgroundController::Instance();
    return !( update_ && update_->RestartRequested() ) && !exiting_ && Background && Background->CanHideToTray();
}

// Windows 는 5초 안에 답하지 않는 앱을 강제로 끝낸다. 두 저장이 3초를 나눠 쓴다.
bool QMainUI::keepForSessionEnd()
{
    const QDeadlineTimer Until( 3000 );
    // 첫 편집 직후라도 사본의 세션과 고침 표시를 먼저 받아야 시작 탭을 고를 때 빠지지 않는다.
    auto* Tabs = Windows().DocumentsIfCreated();
    const bool Documents = !Tabs || Tabs->CheckpointForShutdown();
    if( !Documents ) qWarning() << "문서 복구 사본을 제한 시간 안에 확인하지 못했습니다.";
    const auto Budget = qBound( qint64( 0 ), Until.remainingTime() - 500, qint64( 1500 ) );
    const bool Values = !drafts_ || drafts_->FlushNow( QDeadlineTimer( Budget ) );
    const bool Workspace = !writer_ || SaveWorkspace( Until );
    return Documents && Values && Workspace;
}

// 저장하지 못한 까닭을 사용자의 말로 바꾼다.
static QString SaveFailure( const QString& Error )
{
    if( Error.endsWith( "file-locked" ) ) return QMainUI::tr( "다른 창이나 프로그램이 설정 파일을 쓰고 있습니다. 잠시 뒤 다시 시도하세요." );
    if( Error.endsWith( "changed-in-another-window" ) || Error.endsWith( "changed-on-disk" ) )
        return QMainUI::tr( "다른 HyperCommander 창이 작업공간을 먼저 저장했습니다. 그래도 끝내면 그 창의 것이 남습니다." );
    return QMainUI::tr( "설정 파일에 쓰지 못했습니다. %1" ).arg( Error );
}

bool QMainUI::confirmSave()
{
    // 물을 수 없거나 이미 답했으면 한 번만 해 본다.
    while( writer_ && !SaveWorkspace() && !sessionEnding_ && !saveSkipped_ )
    {
        hc::ui::MessageDialog Box( QMessageBox::Warning, tr( "작업공간 저장" ),
            tr( "작업공간을 저장하지 못했습니다. 지금 끝내면 마지막으로 저장한 뒤에 바꾼 배치와 탭은 남지 않고, 보관한 문서와 고치던 값이 다음에 열리지 않을 수 있습니다.\n\n%1" ).arg( SaveFailure( saveError_ ) ),
            QMessageBox::NoButton, this );
        Box.setObjectName( "hc.saveFailed" );
        auto* Again = Box.addButton( tr( "다시 시도(&R)" ), QMessageBox::AcceptRole );
        auto* Leave = Box.addButton( tr( "그래도 끝내기(&O)" ), QMessageBox::DestructiveRole );
        auto* Cancel = Box.addButton( tr( "취소(&C)" ), QMessageBox::RejectRole );
        Box.setDefaultButton( Again );
        Box.setEscapeButton( Cancel );
        Unfold();
        Box.exec();
        if( Box.clickedButton() == Leave ) saveSkipped_ = true;
        else if( Box.clickedButton() != Again ) return false;
    }
    return true;
}

bool QMainUI::allowClose()
{
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    if( !Bridge || !Bridge->Workspaces() ) return true;
    const bool Tray = goesToTray();
    // 닫을 문서의 답을 기다리는 중이다. 여기서 끝내면 그 일의 뒤가 없어진 창에서 돈다.
    if( !Tray && !sessionEnding_ && CmpPanel::Settling() )
    {
        statusBar()->showMessage( QObject::tr( "닫는 문서의 변경 여부를 확인하고 있습니다. 잠시 후 다시 끝내세요." ), 8000 );
        return false;
    }
    auto* Jobs = Bridge->FileJobs();
    // 트레이에 숨어도 복사와 셸은 계속한다.
    if( Jobs ) Jobs->KeepOnClose( Tray );
    // 취소한 작업이나 뷰어가 정리되기를 기다렸다가 다시 온 닫기는 이미 물은 것이다.
    const bool Again = Bridge->Viewers()->Closing() || ( Jobs && Jobs->IsClosing() );
    if( !Again )
    {
        quitConfirmed_ = saveSkipped_ = false;
        Bridge->Viewers()->Drop( {} );
        if( drafts_ ) drafts_->Drop( {} );
    }
    if( Tray || sessionEnding_ ) return true;
    // 고치던 값은 보관하지 못한 것만 묻는다. 파일 작업과 뷰어를 거두기 전이어야 취소했을 때 모두 그대로 남는다.
    // 보관한 것을 가리키는 값은 작업공간에 있다. 그것도 저장되는지 먼저 본다.
    quitConfirmed_ = ( quitConfirmed_ || Bridge->Workspaces()->ConfirmQuit( exiting_ || ( update_ && update_->RestartRequested() ) ) ) && ( !drafts_ || drafts_->ConfirmClose() ) && confirmSave();
    return quitConfirmed_;
}

bool QMainUI::eventFilter( QObject* Object, QEvent* Event )
{
    if( !deferOpen_ && Object == this && Event->type() == QEvent::WindowActivate ) Windows().Activate( this );
    // 배치하기 전에 정해야 한 번에 그린다.
    if( Object == menuRow_ && ( Event->type() == QEvent::Resize || Event->type() == QEvent::LayoutRequest ) ) fitMenuRow();
    // 앱의 필터는 창에 붙은 필터보다 먼저 온다. 파일 작업과 뷰어가 정리를 시작하기 전에 묻는다.
    if( Object == this && Event->type() == QEvent::Close )
    {
        // 묻는 창이 떠 있는 동안 앱의 필터가 늘면 순서가 밀려 같은 닫기가 여기로 한 번 더 온다. 다시 묻지 않는다.
        // 새 닫기는 받아들인 상태로 만들어지므로, 같은 주소를 다시 쓴 이벤트와 구별하려고 답한 것을 거절로 적어 둔다.
        if( Event != answered_ || Event->isAccepted() )
        {
            if( !Windows().allowClose( this ) ) { Event->ignore(); return true; }
            answered_ = Event;
            Event->ignore();
            // 닫기가 그만둬졌으면 보관하느라 닫은 문서를 다시 연다.
            QTimer::singleShot( 0, this, [this] {
                if( answered_ && Windows().closing_ == this && Windows().step_ == CAppWindows::Step::Approved ) Windows().abandonClose();
                answered_ = nullptr;
                if( drafts_ && isVisible() ) drafts_->Queue();
            } );
        }
    }
    if (Event->type()==QEvent::ShortcutOverride || Event->type()==QEvent::KeyPress) {
        auto* Key=static_cast<QKeyEvent*>(Event);
        if (auto* Target=qobject_cast<QWidget*>(Object); Target && Target->window()==this && Target==QApplication::focusWidget()) {
            if (auto* Panel=panels_->PanelOf(Target); Panel && Panel!=Target) {
                auto* Detail=Panel->TagDetail();
                if (!Detail || Target==Detail || Detail->isAncestorOf(Target)) {
                    auto* Tags=Detail ? Detail->Source() : Panel->TagEditor();
                    if (Tags && Tags->HandleKey(Target,Key,Detail!=nullptr)) return true;
                }
            }
        }
        if (Key->key()==Qt::Key_F5 || Key->key()==Qt::Key_F6 || Key->key()==Qt::Key_F8) {
            auto* Panel=Object->isWidgetType() ? panels_->PanelOf(Object) : nullptr;
            if (Panel && Panel!=Object && (Panel->TagEditor() || Panel->TagDetail())) {
                Event->accept();
                return true;
            }
        }
    }
    if (commandLine_ && Object == commandLine_->lineEdit()
        && (Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress)) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        const auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
        const auto Id = hc::ui::CommandLineShortcut(*Key, Overrides);
        const bool Execute = Id == "hc.commandLine.execute" || Id == "hc.commandLine.keepOpen";
        if (Event->type() == QEvent::ShortcutOverride) {
            // Keep editing shortcuts (especially Ctrl+C) inside the line edit.
            const auto Activation = hc::ui::ShortcutCommand(*Key, TyStCommandMgr::GetInstance()->Retrieve());
            const bool Editing = Key->matches(QKeySequence::Copy) || Key->matches(QKeySequence::Cut)
                || Key->matches(QKeySequence::Paste) || Key->matches(QKeySequence::SelectAll)
                || Key->matches(QKeySequence::Undo) || Key->matches(QKeySequence::Redo);
            if (Execute || Editing || Activation != "hc.commandLine.activate") { Event->accept(); return true; }
            return QMainWindow::eventFilter(Object, Event);
        }
        if (Execute) { SubmitCommandLine(Id == "hc.commandLine.keepOpen"); return true; }
        if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) return true;
    }
    // QWidget dispatches activation/unblocking through event(), not changeEvent().
    if (Object == this) {
        if (Event->type() == QEvent::WindowActivate) {
            for (auto* Panel : CPanelSet::All(this)) if (Panel->Git()) Panel->Git()->Refresh();
        }
        if (Event->type() == QEvent::WindowDeactivate) activationFocusPanel_ = nullptr;
        else if (Event->type() == QEvent::WindowActivate || Event->type() == QEvent::WindowUnblocked)
            requestInputFocusRestore(Event->type() == QEvent::WindowActivate);
    }
    const auto Widget = qobject_cast<QWidget*>(Object);
    // Hide can return to a valid header widget without a WindowActivate.
    // Keep the outer dialog as the owner while nested prompts come and go.
    bool OwnedWindow = false;
    if (Widget && Widget != this && Widget->isWindow()
        && (Event->type() == QEvent::Show || Event->type() == QEvent::Hide)) {
        // QWidget::isAncestorOf stops at the first window boundary.
        auto* Owner = Widget->parentWidget();
        while (Owner && Owner != this) Owner = Owner->parentWidget();
        OwnedWindow = Owner == this;
        if (OwnedWindow && Event->type() == QEvent::Show && !Event->spontaneous())
            if (auto* Dialog = qobject_cast<QDialog*>(Widget))
                if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge())
                    if (auto* Owner = Bridge->For(Dialog); Owner && Owner->Main() == this && Owner->Workspaces())
                        Owner->Workspaces()->ShareKeys(Dialog);
        if (Event->type() == QEvent::Show && !Event->spontaneous() && !fileInputWindow_ && OwnedWindow
            && (qobject_cast<QDialog*>(Widget) || Widget->windowType() == Qt::Popup)) {
            auto* Source = retrieveSrcPanel();
            auto* Grid = Source ? qobject_cast<CGridView*>(Source->GetFocusView(Source->CurrentTabIndex())) : nullptr;
            auto* Input = focusWidget();
            if (fileInputPanel_ || (Grid && Input && (Grid == Input || Grid->isAncestorOf(Input)))) {
                if (!fileInputPanel_) fileInputPanel_ = Source;
                fileInputWindow_ = Widget;
            }
        } else if (Event->type() == QEvent::Hide && !Event->spontaneous() && Widget == fileInputWindow_) {
            fileInputWindow_.clear();
            // The foreground HWND can still belong to the closing window.
            QTimer::singleShot(50, this, [this, Generation = focusGeneration_] {
                if (Generation == focusGeneration_ && fileInputPanel_ && !fileInputWindow_) requestInputFocusRestore();
            });
        }
    }
    if (Widget && Widget->window() == this && (Event->type() == QEvent::MouseButtonPress
        || Event->type() == QEvent::KeyPress || Event->type() == QEvent::InputMethod)) {
        focusAfterMove_.clear();
        // A modeless job can finish long after the user has resumed editing.
        fileInputWindow_.clear();
        fileInputPanel_ = nullptr;
    }
    if (Widget && Widget->window() == this && (Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress)) {
        auto* Panel = retrieveSrcPanel();
        auto* View = Panel ? Panel->GetFocusView(Panel->CurrentTabIndex()) : nullptr;
        if (auto* Quick = qobject_cast<CQuickView*>(View); Quick && Quick->HasVideo() && Quick->isAncestorOf(Widget)) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            const auto Id = hc::ui::ShortcutCommand(*Key, TyStCommandMgr::GetInstance()->Retrieve());
            if ((Key->key() == Qt::Key_Tab && Key->modifiers() == Qt::NoModifier) || Id == "hc.viewer.returnFocus"
                || Id == "hc.viewer.open") {
                if (Event->type() == QEvent::KeyPress) {
                    if (Id == "hc.viewer.open") emit Quick->VideoViewerRequested();
                    else emit Quick->ReturnFocusRequested();
                }
                Key->accept();
                return true;
            }
        }
        if (View && View->GetViewMode() == CViewT::VM_DETAIL && (Widget == Panel || Panel->isAncestorOf(Widget))) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            auto* Commands = TyStCommandMgr::GetInstance();
            const auto Id = hc::ui::ShortcutCommand(*Key, Commands->Retrieve());
            if (Id == "hc.terminal.toggle" || Id == "hc.connection.add" || Id == "hc.tab.close" || Id == "hc.tab.moveToLeft" || Id == "hc.tab.moveToRight" || Id == "hc.navigate.favorites"
                || (CTabManager::Handles(Id) && !Id.startsWith("hc.tab.openFolder"))) {
                if (Event->type() == QEvent::KeyPress) Commands->ProcessKeyPressEvent(this, Key, {});
                Key->accept();
                return true;
            }
        }
    }
    if (Event->type() == QEvent::MouseButtonPress && Widget && Widget->window() == this) {
        if (auto* Panel = panels_->PanelOf(Widget)) {
            // A click that activates the window can explicitly choose the other pane.
            if (activationFocusPanel_) activationFocusPanel_ = Panel;
            const auto Button = static_cast<QMouseEvent*>(Event)->button();
            if (Button == Qt::LeftButton || Button == Qt::RightButton)
                if (const auto Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->FileJobs())
                    Bridge->FileJobs()->Background(false, this);
        }
    }
    if (Event->type() == QEvent::FocusIn) {
        if (Widget && Widget != this && Widget->window() == this) {
            // Qt's activation fallback is not a user request to switch input.
            const auto Reason = static_cast<QFocusEvent*>(Event)->reason();
            if (Reason != Qt::ActiveWindowFocusReason || !lastInputFocus_) lastInputFocus_ = Widget;
        }
        if (Widget && Widget->window() == this)
            if (auto* Panel = panels_->PanelOf(Widget)) setActivePanel(Panel);
    }
    if ((Event->type() == QEvent::FocusOut && Widget && Widget->window() == this)
        || (Event->type() == QEvent::Hide && OwnedWindow))
        requestInputFocusRestore();
    return QMainWindow::eventFilter(Object, Event);
}

bool QMainUI::RequestExit()
{
    return Windows().RequestExit( this );
}

void QMainUI::closeEvent( QCloseEvent* Event )
{
    // 끝까지 온 닫기다. 물을 때 적어 둔 거절을 거둔다.
    answered_ = nullptr;
    Event->accept();
    auto& App = Windows();
    if (App.closing_ != this) {
        if (App.step_ == CAppWindows::Step::Idle && App.recent_.contains(this) && App.Recent(this)
            && !App.closeWindow(this, false)) { Event->ignore(); return; }
        QMainWindow::closeEvent(Event);
        return;
    }
    CommandScope Scope(App.Commands(), {App.Commands().For(this)});
    if (!App.drainClose(this)) { Event->ignore(); return; }
    const bool Updating = update_ && update_->RestartRequested();
    auto* Background=hc::rules::BackgroundController::Instance();
    if (!Updating && !exiting_ && Background && Background->HideToTray()) {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->HideVideoToTray();
        qApp->setQuitOnLastWindowClosed(false);
        Event->ignore();
        hide();
        App.abandonClose();
        return;
    }
    if (Updating && !canRestartForUpdate()) { App.abandonClose(); Event->ignore(); return; }
    // 모든 창의 삭제와 10초 되돌리기를 정산한 뒤 최종 상태를 기록한다.
    if (!App.finishCloses() || !confirmSave()) { App.abandonClose(); Event->ignore(); return; }

    if (Updating && Background) Background->Stop();
    if (Updating && !update_->LaunchPending()) {
        if (Background) Background->Restore();
        App.abandonClose();
        Event->ignore();
        return;
    }
    if (Background) {
        const bool Stay=!exiting_ && !Updating && Background->KeepAlive();
        qApp->setQuitOnLastWindowClosed(!Stay);
        if (Stay) {
            hc::update::UpdateController::Attach(nullptr,[]{return !hc::settings::AppSettings().Editing();});
            Background->Window(false);
        }
        else Background->Stop();
    }
    if (drafts_) drafts_->Finish();
    App.UpdateTaskbar(true);
    App.closeOthers(this);
    QMainWindow::closeEvent( Event );
}

bool QMainUI::canRestartForUpdate() const
{
    if (const auto Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->FileJobs())
        for (const auto& Job : Bridge->FileJobs()->Scheduler().Snapshots()) {
            using hc::operations::JobState;
            if (Job.state_ != JobState::Completed && Job.state_ != JobState::Failed && Job.state_ != JobState::Cancelled) return false;
        }
    return !hc::settings::AppSettings().Editing();
}

void QMainUI::openInitialPage()
{
    workspaces_->Open();
    applyActivePanel();
    if (auto* Panel = panels_->Active()) {
        if (!workspaces_->Current()->IsMoving() && Windows().Recent() == this) Panel->SetFocusView(Panel->CurrentTabIndex());
        emit Panel->sig_NotifyPanelActivated();
    }
}

void QMainUI::initialize()
{
    hc::startup::Span Trace("workspace.initialize");
    if( workspaceLoaded_ ) return;
    auto& App = Windows();
    if( auto* List = App.List(); List && List != workspaces_->List() )
    {
        CWorkspacePage* Next = nullptr;
        for( auto* Page : List->Pages() )
            if( !Page->IsBuilt() && !List->Showing( Page ) ) { Next = Page; break; }
        if( !Next ) Next = List->Add( this, ui.workspaces, CAppWindows::blank( List->FreeName( tr( "새 워크스페이스" ) ) ), -1, 0 );
        if( !Next ) { hide(); return; }
        windowState_ = {};
        workspaces_->Attach( List, Next );
        bindPage( Next );
        syncSoloState();
    }
    App.registerWindow( this );
    const auto StCommandMgr = TyStCommandMgr::GetInstance();
    const auto StColorSchemeMgr = TyStColorSchemeMgr::GetInstance();
    const auto StFavoriteDirMgr = TyStFavoriteDirMgr::GetInstance();

    connect( StFavoriteDirMgr, &CFavoriteDirMgr::NotifyAppendCurrentPath, this, [this] {
        if( TyStCommandMgr::GetInstance()->GetMainUI() == this ) OnAddCurrentDirToFavorite();
    } );

    ui.menubar->setNativeMenuBar( true );

    StCommandMgr->SetMainUI( this );
    CommandScope Scope( App.Commands(), { App.Commands().For( this ) } );
    // 첫 창에서만 단축키 표를 다시 읽는다. 뒤에 만든 창의 명령에도 메뉴 글자와 말풍선을 채운다.
    if( !property( "hc.shortcutRevision" ).isValid() )
    {
        App.Commands().RefreshShortcutLabels();
        App.Commands().RefreshFunctionBar();
        if( auto* Ui = App.Commands().For( this )->Workspaces() ) Ui->Refresh();
    }

    // Use the row layout for the status/settings controls. QMenuBar's
    // corner geometry can lag behind their changing size hints.
    auto* HeaderActions = headerActions_ = ui.menubar->cornerWidget(Qt::TopRightCorner);
    ui.menubar->setCornerWidget(nullptr, Qt::TopRightCorner);
    HeaderActions->setParent(ui.menubar->parentWidget());
    ui.menubar->parentWidget()->layout()->addWidget(HeaderActions);
    HeaderActions->show();
    applyChromeMetrics();
    auto CanRestart=[Main = QPointer(this)]{ return Main && Main->canRestartForUpdate(); };
    update_ = hc::rules::BackgroundController::Instance()
        ? hc::update::UpdateController::Attach(this,CanRestart)
        : new hc::update::UpdateController(this,CanRestart);

    shlChangeNotify = App.Shell();
    connect(shlChangeNotify, &QSHChangeNotify::NetworkChanged, this, [this] {
        for (auto* Model : findChildren<CFSModel*>()) Model->NotifyNetworkChange();
    });
    connect(shlChangeNotify, &QSHChangeNotify::ComputerChanged, this, [this] {
        for (auto* Model : findChildren<CFSModel*>()) Model->NotifyComputerChange();
    });

    connect( shlChangeNotify, &QSHChangeNotify::OnDriveAdd, this, &QMainUI::OnDriveAdd );
    connect( shlChangeNotify, &QSHChangeNotify::OnDriveRemoved, this, &QMainUI::OnDriveRemoved );
    connect( shlChangeNotify, &QSHChangeNotify::OnMediaInserted, this, &QMainUI::OnMediaInserted );
    connect( shlChangeNotify, &QSHChangeNotify::OnMediaRemoved, this, &QMainUI::OnMediaRemoved );

    connect( StColorSchemeMgr, &CColorSchemeMgr::sigColorSchemeChanged, this, &QMainUI::OnColorSchemeChanged );

    // Track input in all panel descendants, including the path/search controls
    // and viewers. Focus outside the panels keeps the current command source.
    qApp->installEventFilter(this);
    qApp->installNativeEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) {
        if (State == Qt::ApplicationActive) requestInputFocusRestore();
    });
    applyActivePanel();

    auto& ColumnSettings = hc::settings::AppSettings();
    if (!App.Drafts() && !ColumnSettings.Editing()) {
        const auto Previous = ColumnSettings.Object();
        auto Columns = ColumnSettings.Read(hc::settings::Section::Columns).toObject();
        QHash<QString, QString> ResolvedFolders;
        // [] 로 읽으면 빈 항목이 생겨, 새로 설치했을 때 아래 이관이 이미 정해 둔 조건으로 본다.
        for (const auto& Value : Columns.value(hc::columns::AutoSelectionKey).toObject()["rules"].toArray()) {
            const auto Token = hc::shell::ParseFolderToken(Value.toObject()["path"].toString());
            if (!ResolvedFolders.contains(Token.token_) && Token.kind_ != hc::shell::FolderToken::Kind::None && Token.kind_ != hc::shell::FolderToken::Kind::Invalid)
                ResolvedFolders[Token.token_] = hc::shell::ResolveFolderToken(Token).path_;
        }
        // 다운로드 세트와 평면 폴더 기본 제공 세트는 각각 한 번만 이관한다.
        const bool Downloads = hc::columns::MigrateDownloadsColumnSet(Columns, hc::shell::ResolveKnownFolderPath(QUuid("{374DE290-123F-4565-9164-39C4925E467B}")), ResolvedFolders);
        const bool Flat = hc::columns::MigrateFlatColumnSets(Columns);
        const bool Recycle = hc::columns::MigrateRecycleColumnSet(Columns);
        const auto Tags = ColumnSettings.Read(hc::settings::Section::General).toObject()["tags"].toObject();
        const bool Audio = hc::meta::TagsEnabled(Tags) && hc::columns::MigrateAudioColumnSet(Columns);
        if (Downloads || Flat || Recycle || Audio) {
            if (!ColumnSettings.Put(hc::settings::Section::Columns, Columns) || !ColumnSettings.Commit()) ColumnSettings.Replace(Previous);
        }
    }
    workspaceLoaded_ = true;
    commandLine_->SetHistory(App.history_);
    if( !deferOpen_ ) openInitialPage();
    if (!workspaceWindowWarning_.isEmpty()) statusBar()->showMessage(workspaceWindowWarning_);
    else if (!session_.writable_) statusBar()->showMessage(tr("저장된 작업공간을 읽을 수 없어 원본을 보존합니다: %1").arg(session_.error_));
    else if (!session_.skipped_.isEmpty()) statusBar()->showMessage(tr("워크스페이스 %1개를 읽지 못했습니다. 저장된 값은 그대로 두었습니다.").arg(session_.skipped_.size()), 10000);

    // 이 뒤로 바뀐 것은 스스로 저장한다. 읽지 못하는 버전의 값은 덮지 않는다.
    App.startSession(this);
    writer_ = App.Writer();
    if (writer_) {
        connect(writer_.data(), &hc::workspace::SessionWriter::failed, this, [this](const QString& Error) {
            // 바꿀 때마다 다시 시도하므로 같은 까닭은 한 번만 알린다. 끝낼 때는 창으로 다시 알린다.
            if (std::exchange(saveError_, Error) == Error) return;
            statusBar()->showMessage(tr("작업공간을 저장하지 못했습니다. 기존 설정은 유지됩니다. %1").arg(SaveFailure(Error)), 10000);
        });
        connect(writer_.data(), &hc::workspace::SessionWriter::saved, this, [this] { if (!std::exchange(saveError_, {}).isEmpty()) statusBar()->clearMessage(); });
    }
    drafts_ = App.Drafts();
    if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) {
        // 문서 탭의 몫은 그쪽이 채운다.
        auto& Keeper = Bridge->Viewers()->keeper_;
        Keeper.hiding_ = [&App] { return App.closing_ && App.reason_ == CAppWindows::Reason::Tray; };
        Keeper.place_ = [&App](const QtViewerSurface* Surface) {
            return !App.Drafts() || (App.closing_ && App.reason_ == CAppWindows::Reason::Tray)
                ? std::function<void()>{} : App.Drafts()->Place(Surface);
        };
        Keeper.reveal_ = [&App](const QtViewerSurface* Surface) { if (App.Drafts()) App.Drafts()->Reveal(Surface); };
        Keeper.abandoned_ = [&App] { App.abandonClose(); };
        if (auto* Jobs = Bridge->FileJobs()) {
            Keeper.continues_ = [Jobs = QPointer(Jobs)] { return Jobs && Jobs->Draining(); };
            Jobs->stayed_ = [Host = QPointer(Bridge->Viewers())] { if (Host) Host->Abandon(); };
        }
    }
    drafts_->Queue();
}

bool QMainUI::KeepsSession() const
{
    return writer_ && hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["restoreWorkspace"]
        .toBool(hc::defaults::DefaultValue("general/restoreWorkspace").toBool());
}

namespace
{
QStringList ColumnKeys(const CPanelSet& Panels)
{
    QStringList Keys;
    for (const auto* Panel : Panels.Panels()) Keys.append(Panel->ColumnKey());
    return Keys;
}
QStringList FirstColumnKeys()
{
    QStringList Keys;
    for (const auto& Seat : CPanelSet::FirstSeats()) Keys.append(Seat.columnKey_);
    return Keys;
}
}

hc::workspace::State QMainUI::CaptureWorkspace() const
{
    hc::workspace::State State;
    State.defaults_ = session_.state_.defaults_;
    // 이 형식은 두 패널만 담는다. 패널 수가 다르면 SaveWorkspace 가 저장을 건너뛴다.
    if (const auto* First = panels_->At(0)) State.left_ = First->CaptureWorkspace();
    if (const auto* Second = panels_->At(1)) State.right_ = Second->CaptureWorkspace();
    State.commandHistory_ = commandLine_->history();
    State.activePane_ = panels_->IndexOf(panels_->Active()) == 1 ? 1 : 0;
    State.geometry_ = solo_->Fullscreen().WindowGeometry(); State.layout_ = panels_->Tree()->SaveSplitter();
    State.solo_ = solo_->Capture();
    // 자리를 바꾼 패널은 자기 열 설정을 쓴다. 처음 순서와 다를 때만 적는다.
    if (const auto Keys = ColumnKeys(*panels_); Keys != FirstColumnKeys()) State.solo_["columnKeys"] = QJsonArray::fromStringList(Keys);
    return State;
}

void QMainUI::RestoreWorkspace(const hc::workspace::State& State)
{
    if (restoreWindowState(State)) restoreWorkspacePanels(State);
}

bool QMainUI::restoreWindowState(const hc::workspace::State& State)
{
    workspaceWindowWarning_.clear();
    // 저장된 나눔 비율은 모두 보이는 화면의 것이다. 거기서 되돌린 뒤 단독 모드로 들어간다.
    solo_->ShowBoth();
    if (!State.geometry_.isEmpty() && !hc::ui::RestoreWindowGeometry(*this, State.geometry_))
        workspaceWindowWarning_ = tr("저장된 창 위치가 올바르지 않아 기본 위치를 사용합니다.");
    // Hidden widgets have not received their first resize/layout pass yet.
    // Give the panel tree the restored client width before it distributes sizes.
    if (layout()) layout()->activate();
    if (ui.centralwidget->layout()) ui.centralwidget->layout()->activate();
    // 이 형식은 좌우 두 패널만 담는다. 그 모양으로 바꾸지 못했으면 있는 탭을 덮지 않는다.
    if ((panels_->Count() != 2 || !panels_->Tree()->IsSideBySide()) && !panels_->Arrange(hc::workspace::PanelLayout::Preset::SideBySide)) {
        workspaceWindowWarning_ = tr("닫지 못한 탭이 있어 저장된 탭을 되살리지 않았습니다.");
        statusBar()->showMessage(workspaceWindowWarning_);
        return false;
    }
    auto Keys = State.solo_["columnKeys"].toVariant().toStringList();
    if (Keys.isEmpty()) Keys = FirstColumnKeys();
    // 저장한 왼쪽 탭은 첫째 패널에 되살린다. 그 자리의 열 설정을 쓰던 패널을 먼저 데려온다.
    if (const auto Now = ColumnKeys(*panels_); Now.size() == 2 && Now != Keys) {
        if (Keys == QStringList{Now[1], Now[0]}) panels_->Exchange(panels_->At(0), panels_->At(1));
        // 나눴다가 처음 패널을 닫고 저장했으면 둘 중 하나는 새로 만든 키다.
        else if (Keys.size() == 2 && Keys[0] != Keys[1] && !Keys.contains(QString{}))
            for (const int Index : {0, 1}) panels_->At(Index)->SetIdentity(panels_->At(Index)->Id(), Keys[Index]);
    }
    if (!State.layout_.isEmpty() && !panels_->Tree()->RestoreSplitter(State.layout_))
        workspaceWindowWarning_ = tr("저장된 패널 배치가 올바르지 않아 기본 배치를 사용합니다.");
    setActivePanel(panels_->At(State.activePane_));
    solo_->Restore(State.solo_);
    if (!workspaceWindowWarning_.isEmpty()) statusBar()->showMessage(workspaceWindowWarning_);
    return true;
}

void QMainUI::restoreWorkspacePanels(const hc::workspace::State& State)
{
    commandLine_->SetHistory(State.commandHistory_);
    if (workspaceLoaded_) Windows().setHistory(commandLine_->history());
    auto* Active = panels_->At(State.activePane_);
    setActivePanel(Active);
    // Dispatch the command source's listing first, with its final pane size.
    for (const int Index : {State.activePane_, 1 - State.activePane_})
        if (auto* Panel = panels_->At(Index)) Panel->RestoreWorkspace(Index ? State.right_ : State.left_, State.defaults_);
    setActivePanel(Active);
    if (auto* Panel = panels_->Active()) { Panel->SetFocusView(Panel->CurrentTabIndex()); emit Panel->sig_NotifyPanelActivated(); }
}

bool QMainUI::SaveWorkspace( QDeadlineTimer Until )
{
    if (!workspaceLoaded_ || !writer_) return false;
    hc::startup::Span Trace("workspace.save");
    writer_->Changed();
    if (!writer_->FlushNow(Until)) return false;
    // 파일은 작업 스레드가 따로 쓴다. 이 프로세스에서 창을 다시 만들 때 읽을 값을 맞춘다.
    hc::settings::WorkspaceSettings().Reload();
    return true;
}

CmpPanel* QMainUI::retrieveSrcPanel() const
{
    return panels_ ? panels_->Active() : nullptr;
}

CmpPanel* QMainUI::retrieveDstPanel() const
{
    return panels_ ? panels_->Target() : nullptr;
}

void QMainUI::refreshCommandHelp()
{
    const auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    const auto Candidates = hc::ui::EffectiveCommandLineShortcuts(Overrides).keys();
    QStringList Run, Keep;
    for (const auto Key : Candidates) {
        const QKeyEvent Event(QEvent::KeyPress, Key.key(), Key.keyboardModifiers());
        const auto Id = hc::ui::CommandLineShortcut(Event, Overrides);
        const auto Label = QKeySequence(Key).toString(QKeySequence::NativeText);
        if (Id == "hc.commandLine.execute") Run.append(Label);
        if (Id == "hc.commandLine.keepOpen") Keep.append(Label);
    }
    Run.removeDuplicates(); Keep.removeDuplicates(); Run.sort(); Keep.sort();
    const auto None = tr("단축키 없음");
    commandLine_->lineEdit()->setPlaceholderText(tr("명령 입력 — %1 실행 · %2 창 유지 · Ctrl+↓ 기록")
        .arg(Run.isEmpty() ? None : Run.join(", "), Keep.isEmpty() ? None : Keep.join(", ")));
    commandLine_->setToolTip(tr("외부 명령은 별도 창에서 독립 실행합니다. cmd는 셸 하나를 열고 명시한 /C·/K 옵션을 따릅니다. Ctrl+C는 입력 텍스트를 복사합니다."));
}

void QMainUI::updateCommandLinePrompt(const QString& Path)
{
    if (hc::git::IsGit(Path)) {
        const auto* Panel = retrieveSrcPanel();
        updateCommandLinePrompt(Panel && Panel->Git() ? Panel->Git()->WorkingDirectory() : QString{});
        return;
    }
    commandLine_->setPrompt(Path);
    auto* Prompt = commandLine_->findChild<QLabel*>();
    if (!Prompt) return;
    constexpr int MaximumWidth = 240;
    const auto At = hc::remote::panel::IsRemote(Path) ? hc::remote::panel::ParsePath(Path) : std::nullopt;
    const auto Remote = At ? hc::remote::panel::Prompt(*At, hc::settings::AppSettings().CommittedObject()["connections"].toObject()) : QString();
    const auto Shown = [&](int Limit) { return At ? hc::ui::ShortenedPrompt(Remote, Limit) : hc::ui::CommandLinePrompt(Path, Limit); };
    auto Text = Shown(36);
    for (int Limit = 35; Limit >= 8 && Prompt->fontMetrics().horizontalAdvance(Text) > MaximumWidth; --Limit) Text = Shown(Limit);
    Prompt->setMaximumWidth(MaximumWidth);
    Prompt->setText(Text);
    Prompt->setAccessibleName(Path);
    // setPrompt() keeps the original full path in the label tooltip.
}

void QMainUI::ActivateCommandLine()
{
    commandLine_->show();
    commandLine_->lineEdit()->setFocus(Qt::ShortcutFocusReason);
}

void QMainUI::SubmitCommandLine(bool KeepOpen)
{
    const auto Command = commandLine_->lineEdit()->text().trimmed();
    if (Command.isEmpty()) return;
    auto History = commandLine_->history(); History.removeAll(Command); History.prepend(Command);
    commandLine_->SetHistory(History);
    commandLine_->lineEdit()->clear();
    executeCommandLine(Command, KeepOpen);
}

void QMainUI::executeCommandLine(const QString& Command, bool KeepOpen)
{
    if (workspaceLoaded_) Windows().setHistory(commandLine_->history());
    auto* Panel = retrieveSrcPanel(); if (!Panel) return;
    if (Command.startsWith("hc.") || Command.startsWith("cm_")) {
        if (!TyStCommandMgr::GetInstance()->Bridge()->ExecuteFrom(this, Command))
            statusBar()->showMessage(tr("등록되지 않은 명령: %1").arg(Command));
        return;
    }
    if (Panel->CurrentTabIndex() < 0) return;
    if (Panel->Terminal()) { runInTerminal(Command); return; }
    if (Panel->RunInPlugin(Command)) return;
    const auto State = Panel->CaptureWorkspace(Panel->CurrentTabIndex());
    if (State.tabs_.isEmpty()) return;
    auto Location = State.tabs_.front().location_;
    const auto Folder = Panel->CommandLinePath(&Location);
    if (Folder.isEmpty() && (Panel->Document() || State.tabs_.front().provider_ == "hc.document")) {
        statusBar()->showMessage(tr("문서가 있는 폴더를 확인할 수 없습니다."), 8000);
        return;
    }
    const bool Remote = hc::remote::panel::IsRemote(Location);
    if (Command.compare("cd", Qt::CaseInsensitive) == 0) { statusBar()->showMessage(hc::git::IsGit(Folder) ? hc::ui::GitDisplay(Folder) : hc::remote::panel::Readable(Folder)); return; }
    if (Command.startsWith("cd ", Qt::CaseInsensitive) && !hc::ui::commandLine::HasShellSyntax(Command)) {
        auto Path = Command.mid(3).trimmed();
        if (Path.startsWith("/d ", Qt::CaseInsensitive)) Path = Path.mid(3).trimmed();
        if (Path.startsWith('"') && Path.endsWith('"')) Path = Path.mid(1, Path.size() - 2);
        if (Path.isEmpty()) { statusBar()->showMessage(tr("이동할 경로를 입력하십시오.")); return; }
        if (hc::git::IsGit(Path)) { Panel->ChangeCurrentPath(Path, {}); return; }
        if (Remote && !hc::remote::panel::IsRemote(Path)) {
            const auto Target = hc::remote::panel::Within(Location, Path, hc::settings::AppSettings().CommittedObject()["connections"].toObject());
            if (!Target) { statusBar()->showMessage(tr("이동할 경로를 확인하십시오: %1").arg(Path)); return; }
            Path = hc::remote::panel::Path(*Target);
        }
        if ((Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb) && !hc::remote::panel::IsRemote(Path) && QDir::isRelativePath(Path)) Path = QDir(Folder).absoluteFilePath(Path);
        Panel->ChangeCurrentPath(Path, {}); return;
    }
    if (Remote && (holdPeerCommand(Command) || runInTerminal(Command))) return;
    const auto Work = hc::git::IsGit(Location) ? Panel->Git()->WorkingDirectory() : QString{};
    if (Work.isEmpty() && Location.kind_ != hc::storage::LocatorKind::Local && Location.kind_ != hc::storage::LocatorKind::Smb) {
        statusBar()->showMessage(tr("외부 명령은 로컬 폴더에서 실행할 수 있습니다. 현재 위치: %1").arg((hc::git::IsGit(Folder) ? hc::ui::GitDisplay(Folder) : hc::remote::panel::IsRemote(Folder) ? Folder : QDir::toNativeSeparators(Folder)))); return;
    }
    const auto Directory = Work.isEmpty() ? Folder : Work;
    const auto Error = hc::ui::commandLine::Launch(hc::ui::commandLine::Plan(Command, Directory, KeepOpen), Directory);
    statusBar()->showMessage(Error.isEmpty() ? tr("외부 실행 · %1 · %2").arg(QDir::toNativeSeparators(Directory), Command) : Error, 10000);
}

// Launching a second process opens folders; it never executes arbitrary commands.
int QMainUI::ActiveTabCount() const
{
    const auto* Panel = retrieveSrcPanel();
    return Panel ? Panel->TabCount() : 0;
}

void QMainUI::ShowSearchSettings(const QString& Page)
{
    if (Page == "addPc") {
        if (auto* Panel = retrieveSrcPanel(); Panel && !QApplication::activeModalWidget()) Panel->AddPeerComputer();
        return;
    }
    if (Page != "fileIndex" && Page != "theme" && Page != "tabs" && Page != "git" && Page != "workspaces") return;
    QMainOpts Dialog(this);
    if (auto* Panel = retrieveSrcPanel())
        Dialog.SetListView(qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())));
    Dialog.ShowSearchPage(Page);
    Dialog.exec();
}

bool QMainUI::OpenStartupPaths(const QJsonArray& Paths)
{
    if (QApplication::activeModalWidget()) return false;
    // 다른 프로그램은 왼쪽 · 오른쪽으로 부탁한다. 첫째와 둘째 패널이고, 하나뿐이면 둘 다 그 패널이다.
    auto* Left = panels_->At(0); auto* Right = panels_->Count() > 1 ? panels_->At(1) : Left;
    auto* Active = panels_->Active() == panels_->Temporary() ? panels_->Target() : panels_->Active();
    if (!Active) Active = Left;
    if (!Left || !Right) return false;
    const auto Where = [&](const QString& Side) { return Side == "left" ? Left : Side == "right" ? Right : Active; };
    QHash<CmpPanel*, int> Tabs;
    for (const auto& Value : Paths) {
        const auto Item = Value.toObject();
        const auto Side = Item["side"].toString();
        const auto Folder = Item["path"].toString();
        const bool Known = hc::git::ParseLocation(Folder).has_value() || hc::settings::PeerFolder(Folder) || hc::settings::AbsoluteFolder(Folder);
        if (Item.contains("cursor") && (!Known || !hc::settings::ChildName(Item["cursor"].toString()))) return false;
        if (Item.contains("newTab") && (!Known || !Item["newTab"].isBool())) return false;
        if (!Item["newTab"].toBool(true)) continue;
        auto* Panel = Where(Side);
        if (Panel->TabCount() + ++Tabs[Panel] > CmpPanel::MaxTabs) return false;
    }
    for (const auto& Value : Paths) {
        const auto Record = Value.toObject(); const auto Side = Record["side"].toString();
        auto* Panel = Where(Side);
        if (Record["newTab"].toBool(true)) Panel->AddTab();
        const auto Folder = Record["path"].toString();
        const auto Cursor = Record["cursor"].toString();
        if (Cursor.isEmpty()) Panel->ChangeCurrentPath(Folder, {});
        else if (!hc::settings::PeerFolder(Folder)) Panel->RevealFile(QDir(Folder).filePath(Cursor));
        else if (const auto File = hc::remote::Child(*hc::remote::Parse(Folder), Cursor.toUtf8())) Panel->RevealFile(hc::remote::Uri(*File));
        else Panel->ChangeCurrentPath(Folder, {});
    }
    if (isMinimized()) showNormal(); else show();
    raise(); activateWindow();
    return true;
}
