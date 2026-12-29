#pragma once

#include "UniqueLibs/commandMgr_Defs.hpp"
#include "cmpPanel.hpp"
#include "appWindows.hpp"
#include "UniqueLibs/qtWorkspaceState.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include <QDeadlineTimer>
#include <QPointer>
#include <QAbstractNativeEventFilter>
#include <QTimer>

#include "ui_dlgMain.h"

namespace fm::ui
{
    class CommandLine;
}
class QSHChangeNotify;
class CTerminalPage;
class CPanelSet;
class CSoloMode;
class CTabManager;
class CWorkspaceDrafts;
class CWorkspaceManager;
class CWorkspacePage;
class QLabel;
namespace hc::update { class UpdateController; }

class QMainUI : public QMainWindow, public QAbstractNativeEventFilter
{
    Q_OBJECT
  public:
    QMainUI( QWidget* parent = nullptr, Qt::WindowFlags flags = Qt::WindowFlags() );
    ~QMainUI() override;
    CAppWindows&         Windows() const { return CAppWindows::Ensure(); }
    hc::workspace::State CaptureWorkspace() const;
    void                 RestoreWorkspace( const hc::workspace::State& State );
    // 최소화한 창에 묻는 창을 띄우면 함께 가려져 아무도 답할 수 없다.
    void                 Unfold() { if( isMinimized() ) setWindowState( windowState() & ~Qt::WindowMinimized ); }
    // Until 까지 쓰지 못하면 false.
    bool                 SaveWorkspace( QDeadlineTimer Until = QDeadlineTimer( QDeadlineTimer::Forever ) );
    bool                 RequestExit();
    bool                 OpenStartupPaths( const QJsonArray& Paths );
    int                  ActiveTabCount() const;
    void                 ShowSearchSettings(const QString& Page);
    // 이 창의 워크스페이스 목록과 전환.
    CWorkspaceManager*   Workspaces() const { return workspaces_; }
    // 시스템 도구에서 고치던 값. 탭을 처음 열기 전에는 nullptr.
    CWorkspaceDrafts*    Drafts() const { return drafts_; }
    // Windows 가 끝나는 중이다.
    bool                 SessionEnding() const { return sessionEnding_; }
    // 지금 탭을 저장하고, 다시 켜면 되살리는가.
    bool                 KeepsSession() const;
    // 지금 보이는 워크스페이스의 패널. 활성 · 대상 패널은 여기서 정한다.
    CPanelSet*           Panels() const { return panels_; }
    // 자동 정리 창처럼 패널을 직접 알지 않는 쪽이 이름으로 부른다.
    Q_INVOKABLE QWidget* TargetPanel() const;
    // 단독 모드(한 패널이 모든 패널의 자리를 쓴다).
    CSoloMode*           Solo() const { return solo_; }
    CTabManager*         Tabs() const { return tabs_; }
    // 활성 패널과 대상 패널의 자리를 바꾼다. 단독 모드와 전체 화면에서는 false.
    bool                 SwapPanels();

  signals:
    void sigActivePanelChanged( CmpPanel* Panel );

  public slots:
    void ActivateCommandLine();
    void SubmitCommandLine(bool KeepOpen);
    bool NavigateFromSystemTool(const QString& Path);
    // A command gave the keyboard to a tool itself: the menu or popup it came from does not take it back to the file list.
    void KeepInputFocus();

    void OnDriveAdd( const QString& Root );
    void OnDriveRemoved( const QString& Root );
    void OnMediaInserted( const QString& ItemIDDisplayName );
    void OnMediaRemoved( const QString& Root );
    void OnColorSchemeChanged( const TyColorScheme& ColorScheme );

    ////////////////////////////////////////////////////////////////////////////
    /// 명령 핸들러

    DECLARE_HC_COMMAND( TabNew );
    DECLARE_HC_COMMAND( TabPrevious );
    DECLARE_HC_COMMAND( TabNext );
    DECLARE_HC_COMMAND( TabClose );

    DECLARE_HC_COMMAND( ViewerQuick );

    DECLARE_HC_COMMAND( FileCopy );
    DECLARE_HC_COMMAND( FileRename );
    DECLARE_HC_COMMAND( ViewerOpen );
    DECLARE_HC_COMMAND( NavigateOpen );
    DECLARE_HC_COMMAND( FileNormalize );
    DECLARE_HC_COMMAND( FileAttributes );

    DECLARE_HC_COMMAND( SelectionInvert );

    DECLARE_HC_COMMAND( FileBatchRename );

    DECLARE_HC_COMMAND( ViewHidden );
    DECLARE_HC_COMMAND( NavigateRefresh );

    DECLARE_HC_COMMAND( NavigateFavorites );
    DECLARE_HC_COMMAND_EX( NavigateDrive );
    DECLARE_HC_COMMAND_EX( NavigatePath );

    DECLARE_HC_COMMAND( PanelSwitch );
    DECLARE_HC_COMMAND( FileEdit );

  public:
    // 파일 패널과 터미널 탭 사이를 오간다. 열린 터미널이 없으면 지금 원격 폴더에서 연다.
    void ToggleTerminal();
    void OpenTerminalHere();

  protected slots:

    void OnAddCurrentDirToFavorite();

    void on_acShowMainOpts_triggered( bool checked = false );

  protected:
    void changeEvent( QEvent* Event ) override;
    bool eventFilter( QObject* Object, QEvent* Event ) override;
    bool nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result) override;
    void closeEvent( QCloseEvent* Event ) override;

  private:
    friend class CAppWindows;
    friend class CWorkspacePage;
    QMainUI( QWidget* Parent, Qt::WindowFlags Flags, const CAppWindows::Request& Start, CWorkspacePage* Initial = nullptr );
    hc::workspace::WindowState windowState_;
    QList<hc::workspace::WindowState> restoreOthers_;
    QRect fallbackGeometry_;
    bool deferOpen_ = false;
    void openInitialPage();
    void applyFonts(const TyColorScheme& ColorScheme);
    void             updateWindowFrame();
    void             applyChromeMetrics();
    // 메뉴가 모두 보이도록 오른쪽 단추 줄을 줄인다. 너비와 내용만으로 정하므로 넓어지면 거꾸로 돌아온다.
    void             fitMenuRow();
    void             requestInputFocusRestore(bool Activating = false);
    void             restoreInputFocus();
    bool             restoreWindowState(const hc::workspace::State& State);
    void             restoreWorkspacePanels(const hc::workspace::State& State);
    // 저장한 탭 없이 시작할 때 쓴다. 이름과 배치는 두고 탭만 홈 폴더 하나로 바꾼다.
    static hc::workspace::Session homeSession(hc::workspace::Session Saved);
    // 창에 딸린 것이 보고 다루는 워크스페이스를 바꾼다.
    void             usePage( CWorkspacePage* Page );
    void             unbindPage( CWorkspacePage* Page );
    void             resetInputFocus();
    void             saveMoveFocus( CWorkspacePage* Page );
    void             bindPage( CWorkspacePage* Page );
    void             leavePage( CWorkspacePage* Page );
    void             arrivePage( CWorkspacePage* Page );
    void             finishSwitch();
    // 창을 닫기 전에 가장 먼저 부른다. 끊기는 셸과 파일 작업이 있으면 한 번만 묻는다. 트레이에 숨기는 것이면 묻지 않는다.
    bool             allowClose();
    // 작업공간을 저장한다. 못 하면 다시 할지 묻는다. 닫지 않겠다고 하면 false.
    bool             confirmSave();
    bool             keepForSessionEnd();
    // 창을 닫으면 트레이로 들어간다. 프로그램은 끝나지 않는다.
    bool             goesToTray() const;
    void             queueSave( hc::workspace::SessionWriter::Change Type = hc::workspace::SessionWriter::Change::Structure );
    Q_INVOKABLE void initialize();
    void             initializePanels( const CAppWindows::Request& Start, CWorkspacePage* Initial = nullptr );
    // 새 패널의 신호를 창에 잇는다. 패널이 생기는 길은 여럿이지만 잇는 곳은 여기 하나다.
    void             adoptPanel( CWorkspacePage* Page, CmpPanel* Panel );
    void             releasePanel( CWorkspacePage* Page, CmpPanel* Panel );
    void             setActivePanel( CmpPanel* Panel );
    // 활성 패널이 바뀐 것을 화면에 옮긴다.
    void             applyActivePanel();
    // 패널을 앞에 두고 키 입력을 옮긴다. 단독 모드에서 숨은 패널이면 먼저 보인다.
    void             activatePanel( CmpPanel* Panel );
    // Panel 의 미리 보기나 상세가 따라가는 목록이 있는 패널.
    CmpPanel*        listBeside( const CmpPanel* Panel ) const;
    void             toggleTagDetail( CmpPanel* From, hc::tag::TagView* Source, bool On );
    void             syncPanelPlaces( const CPanelSet* Set );
    void             syncSoloState();
    void             initializeSolo();
    void             initializeTabs();
    void             updateCommandLinePrompt(const QString& Path);
    void             refreshCommandHelp();
    void             executeCommandLine( const QString& Command, bool KeepOpen );
    // 터미널 탭(dlgMainTerminal.cpp).
    void             bindTerminal(CmpPanel* Panel);
    // 셸을 찾는 순서: 대상 패널, 이 패널, 나머지.
    QList<CmpPanel*> terminalPlaces(CmpPanel* Panel) const;
    CTerminalPage*   openTerminal(CmpPanel* From, const QString& Path);
    void             showTerminal(CmpPanel* Panel, CTerminalPage* Page);
    bool             runInTerminal(const QString& Command);
    void             syncCommandLine();
    // 다른 PC와 연결이 끊긴 동안의 명령 줄(dlgMainPeer.cpp).
    void             initializePeerCommandLine();
    void             syncPeerCommandLine();
    void             syncWindowTitle();
    bool             holdPeerCommand(const QString& Command);

    CmpPanel* retrieveSrcPanel() const;
    CmpPanel* retrieveDstPanel() const;

    QSHChangeNotify* shlChangeNotify   = nullptr;
    CWorkspaceManager* workspaces_     = nullptr;
    CWorkspaceDrafts* drafts_          = nullptr;
    CPanelSet*       panels_           = nullptr;
    QLabel*          soloState_        = nullptr;

    QWidget               *menuRow_ = nullptr, *headerActions_ = nullptr;
    fm::ui::CommandLine*  commandLine_    = nullptr;
    QString               terminalNote_;
    QPointer<QWidget>     lastInputFocus_;
    quint64               focusGeneration_ = 0;
    QPointer<CWorkspacePage> focusAfterMove_;
    bool                  inputFocusRestorePending_ = false;
    QPointer<CmpPanel>    activationFocusPanel_;
    QPointer<QWidget>     fileInputWindow_;
    QPointer<CmpPanel>    fileInputPanel_;
    Ui::dlgMain           ui;
    hc::workspace::LoadedSession  session_;
    QPointer<hc::workspace::SessionWriter> writer_;
    QString                       saveError_;
    bool                  exiting_ = false;
    // quitConfirmed_: 끝내도 된다고 답했다. sessionEnding_: Windows 가 끝난다.
    // saveSkipped_: 저장하지 못해도 끝내겠다고 답했다.
    bool                  quitConfirmed_ = false, sessionEnding_ = false, saveSkipped_ = false;
    // 끝내도 된다고 답한 닫기. 이벤트 루프가 다시 돌면 비운다.
    const QEvent*         answered_ = nullptr;
    bool                  workspaceLoaded_ = false;
    bool                  restoreWorkspaceOnStartup_ = false;
    QString               workspaceWindowWarning_;
    hc::update::UpdateController* update_ = nullptr;
    CSoloMode*                    solo_ = nullptr;
    CTabManager*                  tabs_ = nullptr;
    bool canRestartForUpdate() const;
};
