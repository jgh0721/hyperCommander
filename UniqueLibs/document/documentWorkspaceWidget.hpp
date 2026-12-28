#pragma once
#include "documentStorageAdapter.hpp"
#include "commonLibs/document/documentWorkspace.hpp"
#include "documentRecoveryStore.hpp"
#include "imageFullscreen.hpp"
#include "workspaceChromeController.hpp"
#include "documentViewKind.hpp"
#include "hwpOpenWindow.hpp"
#include "newDocumentChooser.hpp"
#include "newEpubDialog.hpp"
#include "workspace/workspaceDiscovery.hpp"
#include "workspace/workspaceState.hpp"
#include <functional>
#include <QWidget>
#include <QAbstractNativeEventFilter>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QMap>
#include <QElapsedTimer>
#include <QPointer>
#include <memory>
#include <variant>

class QDialog;
class QLockFile;
class QProgressDialog;
class QMenuBar;
class QMenu;
class QToolBar;
class QContextMenuEvent;
class QMouseEvent;
class QLabel;
class QStackedWidget;
class QFileSystemWatcher;
class QShortcut;
class QMainWindow;
class QDockWidget;
class QResizeEvent;
class QDragEnterEvent;
class QDropEvent;
namespace mrst { class ExternalChangeWatcher; }
namespace fm::dock { class DockManager; class DockWidget; class DockArea; }
namespace hc::document
{
    namespace search { class Panel; }
    class DocumentToolHost;
    class DocumentPanelBar;
    class DocumentStatusBar;
    class DocumentProgressOverlay;
    class RecentDocumentStore;
    class RecentDocumentsDialog;
    class DocumentStartPage;
    struct RecentDocument;
    class DocumentShortcutRouter;
    class DocumentSettingsDialog;
    class DocumentWindowSize;
    class ExplorerPanel;
    struct RemoteDocument;
    struct RemoteWorkspaceState;
    class DocumentWorkspaceWidget : public QWidget, private QAbstractNativeEventFilter
    {
        Q_OBJECT
    public:
        // QuickPreview: the Ctrl+Q viewer. Known here, the parts it never shows are not built.
        explicit DocumentWorkspaceWidget(QString RecoveryRoot, bool Hosted = false, QWidget* Parent = nullptr, bool QuickPreview = false);
        ~DocumentWorkspaceWidget() override;
        QJsonObject Handle(const QJsonObject& Request);
        QJsonObject HandleMessage(const QJsonObject& Envelope);
        QJsonObject Snapshot() const;
        bool RequestClose();
        // Reopens a session's documents. Documents limits the preserved edits to those document ids (unchanged
        // documents always reopen); the others stay in the recovery list once this window publishes its session.
        bool RestoreHotExit(const QString& SessionId, const std::optional<QStringList>& Documents = std::nullopt);
        // Filter: all · documents · epub · archive.
        void ShowRecoveryManager(const QString& Filter = {});
        // Opens an archive copy (…/archive-drafts/<id>) as a separate document.
        QJsonObject OpenArchiveDraftCopy(const QString& Directory);
        bool RequestViewerClose();
        bool ViewerCloseRequested() const { return viewerCloseRequested_; }
        bool IsIdle() const;
        bool SetTabbed(bool Enabled);
        bool ApplyChromeSettings(const QJsonObject& Settings);
        QJsonObject ChromeSettings() const;
        void ShowShellError(const QString& Message);
        void SetClosePrompt(std::function<int(const QString&)> Prompt) { closePrompt_ = std::move(Prompt); }
        void Checkpoint();
        QString RecoveryRoot() const { return recoveryRoot_; }
        void SetClipboardBroker(bool Enabled);
        void ConfigureEpub(WebProcessRuntime Runtime) { epubRuntime_ = std::move(Runtime); }
        void ConfigureHwp(WebProcessRuntime Runtime) { hwpRuntime_ = std::move(Runtime); }
        void RestoreWindowSize();
        void OpenSearchContext(const QJsonObject& Context);
        DocumentViewKind CurrentKind() const;
        // Opens an EPUB and enters edit mode when it is ready (--epub-edit, a new EPUB, HotExit).
        // Resource/Position select a source resource and caret; a draft path applies an EPUB draft.
        QJsonObject OpenForEpubEdit(const QString& Path, const QString& Locator = {}, int Chapter = -1,
            const QString& Resource = {}, int Position = -1, const QString& DraftPath = {});
        // ‘새 EPUB 만들기’ (HyperEditor --new-epub, Ctrl+N › EPUB). Closing it with no document closes the window.
        void ShowNewEpubDialog(bool CloseWhenCancelled = false);
        // 워크스페이스 모드(탐색기 · 워크스페이스 설계 6). 창 하나에 워크스페이스는 0 개 또는 1 개.
        // Ancestor: 상위 찾기가 연 것(알림에 되돌리기). 이미 다른 창에 묶인 폴더면 그 창을 앞으로 가져온다.
        enum class WorkspaceOrigin { User, Ancestor, Startup, HotExit };
        bool OpenWorkspace(const QString& Root, WorkspaceOrigin Origin = WorkspaceOrigin::User);
        // 상태를 저장하고 이 창의 문서를 닫은 뒤 묶음을 푼다. 닫기를 취소하면 false.
        bool CloseWorkspace();
        QString WorkspaceRoot() const { return workspaceRoot_; }
        // 이 창에 다른 워크스페이스가 있을 때 새 창을 여는 길(HyperEditor main 이 창을 만든다). 없으면(시험) 이 창을 다시 묶는다.
        static void SetWindowRequestHandler(std::function<bool(const QString& Root, const QStringList& Files)> Handler);
        ExplorerPanel* Explorer() const { return explorer_; }
    protected:
        bool event(QEvent* Event) override;
        bool nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result) override;
        bool eventFilter(QObject* Watched, QEvent* Event) override;
        // Surfaces own their context menus; anything else ends here instead of falling through to every action.
        void contextMenuEvent(QContextMenuEvent* Event) override;
        void showEvent(QShowEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
        void dragEnterEvent(QDragEnterEvent* Event) override;
        void dropEvent(QDropEvent* Event) override;
    signals:
        void StateChanged();
        void ChromeSettingsChanged(const QJsonObject& Settings);
    private:
        void buildMenus();
        QAction* scoped(QAction* Action, quint32 Kinds);
        void applyKind(DocumentViewKind Kind);
        void setChromePart(WorkspaceChromeController::Part Which, bool Visible);
        void refreshChromeChecks();
        void updateTitle();
        bool handlePopupCaptionClick(QObject* Watched, QMouseEvent* Event);
        QPointer<QWidget> captionClosePopup_;
        QList<QPointer<QAction>> kindActions_;
        QPointer<QMenu> fileMenu_, editMenu_, viewMenu_, toolsMenu_, themeMenu_, chromeMenu_;
        QPointer<QAction> recentAnchor_;
        // 최근 항목 (plan 6): shared with HyperViewer through recent-documents.json.
        RecentDocumentStore* recent_ = nullptr;
        DocumentStartPage* startPage_ = nullptr;
        QPointer<RecentDocumentsDialog> recentDialog_;
        QList<QPointer<QAction>> recentActions_;
        QString pendingOpenEncoding_;
        void refreshRecentMenu();
        void openRecent(const RecentDocument& Document);
        void showRecentDialog();
        void clearRecent();
        void placeStartPage();
        // One row (default): the active pane's toolbar starts with the shared common actions and the top
        // toolbar shows only without a document. Two rows ("split"): common above the tabs, the view's below.
        bool toolbarVisible_ = true;
        void syncToolbarRow();
        void showChromeMenu(const QPoint& Global, bool Toolbar);
        void showStatusMenu(const QPoint& Global);
        // id · text of the fields the active view offers (before hiding), for the status bar menu.
        QList<QPair<QString, QString>> statusFieldNames_;
        DocumentViewKind appliedKind_ = DocumentViewKind::None;
        bool kindApplied_ = false;
        // Root: 찾을 폴더(탐색기 ‘이 폴더에서 찾기’). 비면 워크스페이스 루트, 없으면 문서 폴더.
        void openSearch(bool Replace, const QString& Root = {});
        void placeSearch(const QString& Location);
        QJsonArray searchSources() const;
        void navigateSearch(const QJsonObject& Row);
        search::Panel* searchPanel_ = nullptr;
        QString searchDocument_, searchPlacement_;
        // The configured place of 파일에서 찾기 ("tab", "bottom", "floating"); the product default when unset.
        QString searchLocation() const;
        // 도킹(fmdock 2): 문서는 중앙 영역의 도크, 파일에서 찾기 · 개요 · 책 구조 · 문제 · 출력은 도구 창.
        fm::dock::DockManager* docks_ = nullptr;
        QPointer<fm::dock::DockWidget> currentDock_;
        fm::dock::DockWidget* searchTool_ = nullptr;
        QMap<QString, fm::dock::DockWidget*> tools_;
        QMap<QString, DocumentToolHost*> toolHosts_;
        QByteArray dockDefaultLayout_;
        QString layoutName_;
        bool toolSyncing_ = false, dockRestored_ = false;
        bool outputToolOpen_ = true;
        void buildDocks();
        fm::dock::DockWidget* makeTool(const QString& Kind, const QString& Title, QWidget* Content);
        void watchArea(fm::dock::DockArea* Area);
        void setCurrentDocument(fm::dock::DockWidget* Dock);
        void pickCurrentDocument();
        void collectToolPanels();
        void syncToolHosts();
        bool toolAvailable(const QString& Kind) const;
        void syncToolViews();
        // 빠른 보기의 도구 창 자리. 개요와 파일에서 찾기는 왼쪽 띠에 접어 두고, 개요 · 진단을 켜면 넓을 때는
        // 문서 옆과 아래에 고정한다. 도구 창을 쓰지 않는 문서에서는 띠도 없다.
        void syncPreviewTools();
        bool previewToolsWide() const;
        // 빠른 보기에서 활성 문서의 도구 줄이 놓이는 전체 너비의 줄.
        QWidget* previewRow_ = nullptr;
        DocumentPanelBar* panelBar_ = nullptr;
        bool panelOutline_ = false;
        void panelCommand(const QString& Id);
        void syncPanelBar();
        // 고정 단추로 붙인 도구 창은 너비와 상관없이 그대로 둔다.
        QSet<QString> previewPinned_;
        bool previewWide_ = false;
        // 찾기 띠를 마지막으로 맞춘 배치: 0 도구 창 없음, 1 왼쪽 띠, 2 개요를 붙여 띠를 비움. 그 뒤에 사용자가 연 찾기는 닫지 않는다.
        int previewStrip_ = -1;
        void showTool(const QString& Kind, bool Show, bool Front = false);
        bool showDocumentMenu(fm::dock::DockWidget* Dock, const QPoint& Global);
        void fillToolMenu(QMenu* Menu);
        void fillLayoutMenu(QMenu* Menu);
        void applyLayout(const QString& Name);
        void storeDockSettings();
        void restoreDockSettings(const QJsonObject& Settings);
        void openPreviewBeside(const QString& Id);
        void closePreviewBeside(const QString& Id);
        QPointer<QMenu> toolMenu_, layoutMenu_;
        QTimer* nativeFocus_ = nullptr;
        void pollNativeFocus();
        bool triggerCommand(const QString& Id);
        bool focusReleased_ = false;
        std::unique_ptr<DocumentWindowSize> windowSize_;
        bool initialComicFitPending_ = true;
        void fitInitialComicWindow();
        // Synchronous: startup, a saved settings dialog and Escape need the result at once.
        void refreshPreferences();
        // Reads and parses on a worker, then applies here; for the folder watcher and activation.
        void refreshPreferencesAsync();
        void applyPreferences(const QJsonObject& Product, bool Loaded, const QJsonObject& Root, const QString& Error);
        void watchSettingsFolder();
        bool preferencesReading_ = false, preferencesAgain_ = false;
        quint64 preferencesGeneration_ = 0;
        void externalChange(const QString& Path, bool Missing);
        mrst::ExternalChangeWatcher* externalWatcher_ = nullptr;
        void showPreferences();
        QPointer<DocumentSettingsDialog> preferences_;
        QJsonObject newDocument(NewDocumentKind Kind = NewDocumentKind::Text);
        // Ctrl+N: the ‘새 문서’ dialog, or a kind at once per documentViews/common/newDocumentAction.
        void requestNewDocument(QWidget* Anchor, bool ImagePage = false);
        QPointer<NewDocumentChooser> chooser_;
        QPointer<NewImageDialog> imageDialog_;
        void showNewImageDialog();
        QJsonObject newImage(const NewImageSpec& Spec);
        void createEpub(const NewEpubRequest& Request, bool CloseWhenCancelled);
        bool epubCreating_ = false;
        void showNewSqliteDialog();
        bool sqliteCreating_ = false;
        // Untitled documents: "새 문서 N" (text, Markdown) and "새 이미지 N" (images), numbered per window.
        struct Tab;
        QString documentName(const Tab& Value) const;
        QString untitledFileName(const Tab& Value) const;
        int nextUntitledNumber(bool Image, int Preferred = 0) const;
        void nameUntitled(const std::shared_ptr<Tab>& Value, bool Image, int Preferred = 0);
        QString lastSaveFolder() const;
        // Save As start: the file itself; for untitled and recovered copies a real folder and name, never the recovery folder.
        QString saveAsStart(const Tab& Value) const;
        QJsonObject openEpubRecovery(const QString& Path);
        QPointer<QDialog> recoveryManager_;
        DocumentShortcutRouter* shortcutRouter_ = nullptr;
        QString settingsPath_;
        QJsonObject appliedPreferences_;
        QFileSystemWatcher* settingsWatcher_ = nullptr;
        // Existence, size and modification time of the files refreshPreferences() reads, as of its
        // last run. The folder watcher also fires for recent documents and EPUB workspaces, which
        // are written on every save; those must not re-read and parse the settings on the GUI thread.
        QString settingsSignature_;
        QString settingsSignature() const;
        bool settingsChanged() const;
        struct LocalSave;
        void verifyTextEquality(const std::shared_ptr<Tab>& Tab);
        std::shared_ptr<Tab> active() const;
        std::shared_ptr<Tab> find(const QString& Id) const;
        // The document of a dock: its own dock or its ‘옆에 미리보기’ dock.
        std::shared_ptr<Tab> tabOf(const fm::dock::DockWidget* Dock) const;
        // Before Tab's pane is hidden: takes the keyboard from its out-of-process view. The tab shown
        // next then takes the keyboard (focusReleased_, consumed by currentChanged).
        void releaseFocusFrom(const std::shared_ptr<Tab>& Tab);
        // A window shortcut pressed in the EPUB reader process of Tab.
        void runHostCommand(const std::shared_ptr<Tab>& Tab, const QString& Id);
        enum class UntitledKind { None, Text, Image };
        QJsonObject open(const QString& Path, bool HostSlot, const QString& SourceToken, bool Broker,
            const QString& RecoveryPath = {}, const QString& DisplayName = {}, QJsonObject ReadPrefix = {},
            UntitledKind Untitled = UntitledKind::None, bool LocalOriginal = false, const QString& SessionId = {});
        bool viewerParkable(const std::shared_ptr<Tab>& Tab) const;
        void restoreViewerSession(const std::shared_ptr<Tab>& Tab);
        void compareSessionOriginal(const std::shared_ptr<Tab>& Tab);
        void publishViewerSession(const std::shared_ptr<Tab>& Tab, bool Closing);
        QJsonObject viewerSessionCommand(const QJsonObject& Request);
        bool viewerSessions_ = false;
        QJsonObject viewerResult_;
        void save(const std::shared_ptr<Tab>& Tab, const QString& Destination, bool Overwrite = false, bool SaveEpubOriginal = false);
        // 저장 실패 뒤 편집본을 유지하면서 다시 연결하거나 다른 저장 방법을 고른다.
        void remoteFailure(const std::shared_ptr<Tab>& Tab, storage::Error Failure);
        void mergeRemote(const std::shared_ptr<Tab>& Tab, storage::EntrySnapshot Current);
        void startSave(const std::shared_ptr<Tab>& Tab, std::shared_ptr<LocalSave> Request);
        void load(const std::shared_ptr<Tab>& Tab, bool Discard = false, const QString& RecoveryPath = {});
        using ImageNavigation = std::variant<QString, int>;
        void navigateImage(const std::shared_ptr<Tab>& Tab, ImageNavigation Target);
        void loadAdjacentImage(const std::shared_ptr<Tab>& Tab, const QString& Path,
            QString SourceToken = {}, QString DisplayName = {}, QString ReadingEntry = {});
        void retire(std::shared_ptr<Tab> Tab, bool Discard, bool PreserveRecovery = false);
        // Opens the popover of an active status field; a hidden field falls back to its command.
        void openStatusPicker(const QString& Id);
        void cleanupRecovery(const std::shared_ptr<Tab>& Tab, std::uint64_t ThroughRevision);
        // Recovery of large texts: the records refer to a base file that completeRecoveryText() writes.
        void resetRecoveryText(const std::shared_ptr<Tab>& Tab);
        void completeRecoveryText(const std::shared_ptr<Tab>& Tab);
        void passRecoveryText(const std::shared_ptr<Tab>& Tab, RecoverySnapshot& Record) const;
        QWidget* currentPane() const;
        void activate(const std::shared_ptr<Tab>& Tab);
        QJsonObject prepareSave(const std::shared_ptr<Tab>& Tab);
        void prepareSaveAsync(const std::shared_ptr<Tab>& Tab);
        void update();
        void refreshStatusFields();
        QTimer* statusRefresh_ = nullptr;
        bool fullStatusRefresh_ = false;
        QJsonObject editHwp(const std::shared_ptr<Tab>& Tab);
        QJsonObject editEpub(const std::shared_ptr<Tab>& Tab);
        void tryFinishClose();
        void escapeViewer();
        void finishWindowClose();
        void closeTab(int Index);
        QJsonObject clipboard(const std::shared_ptr<Tab>& Tab, const QString& Mode);
        QJsonObject clipboardRequest_, pendingHostOpen_, recoveryList_, clipboardSelection_;
        QJsonObject editRequest_;
        WebProcessRuntime hwpRuntime_;
        std::optional<WebProcessRuntime> epubRuntime_;
        QTextCursor clipboardCursor_;
        bool clipboardBroker_ = false, negotiated_ = false;
        quint64 lastMessage_ = 0;
        QString recoveryRoot_, workspaceId_;
        bool hosted_, tabbed_ = true;
        DocumentWorkspace workspace_;
        std::shared_ptr<DocumentRecoveryStore> recovery_;
        WorkspaceChromeController* chrome_;
        std::function<int(const QString&)> closePrompt_;
        QString shellError_;
        // 파일 관리자의 빠른 보기 안: 전체 화면은 파일 관리자 창이 한다. 여기서는 요청하고, 정해지면 둘레를 숨긴다.
        bool inHostPreview() const;
        void requestHostFullscreen(bool Enter);
        // 단독 모드에서 문서 안에 키 입력이 있을 때 HyperCommander 의 기능 키 막대에 보일 이 문서의 키.
        QJsonArray hostKeys() const;
        void setHostFullscreen(bool Active, const QString& Key);
        std::optional<ImageFullscreen::Surface> fullscreenSurface();
        bool hostFullscreen_ = false;
        // 미리 보기에 처음 들어가게 한 클릭. 누른 단추나 입력 칸이 그 클릭과 포커스를 지킨다.
        QWidget* clickedInput() const;
        QPointer<QWidget> clicked_; QElapsedTimer clickedAt_; quint64 clickedStamp_ = 0;
        QJsonObject hostRequest_;
        QMenu* outlineMenu_ = nullptr;
        void toggleEpubFullscreen();
        // 미리보기 전체 화면( .md · .rst ): 창을 전체 화면으로 하고 활성 탭의 미리보기만 남긴다.
        void togglePreviewFullscreen();
        void hideFullscreenDocks(QList<QPointer<QWidget>>& Hidden);
        void hideReadingFullscreenWidget(QWidget* Widget);
        void refreshReadingFullscreenDocks();
        void restoreReadingFullscreenDocks();
        void restoreFullscreenFrames();
        void showNewSphinxProjectDialog();
        bool previewFullscreen_=false;
        QList<QPointer<QWidget>> previewHidden_, imageFullscreenHidden_;
        // 전체 화면 동안 테두리를 뺀 문서 영역과 원래 모양.
        QList<std::pair<QPointer<QAbstractScrollArea>, QFrame::Shape>> fullscreenFrames_;
        bool readingFullscreenDocks_ = false;
        bool epubFullscreen_=false,epubWasMaximized_=false;
        QRect epubWindowGeometry_;
        bool hotExitEnabled() const;
        // The window publishes its session for HotExit, and also for periodic recovery so that an
        // abnormal exit is offered at the next start even with HotExit off.
        bool sessionPublishing() const;
        bool hotExitEligible(const std::shared_ptr<Tab>& Tab) const;
        // D9 / D10: EPUB tabs keep unsaved edits in their EPUB draft; PDF tabs in a full-PDF snapshot.
        bool hotExitEpub(const std::shared_ptr<Tab>& Tab) const;
        bool hotExitPdf(const std::shared_ptr<Tab>& Tab) const;
        // EPUB drafts restored one at a time; a changed original asks first (EpubRestoreConflictDialog).
        QList<QJsonObject> epubRestoreQueue_;
        bool epubRestoreBusy_ = false;
        // The close attempt whose EPUB editor workspaces were already flushed.
        quint64 epubFlushEpoch_ = 0;
        void nextEpubRestore();
        // A PDF snapshot reattaches to its original only when the original still has this SHA-256.
        QString pendingRecoveryBaseline_;
        bool requestHotExitClose();
        void publishHotExitSession(bool Closing);
        void cancelHotExitClose(const QString& Error = {});
        std::shared_ptr<QLockFile> hotExitLock_;
        std::shared_ptr<QLockFile> restoringLock_;
        std::vector<std::shared_ptr<QLockFile>> manualRecoveryLocks_;
        QString restoringSessionId_;
        bool restorationIncomplete_ = false;
        QJsonObject publishedSession_;
        std::vector<RecoverySnapshot> restoredOriginals_;
        bool pendingHotExitRestore_ = false, hotExitClosing_ = false, hotExitPublishing_ = false, hotExitReady_ = false;
        QPointer<QProgressDialog> hotExitProgress_;
        quint64 hotExitCloseEpoch_ = 0;
        QString restoredActive_;
        QMap<QString, QString> restoredIds_;
        QStringList hotExitDiscard_;
        bool closingWorkspace_ = false;
        bool closePromptActive_ = false;
        bool pendingActionsScheduled_ = false;
        bool closeViewerOnEscape_ = true, viewerCloseRequested_ = false;
        QString panelExitToken_;
        int panelKeySerial_ = 0, panelKeyStep_ = 0;
        QShortcut* viewerEscape_ = nullptr;
        int recoveryWorkers_ = 0;
        QMenuBar* menu_;
        QToolBar* toolbar_;
        DocumentStatusBar* statusBar_ = nullptr;
        // File read and write progress over the left of the status bar; follows the active tab.
        DocumentProgressOverlay* progressOverlay_ = nullptr;
        QString progressTab_;
        void refreshProgress(const std::shared_ptr<Tab>& Tab);
        void recordRecent(const std::shared_ptr<Tab>& Tab);
        void finishProgress(const std::shared_ptr<Tab>& Tab, bool Success, const QString& Code = {});
        QWidget* statusSlot_ = nullptr;
        std::vector<std::shared_ptr<Tab>> documents_;
        // 탐색기 도구 창 · 워크스페이스 모드(documentWorkspaceExplorer 절).
        ExplorerPanel* explorer_ = nullptr;
        std::shared_ptr<RemoteWorkspaceState> remoteState_;
        std::weak_ptr<RemoteDocument> remoteBase_;
        std::shared_ptr<std::stop_source> folderOpen_, remoteScan_;
        fm::dock::DockWidget* explorerTool_ = nullptr;
        QString workspaceRoot_;
        QTimer* workspaceSave_ = nullptr;
        bool workspaceFallbackNotified_ = false, workspaceRestoring_ = false, quickPreviewChecked_ = false;
        quint64 ancestorGeneration_ = 0;
        // 상위 찾기로 연 워크스페이스: 되돌리기에 쓴다(자동으로 되살린 문서 · 그 전에 있던 묶음 없음).
        QStringList autoRestoredPaths_;
        std::optional<workspace::State> pendingSession_;
        // 읽은 상태에서 다시 쓸 것(모르는 키 · 파일에서 찾기 조건)과 refreshExplorer 가 같은 값을 다시 넘기지 않게 하는 지문.
        QJsonObject workspaceExtra_, workspaceFind_;
        QString explorerSignature_;
        // 상위 찾기 선택 카드의 선택지(카드의 줄 순서). 루트가 비면 ‘워크스페이스 없이’, newWorkspace_ 면 바로 위 폴더.
        struct AncestorPick { QString root_, file_, rememberKey_; bool newWorkspace_ = false; };
        QList<AncestorPick> ancestorPicks_;
        // 편집 넘기기(--epub-edit · --find-in-files · --document-copy)로 연 창: 묶기만 하고 지난 세션 문서는 ‘모두 열기’ 로 넘긴다.
        bool bindOnly_ = false;
        // 상위 찾기로 고른(또는 하나뿐인) 루트에 이 창을 묶고 되돌리기 알림을 띄운다.
        void openAncestor(const QString& Root, const QString& Path, const QString& Mode);
        void refreshExplorerRecent();
        void buildExplorer();
        void connectExplorer();
        void refreshExplorer();
        void applyExplorerPreferences();
        QString activeDocumentFolder() const;
        void showOpenFolderDialog();
        void openInEditor(const QString& Path, bool Folder);
        bool bindWorkspace(const QString& Root, WorkspaceOrigin Origin, const std::optional<workspace::State>& Remote = {});
        bool openRemoteWorkspace(const QString& Root, WorkspaceOrigin Origin, bool BindOnly = false, const QString& File = {});
        void ancestorOpened(const QString& File);
        void refreshComputers();
        QString displayPath(const QString& Path) const;
        QString folderName(const QString& Root) const;
        void renameRemote(const QString& Path, const QString& NewName);
        void unbindWorkspace();
        void restoreWorkspaceDocuments(const workspace::State& State, bool Layout);
        void scheduleWorkspaceSave();
        void saveWorkspace();
        workspace::State captureWorkspace() const;
        workspace::Store workspaceStore() const;
        void scanWorkspaceProjects();
        void scanRemoteProjects();
        void buildWhenLoaded(const std::shared_ptr<Tab>& Target, const QString& Folder);
        void recordRecentWorkspace(const QString& Root);
        void considerAncestors(const QString& Path, const QString& Mode);
        void applyAncestorResult(const QString& Path, const QString& Mode, const QList<workspace::Candidate>& Candidates);
        void undoAncestorWorkspace();
        void openRemainingSessionDocuments();
        void explorerRename(const QString& Path, const QString& NewName);
        void openFromExplorer(const QString& Path, bool Beside);
        // 사용자가 연 문서(명령줄 · 대화 상자 · 끌어 놓기 · 최근): 열고 나서 상위 워크스페이스를 찾는다.
        QJsonObject openByUser(const QString& Path, const QString& AncestorMode = QStringLiteral("plain"));
    };
}
