#pragma once
#include "commandWindow.hpp"
#include <utility>
#include <QObject>
#include <QPointer>
#include <QPersistentModelIndex>
#include <QVariantMap>
#include <QStringList>
#include <QHash>
#include <QSet>
#include <optional>
#include "UniqueLibs/previewDocumentKey.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/commands/commandBus.hpp"
#include "commonLibs/commands/automation.hpp"
#include "commonLibs/scripting/scriptApi.hpp"
#include "HyperCommander/UIs/panelSet.hpp"

class QWidget;
class CmpPanel;
class CFSModel;
class CGridView;
class FileJobUi;
class QtViewerHost;
class CQuickView;
class QuickVideo;
class CSoloMode;
class CTabManager;
class CWorkspaceUi;
class QAction;
class QJsonArray;
class QVBoxLayout;
namespace fm::ui { class FunctionKeyBar; }
namespace hc::tag { class TagView; }
namespace hc::document { class DocumentOpenController; }
namespace hc::audio { class AudioSession; }
namespace hc::ui { class AudioPopover; struct FileOperationDialogRequest; }
namespace hc::ui { class UserMenu; }
namespace hc::ui { class QuickFindController; }
namespace hc::sys { class SystemCommands; }
namespace hc::registry { class RegistryCommands; }
namespace hc::environment { class EnvironmentCommands; }
namespace hc::ui { struct CommandState; enum class InlineRenameResult; }
namespace hc::filecontext { struct ContextTarget; }
namespace hc::comic { class ComicUi; class OnlineLookup; }
namespace hc::remote::panel { struct PeerWork; }
namespace hc::operations { struct ArchiveMoveEndpoint; }
namespace hc::recycle { class RecycleUi; }

std::shared_ptr<hc::commands::IExecutor> MakeQtExecutor(QObject* Owner);

class CommandUiBridge : public QObject
{
    friend struct CommandWindowTests;
    friend class CommandScope;
    friend class CCommandMgr;
    QHash<const QObject*, QPointer<CommandWindow>> roots_;
    QHash<QString, QPointer<CFSModel>> models_;
    QList<QPointer<CommandWindow>> windows_;
    QList<CommandOrigin> scopes_;
public:
    explicit CommandUiBridge(QWidget* Main);
    ~CommandUiBridge() override;
    CommandWindow* Attach(QWidget* Main);
    void Detach(QWidget* Main);
    CommandWindow* Current() const;
    CommandWindow* For(const QObject* Receiver) const;
    template<class F> bool RunFrom(const QObject* Receiver, F&& Invoke)
    {
        auto* Window = For(Receiver);
        if (!Window) return false;
        CommandScope Scope(*this, CommandOrigin{Window});
        std::forward<F>(Invoke)(Window);
        return true;
    }
    // 패널 하나의 신호를 받는다. 처음 패널은 만들어질 때 받고, 나중에 생긴 패널은 메인 창이 알린다. 없어지기 직전에는 놓는다.
    void BindPanel(CmpPanel* Panel);
    CommandOrigin CaptureOrigin() const;
    bool CurrentTab(const CommandOrigin& Origin) const;
    std::function<void()> DragSelection(CGridView* Source, const QStringList& Paths) const;
    CommandWindow* NotifyAt(const CommandOrigin& Origin) const;
    bool ExecuteFrom(const QObject* Receiver, const QString& Id, const QModelIndex& Index = {});
    void ReleasePanel(CmpPanel* Panel);
    void OpenMediaDialogForFile(const QString& Path) { showMediaDialog({}, {Path}); }
    hc::storage::Task<hc::commands::CommandOutcome> Dispatch(const QString& Id, const QVariantMap& Parameters,
        const QString& Source, const QModelIndex& Index = {});
    hc::storage::Task<hc::commands::CommandOutcome> DispatchInvocation(hc::commands::CommandInvocation Invocation);
    hc::storage::CommandContext Capture(const QModelIndex& Index = {});
    bool DispatchFolder(const QModelIndex& Index);
    void PromptFileOperation(const QString& Id, const QString& Source, const QModelIndex& Index = {});
    void PromptLinkCreation(const QModelIndex& Index = {});
    void PromptFileTools(bool Rename, const QModelIndex& Index = {}, const QString& Preset = {}, hc::tag::TagView* Tags = nullptr);
    void ShowProperties(const QStringList& Paths);
    void RenameTagFile(hc::tag::TagView* Tags, const QModelIndex& Index, const QString& Name);
    void PromptFileAttributes(const QModelIndex& Index = {});
    void AllowInternetBlock(const QModelIndex& Index = {});
    void PromptMedia(const QModelIndex& Index);
    void PromptArchive(bool Extract, const QModelIndex& Index = {});
    // 패널이 하나뿐이고 폴더 하나를 골랐으면 그 폴더만 들어 있다. 비교할 폴더는 실행할 때 묻는다.
    hc::storage::Result<QStringList> CompareArguments(const QModelIndex& Index = {});
    // 단독 전환 키. 같은 명령이라도 F11 처럼 혼자 누르는 키는 미리 보기에서 전체 화면 키가 된다.
    bool PressSoloKey(bool Modified);
    // Ctrl+Tab. 전환 창이 맡았으면 true.
    bool StepTab(int Delta);
    // 워크스페이스 화면이 새로 생기면 그 단독 모드의 신호를 잇는다.
    void BindSolo(CSoloMode* Mode);
    // 워크스페이스를 떠나기 직전과 다른 워크스페이스가 앞에 온 뒤.
    void LeaveWorkspace();
    void EnterWorkspace();
    CWorkspaceUi* Workspaces() const { return Current() ? Current()->workspaces_ : nullptr; }
    bool ExecuteCommand(const QString& Id, const QModelIndex& Index = {});
    void OpenRegistryImport(CFSModel* Model, const QModelIndex& Index);
    void OpenRegistrySourceEditor(const QString& Path);
    void ShowShellMenu(const QModelIndex& Index = {});
    // HC 문맥 메뉴(설계 261110). 명령으로 열면 커서 행 아래에 연다.
    void ShowContextMenu(const QModelIndex& Index = {});
    // View의 목록에서 메뉴를 열고 고른 항목을 실행한다. Cursor는 원본 모델 색인, Anchor는 전역 논리 좌표.
    // Background면 현재 폴더 메뉴. Keyboard면 로컬 고정 디스크의 지연 판정을 잠깐 기다린다.
    bool ExecFileContextMenu(CGridView* View, const QModelIndex& Cursor, bool Background, const QPoint& Anchor, bool Keyboard);
    QAction* Action(const QString& Id) const;
    void RefreshShortcutLabels();
    bool ReloadMenu();
    void RefreshFunctionBar();
    // 터미널에 들어가거나 나올 때만 기능 키 막대를 바꾼다. 화면이 바뀌는 중에 불려도 막대를 다시 만들지 않는다.
    void SyncTerminalKeys();
    void ApplyPackageVerification();
    bool CancelClipboard();
    // 평면 보기 열거 중이면 열거만 멈춘다(Esc). 결과는 남는다.
    bool CancelFlatListing();
    // 열 · 사용자 정의 열 설정을 연다. FlatProfile이 있으면 그 평면 폴더 세트를 고른 상태로 연다.
    void ShowColumnSettings(CGridView* View, const QUuid& FlatProfile = {});
    // 압축 파일 안을 보고 있는 목록에 파일을 넣을 수 없는 이유. 넣을 수 있으면 비어 있다.
    QString PackBlocked(const CFSModel* Model) const;
    // Internal remote drags carry source snapshots. Native drops are imported asynchronously.
    // A folder inside an archive is given as its serialized location.
    void DropFiles(const QStringList& Paths, const QString& Destination, Qt::DropAction Action,
                   std::vector<hc::operations::OperationSource> RemoteSources = {}, std::function<void()> RemoveSelection = {});
    bool HasFileClipboard() const { return clipboard_.has_value() || clipboardImporting_ || !clipboardRemote_.isEmpty(); }
    // 휴지통을 보고 있는 목록에 놓은 파일. 확인을 받고 항목이 있던 드라이브의 휴지통으로 보낸다.
    void DropToBin(const QStringList& Paths, CFSModel* Bin);
    hc::recycle::RecycleUi* Recycle() const { return Current() ? Current()->recycle_ : nullptr; }
    FileJobUi* FileJobs() const { return fileJobs_; }
    hc::audio::AudioSession* Audio() const { return audio_; }
    // 패널 화면 순서로 같은 폴더의 오디오를 모아 Index 항목부터 재생한다. 엔진을 쓸 수 없거나
    // 대상이 아니면 false(호출자는 기존처럼 연결 프로그램을 연다).
    bool StartAudioPreview(CmpPanel* Panel, const QModelIndex& Index);
    void LocateAudio();
    void ReloadVideoSettings();
    void MinimizeVideo();
    void HideVideoToTray();
    // 파일 목록의 Esc 로 미리 듣기를 끝낸다(재생·일시정지·오류 표시 모두). 끝낼 것이 없으면 false.
    bool CancelAudioPreview();
    bool HasAudioPreview() const;
    // 프로세스·서비스 명령. Source는 명령을 부른 시스템 보기나 상세 보기(없으면 활성 패널).
    bool ExecuteSystemCommand(const QString& Id, const QVariant& Argument = {}, QObject* Source = nullptr);
    // 레지스트리 · 환경 변수 · 프로세스 · 서비스 화면의 상세를 Into 에 연다. 되살릴 때 쓰며 키 입력은 옮기지 않는다.
    bool OpenToolDetail(QWidget* Tool, CmpPanel* Into);
    hc::sys::SystemCommands* System() const { return Current() ? Current()->system_ : nullptr; }
    hc::document::DocumentOpenController* DocumentOpener() const { return documents_; }
    QtViewerHost* Viewers() const { return viewers_; }
    // Source 의 목록 옆에 보관해 둔 문서를 연다. 지금 보이는 워크스페이스에만 연다.
    bool ResumeDocument(CmpPanel* Source, CmpPanel* Into, const hc::storage::Locator& At, const QString& Session);
    hc::environment::EnvironmentCommands* Environment() const { return Current() ? Current()->environmentCommands_ : nullptr; }
    hc::comic::ComicUi* Comics() const { return Current() ? Current()->comics_ : nullptr; }
    std::shared_ptr<hc::commands::EventHub> Events() const { return events_; }
    hc::automation::Host AutomationHost();
    std::shared_ptr<hc::script::IScriptHostApi> ScriptApi(std::set<std::string> Permissions);
private:
    std::map<std::string, CommandOrigin> origins_;
    std::map<std::string, CommandOrigin> jobOrigins_;
    QHash<QString, CommandOrigin> documentOrigins_;
    std::optional<bool> verifyPackagesOnOpen_;
    hc::storage::Result<hc::commands::CommandOutcome> executeClipboard(const hc::commands::CommandInvocation& Invocation, CFSModel* Model);
    void refreshClipboardVisuals();
    bool ownsFileClipboard() const;
    void updateClipboard();
    hc::storage::Result<hc::commands::CommandOutcome> pasteLocations(hc::operations::FileOperationRequest Target, const hc::commands::CommandInvocation& Invocation,
        std::optional<hc::operations::ArchiveMoveEndpoint> Pack);
    // 압축 파일에 넣는 작업 하나. 원본은 모두 한 공급자의 항목이다. Source와 Pack은 이 PC의 압축 파일일 때만 있다.
    hc::storage::Result<hc::operations::JobHandle> submitIntoArchive(hc::operations::FileOperationRequest Request,
        std::optional<hc::operations::ArchiveMoveEndpoint> Source, std::optional<hc::operations::ArchiveMoveEndpoint> Pack,
        const hc::storage::OperationContext& Context, bool Deferred, bool Background, bool Foreground);
    // 붙여넣거나 끌어다 놓은 항목을 압축 파일에 넣는다. 시작한 작업마다 Submitted를 부르고 첫 작업을 돌려준다.
    hc::storage::Result<hc::operations::JobHandle> addToArchive(hc::operations::FileOperationRequest Request,
        std::optional<hc::operations::ArchiveMoveEndpoint> Pack, const hc::storage::OperationContext& Context,
        const std::function<void(const std::string&)>& Submitted);
    bool clipboardExternal_ = false, clipboardImporting_ = false;
    quint64 clipboardGeneration_ = 0;
    std::stop_source clipboardImportStop_;
    std::optional<hc::operations::FileOperationRequest> clipboard_;
    QByteArray clipboardToken_;
    QSet<QString> cutKeys_;
    QString cutRoot_;
    std::vector<hc::storage::Locator> clipboardLocations_;
    QStringList clipboardRemote_; // HyperSearch가 복사한 위치. 그 PC에는 붙여 넣을 때 묻는다.
    std::map<std::string, QByteArray> clipboardMoves_;
    hc::storage::Result<QStringList> compareArguments(const hc::storage::CommandContext& Context, CFSModel* Model);
    hc::ui::CommandState contextCommandState(const QString& Id, const QVariantMap& Parameters, const hc::filecontext::ContextTarget& Target,
        CGridView* View, bool CompareAvailable);
    QJsonArray userContextItems();
    QString contextMenuFile() const;
    void editContextMenuFile();
    // 선택(없으면 커서 행)의 로컬 · SMB 경로. Files면 폴더를 빼고, Limit을 넘거나 네이티브가 아닌 항목이 있으면 빈 목록.
    QStringList nativeTargetPaths(const QModelIndex& Index, bool Files, int Limit, QString* Reason = nullptr);
    void navigateLinkTarget(const QModelIndex& Index);
    void runAsAdmin(const QModelIndex& Index);
    void openWith(const QModelIndex& Index);
    void showProperties(const QModelIndex& Index);
    void computeHashes(const QModelIndex& Index);
    void statusMessage(const QString& Text, int Timeout = 6000);
    void bindModels();
    void initializeWindow(CommandWindow* Window);
    void createActions();
    template<class... Args, class F> auto onWindow(F Invoke)
    {
        return [Bridge = QPointer<CommandUiBridge>(this), Window = QPointer<CommandWindow>(Current()),
                Invoke = std::move(Invoke)](Args... Values) {
            if (!Bridge || !Window || !Window->Main()) return;
            CommandScope Scope(*Bridge, CommandOrigin{Window});
            Invoke(Values...);
        };
    }
    CommandWindow& ui() const { auto* Window = Current(); Q_ASSERT(Window); return *Window; }
    QPointer<QWidget> mainWidget() const { auto* Window = Current(); return Window ? Window->main_ : QPointer<QWidget>{}; }
    QPointer<CmpPanel> activePanel() const { auto* Window = Current(); return Window ? Window->activePanel_ : QPointer<CmpPanel>{}; }
    void createCommandUi();
    CSoloMode* solo() const;
    CTabManager* tabs() const;
    void refreshTabCommands();
    void refreshActionState();
    // 제출 단계의 실패는 진행 창이 없으므로 여기서 알린다.
    void submitFileInvocation(hc::commands::CommandInvocation Invocation, const QString& Id);
    // 휴지통이 걸린 요청을 원래 이름 · 권한 · 기록 정리에 맞게 고친다. 휴지통으로 들어가는 요청은 거절한다.
    hc::storage::Result<hc::storage::Unit> prepareRecycle(hc::operations::FileOperationRequest& Request, CFSModel* Model);
    void finishCreatedFolderNavigation();
    void finishCreatedFileFocus();
    void submitInlineRename(const QModelIndex& Index, const QString& Name, std::function<void(hc::ui::InlineRenameResult)> Completion);
    // An archive which one of our jobs is changing. Its listed entries are outdated once the job is done.
    bool archiveChanging(const hc::storage::Locator& At);
    void followInlineRename(CFSModel* Model, const std::string& Id, const std::string& Correlation, const QString& From, const QString& To);
    void playPauseAudio();
    QModelIndex commandIndex() const;
    void openDataPlugin(bool Metadata, bool Dopus = false);
    void showMediaDialog(const hc::storage::CommandContext& Context, const QStringList& Paths, std::shared_ptr<void> Lease = {});
    void openIso(bool Inspect);
    void openArchive(std::string InitialFormat = {});
    void extractArchive();
    void submitOnPeer(hc::remote::panel::PeerWork Work, const hc::storage::CommandContext& Context, const QString& Title, std::vector<hc::storage::Locator> Affected);
    void openSearch();
    CFSModel* findModel(const std::string& TabId) const;
    bool executeBook(const QString& Id);
    CmpPanel* bookTarget() const;
    CPanelSet* panels() const;
    // 보이는 워크스페이스의 열린 빠른 보기.
    CPanelSet::QuickState* quickIfOpen() const;
    CPanelSet::QuickState& quick() const;
    mutable CPanelSet::QuickState emptyQuick_;
    // Model 의 패널에서 파일을 보낼 폴더의 목록(대상 패널). 쓸 폴더가 없으면 nullptr.
    CFSModel* targetFolder(CFSModel* Model) const;
    void FillCopyTargets(hc::ui::FileOperationDialogRequest& Request, const CmpPanel* From) const;
    std::optional<hc::storage::Locator> CopyTarget(const QString& WorkspaceId, const QString& PanelId, QString* TabId) const;
    hc::storage::Result<hc::commands::CommandOutcome> startCompare(const QStringList& Arguments);
    // 시스템 보기가 덮은 현재 탭에 온 탭 명령(hc.tab.*)인가
    bool systemTabCommand(const hc::commands::CommandInvocation& Invocation) const;
    hc::storage::Result<hc::commands::CommandOutcome> execute(const hc::commands::CommandInvocation& Invocation);
    hc::storage::CommandContext captureFiles(const QModelIndex& Index, bool Single);
    hc::storage::Result<hc::commands::CommandOutcome> executeFile(const hc::commands::CommandInvocation& Invocation, CFSModel* Model);
    hc::storage::Result<hc::commands::CommandOutcome> executeViewer(const hc::commands::CommandInvocation& Invocation, CFSModel* Model);
    hc::storage::Result<std::string> captureDocument(const hc::commands::CommandInvocation& Invocation, CFSModel* Model);
    // 서버 파일의 권한 창과, 로컬 파일을 모아 보이는 플러그인의 보기 · 편집(commandPluginFiles.cpp).
    bool promptPermissions(const hc::storage::Locator& Where, const std::vector<hc::storage::EntrySnapshot>& Entries);
    bool openLinkedFiles(const QString& Id, const std::vector<hc::storage::EntrySnapshot>& Entries);
    hc::storage::Result<hc::commands::CommandOutcome> executeDocument(const hc::commands::CommandInvocation& Invocation, CFSModel* Model);
    void refreshPreview();
    QString previewKey(const CFSModel* Model, const QModelIndex& Index) const;
    // 목록의 커서 위치를 미리 보기 도구 줄에 알린다.
    void syncPreviewPosition();
    void stepPreview(int Delta);
    // 전체 화면에서 넘겨 본 마지막 파일을 목록에서 고른다. 같은 파일을 다시 열지는 않는다.
    void adoptPreview(const QString& Path);
    // 숨은 패널의 폴더를 바꾸는 작업이 있으면 그 진행률을 탭 줄 단추에 보인다.
    void syncHiddenProgress();
    std::function<void()> captureSelectionRemoval(const hc::storage::CommandContext& Context) const;
    void rememberJobSelection(const std::string& Id, const hc::storage::CommandContext& Context);
    friend class QuickVideo;
    QuickVideo* video_ = nullptr;
    bool openQuick(CmpPanel* SourcePanel, CmpPanel* Into = nullptr);
    void closeQuick();
    void returnQuickFocus();
    std::shared_ptr<hc::commands::IExecutor> executor_;
    std::shared_ptr<hc::commands::CommandRegistry> registry_;
    std::shared_ptr<hc::commands::EventHub> events_;
    std::unique_ptr<hc::commands::CommandDispatcher> dispatcher_;
    hc::commands::EventSubscription errorSubscription_;
    hc::commands::EventSubscription acceptedSubscription_;
    hc::commands::EventSubscription completedSubscription_;
    QList<CFSModel*> openModels() const;
    bool sameTab(const CommandOrigin& Origin) const;
    bool matchesOrigin(const CommandOrigin& Origin) const;
    bool sameSelection(const CommandOrigin& Origin, const hc::storage::CommandContext& Before);
    FileJobUi* fileJobs_ = nullptr;
    std::unique_ptr<hc::comic::OnlineLookup> comicLookup_;
    class ComicBridge;
    class RecycleBridge;
    // 제출할 때 정한 상관 번호로 기다리는 완료 처리. 작업 번호가 생기면 jobCompletions_ 로 옮긴다.
    std::map<std::string, std::function<void(const hc::operations::JobResult&)>> pendingCompletions_;
    // Called once after the lists were told to read again.
    std::map<std::string, std::function<void(const hc::operations::JobResult&)>> jobCompletions_;
    QtViewerHost* viewers_ = nullptr;
    hc::audio::AudioSession* audio_ = nullptr;
    void createAudioUi(QWidget* Window);
    void refreshAudioActions();
    void refreshNowPlayingAnimation();
    hc::document::DocumentOpenController* documents_ = nullptr;
    // 휴지통이 바꾸는 기능 키 이름: 0 없음, 1 휴지통 안( 삭제 = 영구 삭제 ), 2 반대 패널이 휴지통( 이동 = 휴지통으로 )
    int recycleCaptions() const;
    bool terminalActive() const;
    void showTerminalKeys(QVBoxLayout* Layout, fm::ui::FunctionKeyBar* Old, bool Visible);
    QList<hc::ui::DocumentKey> documentKeys() const;
    void showDocumentKeys(QVBoxLayout* Layout, fm::ui::FunctionKeyBar* Old, const QList<hc::ui::DocumentKey>& Keys, bool Visible);
    std::map<std::string, std::vector<hc::storage::Locator>> affectedLocations_;
    std::map<std::string, std::function<void()>> jobSelections_;
    std::map<std::string, QPointer<hc::tag::TagView>> tagRenames_;
    std::map<std::string, std::function<void(hc::ui::InlineRenameResult)>> inlineRenameCompletions_;
    struct CreatedFolderNavigation { std::string tab_; hc::storage::Locator source_, target_; QPointer<CFSModel> model_; bool ready_ = false; };
    std::map<std::string, CreatedFolderNavigation> createdFolderNavigation_;
    struct CreatedFileFocus { std::string tab_; hc::storage::Locator source_; QPointer<CFSModel> model_; QString name_; bool ready_ = false; };
    std::map<std::string, CreatedFileFocus> createdFileFocus_;
};
