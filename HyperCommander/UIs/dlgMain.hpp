#pragma once

#include "UniqueLibs/commandMgr_Defs.hpp"
#include "UniqueLibs/qtWorkspaceState.hpp"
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
class CSoloMode;
class CTabManager;
namespace hc::update { class UpdateController; }

class QMainUI : public QMainWindow, public QAbstractNativeEventFilter
{
    Q_OBJECT
  public:
    QMainUI( QWidget* parent = nullptr, Qt::WindowFlags flags = Qt::WindowFlags() );
    hc::workspace::State CaptureWorkspace() const;
    void                 RestoreWorkspace( const hc::workspace::State& State );
    bool                 SaveWorkspace();
    bool                 RequestExit();
    bool                 OpenStartupPaths( const QJsonArray& Paths );
    int                  ActiveTabCount() const;
    void                 ShowSearchSettings(const QString& Page);
    // 단독 모드(한 패널이 양쪽 패널 자리를 모두 쓴다).
    CSoloMode*           Solo() const { return solo_; }
    CTabManager*         Tabs() const { return tabs_; }
    // 두 패널의 자리를 바꾼다. 단독 모드와 전체 화면에서는 false.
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

    void oo_notifyCurrentDirectory( const QString& CurrentPath );
    void oo_notifyPanelActivated();

  protected:
    void changeEvent( QEvent* Event ) override;
    bool eventFilter( QObject* Object, QEvent* Event ) override;
    bool nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result) override;
    void closeEvent( QCloseEvent* Event ) override;

  private:
    void applyFonts(const TyColorScheme& ColorScheme);
    void             updateWindowFrame();
    void             applyChromeMetrics();
    void             requestInputFocusRestore(bool Activating = false);
    void             restoreInputFocus();
    void             restoreWindowState(const hc::workspace::State& State);
    void             restoreWorkspacePanels(const hc::workspace::State& State);
    Q_INVOKABLE void initialize();
    void             setActivePanel( int Index );
    // 패널을 앞에 두고 키 입력을 옮긴다. 단독 모드에서 숨은 패널이면 먼저 보인다.
    void             activatePanel( int Index );
    void             initializeSolo();
    void             initializeTabs();
    void             updateCommandLinePrompt(const QString& Path);
    void             refreshCommandHelp();
    void             executeCommandLine( const QString& Command, bool KeepOpen );
    // 터미널 탭(dlgMainTerminal.cpp).
    void             initializeTerminals();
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
    int              currentPanelIndex = 0; // 0 = Left, 1 = Right

    fm::ui::CommandLine*  commandLine_    = nullptr;
    QString               terminalNote_;
    QPointer<QWidget>     lastInputFocus_;
    bool                  inputFocusRestorePending_ = false;
    CmpPanel*             activationFocusPanel_ = nullptr;
    QPointer<QWidget>     fileInputWindow_;
    CmpPanel*             fileInputPanel_ = nullptr;
    Ui::dlgMain           ui;
    hc::workspace::Loaded workspace_;
    QTimer                workspaceSaveTimer_;
    bool                  exiting_ = false;
    bool                  workspaceLoaded_ = false;
    bool                  restoreWorkspaceOnStartup_ = false;
    QString               workspaceWindowWarning_;
    hc::update::UpdateController* update_ = nullptr;
    CSoloMode*                    solo_ = nullptr;
    CTabManager*                  tabs_ = nullptr;
    bool canRestartForUpdate() const;
};
