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
#include "UniqueLibs/columnAutoSelection.hpp"
#include "commonLibs/columns/flatProfile.hpp"
#include "commonLibs/columns/columnProfileStorage.hpp"
#include "UniqueLibs/qtitanColumnAdapter.hpp"
#include "commonLibs/Qt/windowGeometry.hpp"

#include "colorSchemeMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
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
#include "soloMode.hpp"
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

QMainUI::QMainUI( QWidget* parent, Qt::WindowFlags flags )
    : QMainWindow( parent, flags )
{
    ui.setupUi( this );
    applyFonts(TyStColorSchemeMgr::GetInstance()->Current());
    ui.verticalLayout->setContentsMargins(4, 4, 4, 0);
    ui.verticalLayout->setSpacing(2);
    ui.splitter->setChildrenCollapsible(false);
    auto* Header = new QWidget(this); auto* HeaderLayout = new QVBoxLayout(Header);
    HeaderLayout->setContentsMargins(0, 0, 0, 0); HeaderLayout->setSpacing(0);
    HeaderLayout->addWidget(new fm::ui::WindowChrome(this, Header));
    // Caption clicks must keep the input widget, just like native title buttons.
    // Retain keyboard access to the custom caption controls through Tab.
    for (const auto* Name : {"fm.window.minimize", "fm.window.maximize", "fm.window.close"})
        if (auto* Button = Header->findChild<QToolButton*>(Name)) Button->setFocusPolicy(Qt::TabFocus);
    auto* MenuRow = new QWidget(Header); MenuRow->setObjectName("hc.menuRow");
    auto* MenuLayout = new QHBoxLayout(MenuRow);
    MenuLayout->setContentsMargins(0, 0, 0, 0); MenuLayout->setSpacing(4);
    // 종이색 HC 메뉴 · 도구 줄(시안 .mrow)은 메뉴 사이 8 — Editor · Viewer · Compare 메뉴 줄(간격 0)과 다르다.
    ui.menubar->setProperty(fm::style::props::kMenuBarItemSpacing, 8);
    ui.menubar->setParent(MenuRow); MenuLayout->addWidget(ui.menubar, 1);
    HeaderLayout->addWidget(MenuRow);
    setMenuWidget(Header);
    ui.frame_2->hide();
    commandLine_ = new fm::ui::CommandLine(ui.centralwidget); commandLine_->setObjectName("hc.commandLine");
    ui.verticalLayout->addWidget(commandLine_);
    commandLine_->setVisible(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
    connect(commandLine_, &fm::ui::CommandLine::commandEntered, this, [this](const QString& Command) { executeCommandLine(Command, false); });
    connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &QMainUI::syncCommandLine);
    refreshCommandHelp();
    initializeTerminals();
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
    ui.splitter->setSizes({1, 1});
    initializeSolo();
    initializeTabs();

    // Restore the native window and splitter before the caller's first show().
    // Panel tabs still start in initialize(), after commands and signals exist.
    workspace_ = hc::workspace::Load(hc::settings::WorkspaceSettings());
    restoreWorkspaceOnStartup_ = workspace_.exists_ && workspace_.writable_
        && hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["restoreWorkspace"]
            .toBool(hc::defaults::DefaultValue("general/restoreWorkspace").toBool());
    if (restoreWorkspaceOnStartup_) restoreWindowState(workspace_.state_);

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
    Status->setMinimumHeight(Paper ? 24 : 0);
    Status->setMaximumHeight(Paper ? 24 : QWIDGETSIZE_MAX);
}

void QMainUI::changeEvent( QEvent* Event )
{
    QMainWindow::changeEvent(Event);
    if (Event->type() == QEvent::WindowStateChange) {
        updateWindowFrame();
        if (isMinimized() && !static_cast<QWindowStateChangeEvent*>(Event)->oldState().testFlag(Qt::WindowMinimized))
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->MinimizeVideo();
    }
}

void QMainUI::requestInputFocusRestore(bool Activating)
{
    // Capture the command source before Qt restores its previous focus widget.
    if (Activating && !activationFocusPanel_) activationFocusPanel_ = retrieveSrcPanel();
    if (inputFocusRestorePending_) return;
    inputFocusRestorePending_ = true;
    QTimer::singleShot(0, this, [this] { inputFocusRestorePending_ = false; restoreInputFocus(); });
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
    if (!isVisible() || isMinimized() || !isEnabled() || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
    const auto Root = reinterpret_cast<HWND>(winId());
    // Recover input only when Windows already has HC in front. Never activate
    // HC over another application or one of its still-open command windows.
    if (GetForegroundWindow() != Root) return;
    // Console exit and repeated native activation can leave Qt inactive even
    // though Windows already returned HC to the foreground. setFocus alone
    // only remembers the input widget while Qt still considers us inactive.
    if (QApplication::activeWindow() != this) QApplication::setActiveWindow(this);
    if (GetActiveWindow() != Root) SetActiveWindow(Root);
    const auto Current = QApplication::focusWidget();
    const auto Native = GetFocus();
    const bool CurrentValid = Current && Current != this && Current->window() == this && Current->isVisible() && Current->isEnabled();
    auto* Panel = std::exchange(activationFocusPanel_, nullptr);
    if (fileInputPanel_ && !fileInputWindow_) {
        auto* Source = std::exchange(fileInputPanel_, nullptr);
        if (qobject_cast<CGridView*>(Source->GetFocusView(Source->CurrentTabIndex()))) Panel = Source;
    }
    auto* View = Panel ? Panel->GetFocusView(Panel->CurrentTabIndex()) : nullptr;
    const bool SystemInput = View && (View->GetViewMode() == CViewT::VM_SYSTEM || View->GetViewMode() == CViewT::VM_DETAIL);
    const auto* Quick = qobject_cast<CQuickView*>(View);
    if (Panel && !SystemInput && !qobject_cast<CGridView*>(View) && !(Quick && Quick->HasVideo())) {
        // A passive file preview returns keyboard navigation to the file list.
        auto* Other = Panel == ui.cmpLeftPanel ? ui.cmpRightPanel : ui.cmpLeftPanel;
        auto* Files = qobject_cast<CGridView*>(Other->GetFocusView(Other->CurrentTabIndex()));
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
        if (Panel != retrieveSrcPanel()) setActivePanel(Panel == ui.cmpRightPanel ? 1 : 0);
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
    ui.cmpLeftPanel->RefreshVolumeList(); ui.cmpRightPanel->RefreshVolumeList();
}

void QMainUI::OnDriveRemoved( const QString& Root )
{
    ui.cmpLeftPanel->NotifyDriveRemoved(Root); ui.cmpRightPanel->NotifyDriveRemoved(Root);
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
    commandLine_->setVisible(General["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
    if (auto* Bar = findChild<QWidget*>("hc.functionBar")) Bar->setVisible(General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
    ui.cmpLeftPanel->OnColorSchemeChanged( ColorScheme );
    ui.cmpRightPanel->OnColorSchemeChanged( ColorScheme );
}

////////////////////////////////////////////////////////////////////////////
/// 명령 핸들러

DEFINE_HC_COMMAND( QMainUI, TabNew )
{
    // 탭을 추가하면서 Qt 가 자동적으로 엉뚱한 곳으로 포커스를 옮기는 행동이 일어날 때가 있다. 이에 대해 보정한다. 
    const auto Prev = currentPanelIndex;
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->AddTab();
    setActivePanel(Prev);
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
    const auto Prev = currentPanelIndex;
    const auto Pane = retrieveSrcPanel();
    Q_ASSERT( Pane != nullptr );
    if( Pane == nullptr )
        return;

    Pane->CloseTab();
    setActivePanel(Prev);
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
    activatePanel( 1 - currentPanelIndex );
}

void QMainUI::activatePanel( int Index )
{
    Index = Index == 1 ? 1 : 0;
    auto* Panel = Index ? ui.cmpRightPanel : ui.cmpLeftPanel;
    // 숨은 패널은 포커스를 받지 못한다. 먼저 활성으로 바꾸면 단독 모드가 그 패널을 보인다.
    if( solo_ && solo_->IsHidden( Panel ) ) setActivePanel( Index );
    Panel->setFocus( Qt::MouseFocusReason );
    Panel->SetFocusView( Panel->CurrentTabIndex() );
    setActivePanel( Index );
}

// 패널을 다시 만들지 않고 나눔 칸 안의 순서와 이름만 바꾼다. 탭 · 선택 · 스크롤 · 재생 · 터미널과 미리 보기가 따라가는
// 목록의 짝은 패널이 들고 있어 그대로 따라온다. '왼쪽 · 오른쪽'을 뜻하는 명령은 이름과 ui 포인터로 패널을 찾는다.
bool QMainUI::SwapPanels()
{
    if( !solo_ || !solo_->CanExchange() ) return false;
    std::swap( ui.cmpLeftPanel, ui.cmpRightPanel );
    ui.cmpLeftPanel->SetSide( true );
    ui.cmpRightPanel->SetSide( false );
    for( auto* Detail : findChildren<hc::tag::TagDetailView*>() ) Detail->ShowSource();
    // 쓰던 패널에 계속 입력한다. 바뀐 것은 그 패널의 순번뿐이다.
    currentPanelIndex = 1 - currentPanelIndex;
    solo_->ExchangePanels();
    auto&      Settings = hc::settings::AppSettings();
    const auto Previous = Settings.Object();
    const auto Columns = Settings.Read( hc::settings::Section::Columns ).toObject();
    if( const auto Next = hc::columns::ExchangePanes( Columns ); Next != Columns )
    {
        if( !Settings.Put( hc::settings::Section::Columns, Next ) || !Settings.Commit() ) Settings.Replace( Previous );
        else for( auto* Grid : findChildren<CGridView*>() ) Grid->ColumnWidths()->Reload();
    }
    workspaceSaveTimer_.start();
    return true;
}

void QMainUI::initializeSolo()
{
    solo_ = new CSoloMode( this, ui.splitter, ui.cmpLeftPanel, ui.cmpRightPanel );
    for( auto* Panel : { ui.cmpLeftPanel, ui.cmpRightPanel } )
        connect( Panel, &CmpPanel::sigContentChanged, solo_, [this, Panel] { solo_->ContentChanged( Panel ); } );
    connect( solo_, &CSoloMode::panelRequested, this, &QMainUI::activatePanel );
    connect( solo_, &CSoloMode::switchRequested, this, [this] { PanelSwitch( {} ); } );
    connect( solo_, &CSoloMode::detailRequested, this, [this]( QWidget* Source ) {
        auto* Panel = retrieveSrcPanel();
        if( auto* Tags = qobject_cast<hc::tag::TagView*>( Source ) ) emit Panel->sigTagDetailRequested( Tags, true );
        else if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->ExecuteCommand( "hc.viewer.quick" );
    } );
    auto* State = new QLabel( statusBar() );
    State->setObjectName( "hc.soloState" );
    // 위의 명령 줄·기능 키 막대와 왼쪽 끝을 맞춘다.
    State->setContentsMargins( 10, 0, 0, 0 );
    statusBar()->addWidget( State, 1 );
    // 상태 줄이 접힌 동안(전체 화면) 온 메시지는 라벨을 스스로 밀어내지 못한다. 다시 펼쳤을 때 두 글이 겹치지 않게 여기서 감춘다.
    connect( statusBar(), &QStatusBar::messageChanged, State, [State]( const QString& Text ) { State->setVisible( Text.isEmpty() ); } );
    connect( &solo_->Fullscreen(), &CPreviewFullscreen::activeChanged, this, &QMainUI::applyChromeMetrics );
    const auto Update = [this, State] {
        State->setText( solo_->StatusText() );
        if( isVisible() ) syncWindowTitle();
    };
    connect( solo_, &CSoloMode::changed, this, Update );
    connect( this, &QMainUI::sigActivePanelChanged, State, Update );
    Update();
}

void QMainUI::initializeTabs()
{
    tabs_ = new CTabManager( this, solo_, ui.cmpLeftPanel, ui.cmpRightPanel, [this] { return retrieveSrcPanel(); } );
    connect( tabs_, &CTabManager::panelRequested, this, [this]( int Index ) {
        // 메뉴나 팝업이 닫히면서 돌아오는 포커스 복구가 이 요청을 되돌리지 않게 한다.
        KeepInputFocus();
        activatePanel( Index );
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

void QMainUI::oo_notifyCurrentDirectory( const QString& )
{
    const auto* Panel = qobject_cast<CmpPanel*>(sender());
    if (Panel && Panel != retrieveSrcPanel()) return;
    syncCommandLine();
    syncPeerCommandLine();
    syncWindowTitle();
}

void QMainUI::setActivePanel(int Index)
{
    Index = Index == 1 ? 1 : 0;
    if (currentPanelIndex == Index && ui.cmpLeftPanel->property("hc.activePanel").isValid()) return;
    currentPanelIndex = Index;
    ui.cmpLeftPanel->setActivePanel(currentPanelIndex == 0);
    ui.cmpRightPanel->setActivePanel(currentPanelIndex == 1);
    auto* Panel = currentPanelIndex ? ui.cmpRightPanel : ui.cmpLeftPanel;
    // 단독 모드면 화면을 쓰는 패널도 여기서 바뀐다.
    if (solo_) solo_->SetCurrentPanel(currentPanelIndex);
    syncCommandLine();
    syncPeerCommandLine();
    syncWindowTitle();
    emit sigActivePanelChanged(Panel);
}

void QMainUI::oo_notifyPanelActivated()
{
    const auto Sender = qobject_cast< CmpPanel* >( sender() );

    if( Sender == ui.cmpLeftPanel )
    {
        qDebug() << __FUNCTION__ << " : " << "왼쪽 패널 활성화";
        setActivePanel(0);
    }
    else if( Sender == ui.cmpRightPanel )
    {
        qDebug() << __FUNCTION__ << " : " << "오른쪽 패널 활성화";
        setActivePanel(1);
    }
}

bool QMainUI::eventFilter( QObject* Object, QEvent* Event )
{
    if (Event->type()==QEvent::ShortcutOverride || Event->type()==QEvent::KeyPress) {
        auto* Key=static_cast<QKeyEvent*>(Event);
        if (auto* Target=qobject_cast<QWidget*>(Object); Target && Target->window()==this && Target==QApplication::focusWidget()) {
            for (auto* Panel : {ui.cmpLeftPanel,ui.cmpRightPanel}) {
                if (!Panel || !Panel->isAncestorOf(Target)) continue;
                auto* Detail=Panel->TagDetail();
                if (Detail && Target!=Detail && !Detail->isAncestorOf(Target)) continue;
                auto* Tags=Detail ? Detail->Source() : Panel->TagEditor();
                if (Tags && Tags->HandleKey(Target,Key,Detail!=nullptr)) return true;
            }
        }
        if (Key->key()==Qt::Key_F5 || Key->key()==Qt::Key_F6 || Key->key()==Qt::Key_F8) {
            auto* Widget=qobject_cast<QWidget*>(Object);
            for (auto* Panel : {ui.cmpLeftPanel,ui.cmpRightPanel}) {
                if (Widget && Panel && Panel->isAncestorOf(Widget) && (Panel->TagEditor() || Panel->TagDetail())) {
                    Event->accept();
                    return true;
                }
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
            for (auto* Panel : {ui.cmpLeftPanel, ui.cmpRightPanel}) if (Panel && Panel->Git()) Panel->Git()->Refresh();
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
            QTimer::singleShot(50, this, [this] {
                if (fileInputPanel_ && !fileInputWindow_) requestInputFocusRestore();
            });
        }
    }
    if (Widget && Widget->window() == this && (Event->type() == QEvent::MouseButtonPress
        || Event->type() == QEvent::KeyPress || Event->type() == QEvent::InputMethod)) {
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
                if (Event->type() == QEvent::KeyPress) Commands->ProcessKeyPressEvent(Key, {});
                Key->accept();
                return true;
            }
        }
    }
    if (Event->type() == QEvent::MouseButtonPress && Widget && Widget->window() == this) {
        auto* Panel = Widget == ui.cmpLeftPanel || ui.cmpLeftPanel->isAncestorOf(Widget) ? ui.cmpLeftPanel
            : Widget == ui.cmpRightPanel || ui.cmpRightPanel->isAncestorOf(Widget) ? ui.cmpRightPanel : nullptr;
        if (Panel) {
            // A click that activates the window can explicitly choose the other pane.
            if (activationFocusPanel_) activationFocusPanel_ = Panel;
            const auto Button = static_cast<QMouseEvent*>(Event)->button();
            if (Button == Qt::LeftButton || Button == Qt::RightButton)
                if (const auto Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->FileJobs())
                    Bridge->FileJobs()->Background();
        }
    }
    if (Event->type() == QEvent::FocusIn) {
        if (Widget && Widget != this && Widget->window() == this) {
            // Qt's activation fallback is not a user request to switch input.
            const auto Reason = static_cast<QFocusEvent*>(Event)->reason();
            if (Reason != Qt::ActiveWindowFocusReason || !lastInputFocus_) lastInputFocus_ = Widget;
        }
        if (Widget && Widget->window() == this) {
            if (Widget == ui.cmpLeftPanel || ui.cmpLeftPanel->isAncestorOf(Widget)) setActivePanel(0);
            else if (Widget == ui.cmpRightPanel || ui.cmpRightPanel->isAncestorOf(Widget)) setActivePanel(1);
        }
    }
    if ((Event->type() == QEvent::FocusOut && Widget && Widget->window() == this)
        || (Event->type() == QEvent::Hide && OwnedWindow))
        requestInputFocusRestore();
    return QMainWindow::eventFilter(Object, Event);
}

bool QMainUI::RequestExit()
{
    QScopedValueRollback<bool> Exiting(exiting_, true);
    if (close()) return true;

    // Only a viewer drain defers exit. A rejected save or confirmation must not affect the next X.
    if (property("hc.viewer.closePending").toBool())
        if (auto* Host = dynamic_cast<QtViewerHost*>(findChild<QObject*>("hc.viewer.host", Qt::FindDirectChildrenOnly)))
            Host->retryClose_ = [this] {
                if (update_ && update_->RestartRequested()) { close(); return; }
                // A hidden tray window cannot trigger lastWindowClosed.
                if (RequestExit()) qApp->quit();
            };
    return false;
}

void QMainUI::closeEvent( QCloseEvent* Event )
{
    const bool Updating = update_ && update_->RestartRequested();
    auto* Background=hc::rules::BackgroundController::Instance();
    if (!Updating && exiting_ && Background && !Background->ConfirmExit(this)) { Event->ignore(); return; }
    if (!Updating && !exiting_ && Background && Background->HideToTray()) {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->HideVideoToTray();
        qApp->setQuitOnLastWindowClosed(false);
        Event->ignore();
        hide();
        return;
    }
    if (Updating && !canRestartForUpdate()) { Event->ignore(); return; }
    if (!ui.cmpLeftPanel->RequestCloseTags() || !ui.cmpRightPanel->RequestCloseTags()) { Event->ignore(); return; }
    if (const auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Comics() && !Bridge->Comics()->RequestClose()) { Event->ignore(); return; }
    if (workspaceLoaded_ && workspace_.writable_ && !SaveWorkspace())
    {
        hc::ui::MessageDialog::warning(this, tr("작업공간 저장"), tr("작업공간을 저장하지 못했습니다. 기존 설정은 유지됩니다.\n%1").arg(workspace_.error_));
        if (Updating) { Event->ignore(); return; }
    }

    if (Updating && Background) Background->Stop();
    if (Updating && !update_->LaunchPending()) {
        if (Background) Background->Restore();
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

void QMainUI::initialize()
{
    hc::startup::Span Trace("workspace.initialize");
    const auto StCommandMgr = TyStCommandMgr::GetInstance();
    const auto StColorSchemeMgr = TyStColorSchemeMgr::GetInstance();
    const auto StFavoriteDirMgr = TyStFavoriteDirMgr::GetInstance();

    connect( StFavoriteDirMgr, &CFavoriteDirMgr::NotifyAppendCurrentPath, this, &QMainUI::OnAddCurrentDirToFavorite );

    ui.menubar->setNativeMenuBar( true );

    StCommandMgr->SetMainUI( this );

    // Use the row layout for the status/settings controls. QMenuBar's
    // corner geometry can lag behind their changing size hints.
    auto* HeaderActions = ui.menubar->cornerWidget(Qt::TopRightCorner);
    ui.menubar->setCornerWidget(nullptr, Qt::TopRightCorner);
    HeaderActions->setParent(ui.menubar->parentWidget());
    ui.menubar->parentWidget()->layout()->addWidget(HeaderActions);
    HeaderActions->show();
    applyChromeMetrics();
    auto CanRestart=[this]{ return canRestartForUpdate(); };
    update_ = hc::rules::BackgroundController::Instance()
        ? hc::update::UpdateController::Attach(this,CanRestart)
        : new hc::update::UpdateController(this,CanRestart);

    shlChangeNotify = new QSHChangeNotify(this);
    shlChangeNotify->hide();
    connect(shlChangeNotify, &QSHChangeNotify::NetworkChanged, this, [this] {
        for (auto* Model : findChildren<CFSModel*>()) Model->NotifyNetworkChange();
    });
    connect(shlChangeNotify, &QSHChangeNotify::ComputerChanged, this, [this] {
        for (auto* Model : findChildren<CFSModel*>()) Model->NotifyComputerChange();
    });
    shlChangeNotify->StartWatching();

    connect( shlChangeNotify, &QSHChangeNotify::OnDriveAdd, this, &QMainUI::OnDriveAdd );
    connect( shlChangeNotify, &QSHChangeNotify::OnDriveRemoved, this, &QMainUI::OnDriveRemoved );
    connect( shlChangeNotify, &QSHChangeNotify::OnMediaInserted, this, &QMainUI::OnMediaInserted );
    connect( shlChangeNotify, &QSHChangeNotify::OnMediaRemoved, this, &QMainUI::OnMediaRemoved );

    connect( StColorSchemeMgr, &CColorSchemeMgr::sigColorSchemeChanged, this, &QMainUI::OnColorSchemeChanged );

    connect( ui.cmpLeftPanel, &CmpPanel::sig_NotifyCurrentDirectory, this, &QMainUI::oo_notifyCurrentDirectory );
    connect( ui.cmpRightPanel, &CmpPanel::sig_NotifyCurrentDirectory, this, &QMainUI::oo_notifyCurrentDirectory );
    connect(ui.cmpLeftPanel,&CmpPanel::sigTagDetailRequested,ui.cmpRightPanel,&CmpPanel::ToggleTagDetail);
    connect(ui.cmpRightPanel,&CmpPanel::sigTagDetailRequested,ui.cmpLeftPanel,&CmpPanel::ToggleTagDetail);
    connect( ui.cmpLeftPanel, &CmpPanel::sig_NotifyPanelActivated, this, &QMainUI::oo_notifyPanelActivated );
    connect( ui.cmpRightPanel, &CmpPanel::sig_NotifyPanelActivated, this, &QMainUI::oo_notifyPanelActivated );
    const auto SaveViewSettings = [this] {
        if (!SaveWorkspace())
            hc::ui::MessageDialog::warning(this, tr("목록 모양 저장 실패"), tr("현재 화면에는 적용했지만 작업공간 파일을 저장하지 못했습니다.\n%1").arg(hc::settings::WorkspaceSettings().Error()));
    };
    workspaceSaveTimer_.setObjectName("workspaceSaveTimer");
    workspaceSaveTimer_.setSingleShot(true);
    workspaceSaveTimer_.setInterval(400);
    connect(&workspaceSaveTimer_, &QTimer::timeout, this, SaveViewSettings);
    for (auto* Panel : {ui.cmpLeftPanel, ui.cmpRightPanel}) {
        connect(Panel, &CmpPanel::sigViewSettingsChanged, this, SaveViewSettings);
        connect(Panel, &CmpPanel::sigDeferredWorkspaceSave, this, [this] { workspaceSaveTimer_.start(); });
    }

    // Track input in all panel descendants, including the path/search controls
    // and viewers. Focus outside both panels keeps the current command source.
    qApp->installEventFilter(this);
    qApp->installNativeEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) {
        if (State == Qt::ApplicationActive) requestInputFocusRestore();
    });
    setActivePanel(currentPanelIndex);

    auto& ColumnSettings = hc::settings::AppSettings();
    if (!ColumnSettings.Editing()) {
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
    if (restoreWorkspaceOnStartup_) {
        restoreWorkspacePanels(workspace_.state_);
        if (!workspaceWindowWarning_.isEmpty()) statusBar()->showMessage(workspaceWindowWarning_);
    }
    else {
        hc::workspace::State Initial;
        hc::workspace::TabState Home; Home.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Home.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
        Initial.left_.tabs_.append(Home); Home.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Initial.right_.tabs_.append(Home); RestoreWorkspace(Initial);
        if (!workspace_.writable_) statusBar()->showMessage(tr("저장된 작업공간을 읽을 수 없어 원본을 보존합니다: %1").arg(workspace_.error_));
    }
}

hc::workspace::State QMainUI::CaptureWorkspace() const
{
    auto State = workspace_.state_;
    State.left_ = ui.cmpLeftPanel->CaptureWorkspace(); State.right_ = ui.cmpRightPanel->CaptureWorkspace();
    State.commandHistory_ = commandLine_->history();
    State.activePane_ = currentPanelIndex; State.geometry_ = solo_->Fullscreen().WindowGeometry(); State.layout_ = solo_->SplitterState();
    State.solo_ = solo_->Capture();
    return State;
}

void QMainUI::RestoreWorkspace(const hc::workspace::State& State)
{
    restoreWindowState(State);
    restoreWorkspacePanels(State);
}

void QMainUI::restoreWindowState(const hc::workspace::State& State)
{
    workspaceWindowWarning_.clear();
    // 저장된 나눔 비율은 양쪽 보기의 것이다. 양쪽 보기에서 되돌린 뒤 단독 모드로 들어간다.
    solo_->ShowBoth();
    if (!State.geometry_.isEmpty() && !hc::ui::RestoreWindowGeometry(*this, State.geometry_))
        workspaceWindowWarning_ = tr("저장된 창 위치가 올바르지 않아 기본 위치를 사용합니다.");
    // Hidden widgets have not received their first resize/layout pass yet.
    // Give the splitter the restored client width before it distributes sizes.
    if (layout()) layout()->activate();
    if (ui.centralwidget->layout()) ui.centralwidget->layout()->activate();
    if (!State.layout_.isEmpty() && !ui.splitter->restoreState(State.layout_))
        workspaceWindowWarning_ = tr("저장된 패널 배치가 올바르지 않아 기본 배치를 사용합니다.");
    solo_->SetCurrentPanel(State.activePane_);
    solo_->Restore(State.solo_);
    if (!workspaceWindowWarning_.isEmpty()) statusBar()->showMessage(workspaceWindowWarning_);
}

void QMainUI::restoreWorkspacePanels(const hc::workspace::State& State)
{
    commandLine_->SetHistory(State.commandHistory_);
    setActivePanel(State.activePane_);
    // Dispatch the command source's listing first, with its final pane size.
    if (State.activePane_ == 1) {
        ui.cmpRightPanel->RestoreWorkspace(State.right_, State.defaults_);
        ui.cmpLeftPanel->RestoreWorkspace(State.left_, State.defaults_);
    } else {
        ui.cmpLeftPanel->RestoreWorkspace(State.left_, State.defaults_);
        ui.cmpRightPanel->RestoreWorkspace(State.right_, State.defaults_);
    }
    setActivePanel(State.activePane_);
    const auto Panel = currentPanelIndex ? ui.cmpRightPanel : ui.cmpLeftPanel;
    Panel->SetFocusView(Panel->CurrentTabIndex()); emit Panel->sig_NotifyPanelActivated();
}

bool QMainUI::SaveWorkspace()
{
    workspaceSaveTimer_.stop();
    hc::startup::Span Trace("workspace.save");
    return workspaceLoaded_ && hc::workspace::Save(hc::settings::WorkspaceSettings(), workspace_, CaptureWorkspace());
}

CmpPanel* QMainUI::retrieveSrcPanel() const
{
    qDebug() << __FUNCTION__ << " : 현재 패널 번호 " << currentPanelIndex;

    if( currentPanelIndex == 0 )
        return ui.cmpLeftPanel;

    if( currentPanelIndex == 1 )
        return ui.cmpRightPanel;

    return nullptr;
}

CmpPanel* QMainUI::retrieveDstPanel() const
{
    qDebug() << __FUNCTION__ << " : 현재 패널 번호 " << currentPanelIndex;

    if( currentPanelIndex == 0 )
        return ui.cmpRightPanel;

    if( currentPanelIndex == 1 )
        return ui.cmpLeftPanel;

    return nullptr;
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
    auto* Panel = retrieveSrcPanel(); if (!Panel) return;
    if (Command.startsWith("hc.") || Command.startsWith("cm_")) {
        if (!TyStCommandMgr::GetInstance()->Bridge()->ExecuteCommand(Command))
            statusBar()->showMessage(tr("등록되지 않은 명령: %1").arg(Command));
        return;
    }
    if (Panel->CurrentTabIndex() < 0) return;
    if (Panel->Terminal()) { runInTerminal(Command); return; }
    if (Panel->RunInPlugin(Command)) return;
    const auto State = Panel->CaptureWorkspace(Panel->CurrentTabIndex());
    if (State.tabs_.isEmpty()) return;
    const auto Location = State.tabs_.front().location_;
    const bool Remote = hc::remote::panel::IsRemote(Location);
    if (Command.compare("cd", Qt::CaseInsensitive) == 0) { statusBar()->showMessage(hc::git::IsGit(Panel->CurrentPath()) ? hc::ui::GitDisplay(Panel->CurrentPath()) : hc::remote::panel::Readable(Panel->CurrentPath())); return; }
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
        if ((Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb) && !hc::remote::panel::IsRemote(Path) && QDir::isRelativePath(Path)) Path = QDir(Panel->CurrentPath()).absoluteFilePath(Path);
        Panel->ChangeCurrentPath(Path, {}); return;
    }
    if (Remote && (holdPeerCommand(Command) || runInTerminal(Command))) return;
    const auto Work = hc::git::IsGit(Location) ? Panel->Git()->WorkingDirectory() : QString{};
    if (Work.isEmpty() && Location.kind_ != hc::storage::LocatorKind::Local && Location.kind_ != hc::storage::LocatorKind::Smb) {
        statusBar()->showMessage(tr("외부 명령은 로컬 폴더에서 실행할 수 있습니다. 현재 위치: %1").arg((hc::git::IsGit(Panel->CurrentPath()) ? hc::ui::GitDisplay(Panel->CurrentPath()) : hc::remote::panel::IsRemote(Panel->CurrentPath()) ? Panel->CurrentPath() : QDir::toNativeSeparators(Panel->CurrentPath())))); return;
    }
    const auto Directory = Work.isEmpty() ? Panel->CurrentPath() : Work;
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
    if (Page != "fileIndex" && Page != "theme" && Page != "tabs" && Page != "git") return;
    QMainOpts Dialog(this);
    if (auto* Panel = retrieveSrcPanel())
        Dialog.SetListView(qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())));
    Dialog.ShowSearchPage(Page);
    Dialog.exec();
}

bool QMainUI::OpenStartupPaths(const QJsonArray& Paths)
{
    if (QApplication::activeModalWidget()) return false;
    auto* Left = findChild<CmpPanel*>("cmpLeftPanel"); auto* Right = findChild<CmpPanel*>("cmpRightPanel");
    if (!Left || !Right) return false;
    auto* Active = retrieveSrcPanel();
    int LeftCount = Left->TabCount(), RightCount = Right->TabCount();
    for (const auto& Value : Paths) {
        const auto Item = Value.toObject();
        const auto Side = Item["side"].toString();
        const auto Folder = Item["path"].toString();
        const bool Known = hc::git::ParseLocation(Folder).has_value() || hc::settings::PeerFolder(Folder) || hc::settings::AbsoluteFolder(Folder);
        if (Item.contains("cursor") && (!Known || !hc::settings::ChildName(Item["cursor"].toString()))) return false;
        if (Item.contains("newTab") && (!Known || !Item["newTab"].isBool())) return false;
        if (!Item["newTab"].toBool(true)) continue;
        const bool IsLeft = Side == "left" || (Side == "active" && currentPanelIndex == 0);
        if (++(IsLeft ? LeftCount : RightCount) > 64) return false;
    }
    for (const auto& Value : Paths) {
        const auto Record = Value.toObject(); const auto Side = Record["side"].toString();
        auto* Panel = Side == "left" ? Left : Side == "right" ? Right : Active;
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
