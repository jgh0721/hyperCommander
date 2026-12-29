#pragma once
#include <QObject>
#include "ProductContants.hpp"
#include "jobs/fileJobService.hpp"
#include "permissionJobController.hpp"
#include "renameJobController.hpp"
#include "remote/peerJobs.hpp"
#include <QPointer>
#include <QJsonObject>
#include "commonLibs/operations/moveOperation.hpp"

class QWidget;
class QDialog;
class QComboBox;
class QLabel;
class QProgressBar;
class QPlainTextEdit;
class QLineEdit;
class QPushButton;
class QTimer;
class QTreeWidget;
class QCheckBox;
class QSpinBox;
class QGridLayout;
class QBoxLayout;
class QAction;
class QScrollArea;
class QSplitter;
class QStackedWidget;
class QTabBar;
namespace fm::ui { class TransferGraph; class DialogHeader; class ReorderListWidget; }
namespace hc::ui { class FileJobInteraction; }
namespace hc::media { class MediaDialog; }

class FileJobUi : public QObject, public hc::permissions::JobController, public hc::filetools::RenameJobController
{
public:
    FileJobUi(QWidget* Main, std::shared_ptr<hc::commands::EventHub> Events);
    ~FileJobUi() override;
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::operations::FileOperationRequest Request,
        hc::storage::OperationContext Context, bool Deferred = false, bool Background = false, bool ShowForeground = true, bool Companions = true, const std::string& Retry = {});
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::operations::ArchiveOperationRequest Request,
        hc::storage::OperationContext Context, bool Deferred = false, bool Background = false, bool ShowForeground = true);
    hc::operations::JobScheduler& Scheduler() { return scheduler_; }
    bool IsUiPending(const std::string& Id) const { return pending_.contains(Id); }
    // 창을 닫으면 취소되는 작업. 다른 PC 에서 이어지는 것은 들어가지 않는다.
    QList<hc::operations::JobSnapshot> ClosingJobs() const;
    // 창을 닫지 않고 트레이에 숨기기만 한다. 작업은 계속한다.
    void KeepOnClose(bool On) { keepOnClose_ = On; }
    // 작업을 취소하고 끝나기를 기다렸다가 창을 다시 닫는 중이다.
    bool IsClosing() const { return closing_; }
    // 취소한 작업이 아직 끝나지 않았다. 끝나는 대로 창을 다시 닫는다.
    bool Draining() const { return closing_ && blocksClosing(); }
    // 작업은 모두 정리했지만 뷰어를 기다리다가 끝내기를 그만두었다. 새 작업을 다시 받는다.
    void Reopen();
    // 작업을 정리한 뒤 다시 닫았는데 창이 남았다.
    std::function<void()> stayed_;
    // 메뉴 줄이 좁으면 파일 작업 단추를 그림과 숫자로 줄인다. 너비는 지금 모습과 상관없이 같은 값이다.
    void AttachWindow(QWidget* Window);
    void DetachWindow(QWidget* Window, QWidget* Next);
    bool Drain(QWidget* Window);
    void SetIndicatorCompact(bool On, QWidget* Window = nullptr);
    int IndicatorWidth(bool Compact, QWidget* Window = nullptr) const;
    // 기다린 뒤 창을 닫는 방법. 비어 있으면 창을 그냥 닫는다. 닫지 못했으면 false.
    std::function<bool()> retryClose_;
    using PreparedRetry = std::function<hc::storage::Result<hc::operations::PreparedJob>(const hc::operations::JobResult&, hc::storage::OperationContext)>;
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::operations::PreparedJob Job, const QString& Label,
        PreparedRetry Retry = {}, std::function<void(const std::string&)> Resubmitted = {}, bool Background = false, bool ShowForeground = true);
    void PresentConversion(hc::media::MediaDialog* Host, const std::string& Id);
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::operations::MoveOperationRequest Request,
        hc::storage::OperationContext Context, bool Deferred = false, bool Background = false);
    // 다른 PC가 실행할 작업. 진행과 질문은 이 창에서 보이고 파일 내용은 오지 않는다.
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::remote::panel::PeerWork Work, bool ShowForeground = true);
    // 다른 PC의 압축 파일에 넣을 항목을 이 PC가 먼저 보내는 작업. 보내기는 파일 복사와 같은 설정을 따른다.
    hc::storage::Result<hc::operations::JobHandle> Submit(hc::remote::panel::PeerWork Work, hc::operations::FileOperationRequest Request,
        hc::storage::OperationContext Context, bool ShowForeground = true);
    std::shared_ptr<hc::operations::IFileElevationService> ElevationService() const;
    // 삭제·이동·이름 변경 직전에 원본 경로를 알린다. 미리 듣기가 그 파일을 놓도록 쓴다.
    using MutationSubmitted = std::function<void(const std::string&)>;
    void SetBeforeMutation(std::function<MutationSubmitted(const QStringList&)> Hook) { beforeMutation_ = std::move(Hook); }
    QString SubmitSecurityJob(const QString& Path,bool Grant,const QJsonObject& Restore={}) override;
    QObject* RenameOwner() override { return this; }
    hc::operations::JobScheduler& RenameScheduler() override { return scheduler_; }
    hc::storage::Result<hc::operations::JobHandle> SubmitRename(hc::operations::PreparedJob Job, const QString& Label, bool Background = false, bool ShowForeground = true) override
    { return Submit(std::move(Job), Label, {}, {}, Background, ShowForeground); }
    bool BackgroundRename(const std::string& Id) override { return backgroundJob(Id); }
    // The caller shows a failure of this job itself.
    void ReportElsewhere(const std::string& Id) { reported_.insert(Id); }
    void Show(QWidget* Window = nullptr);
    // Quiet: 백그라운드에 자리가 없으면 알리지 않고 진행 창을 그대로 둔다.
    void Background(bool Quiet = false, QWidget* Window = nullptr);
    void ApplyDefaults();
    // track에서 호출한다. 완료를 처리할 수 있는 첫 신호보다 먼저 출발 창을 기록한다.
    struct Place {
        QPointer<QWidget> window_;
        QString workspace_, panel_;
    };
    const Place* JobPlace(const std::string& Id) const;
    QWidget* ParentFor(const std::string& Id) const;
    std::function<Place(const std::string&, const Place*)> onTracked_;
    std::function<QWidget*(const std::string&)> notificationWindow_;
    std::function<void(const std::string&, const hc::operations::FileOperationRequest&)> onResubmitted_;
    std::function<void(const hc::operations::JobResult&)> onFinished_;
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    friend class SmbTests;
    friend struct CommandWindowTests;
    std::map<std::string, Place> places_;
    MutationSubmitted reserveMutation(const hc::operations::FileOperationRequest& Request);
    hc::storage::Result<hc::operations::JobHandle> submitPeer(hc::remote::panel::PeerWork Work,
        bool ShowForeground, MutationSubmitted Bind, const std::string& Retry = {});
    static void transferSettings(hc::operations::FileOperationRequest& Request, hc::storage::OperationContext& Context);
    hc::storage::Result<hc::operations::JobHandle> track(hc::storage::Result<hc::operations::JobHandle> Submitted,
        hc::operations::FileOperation Operation, const std::string& Label, bool ShowForeground = true,
        MutationSubmitted* Bind = nullptr, const std::string& Retry = {});
    void controlAll(hc::operations::JobControl Control);
    bool backgroundJob(const std::string& Id, bool Quiet = false);
    void reorderSelected(int Direction);
    void retrySelected();
    // 실패 항목 재시도 — 작업 관리자의 '실패 항목 재시도'와 실패 대화상자(오류 화면 er-06)의 '다시 시도'가 같이 쓴다.
    void retryJob(const std::string& Id);
    bool canRetry(const std::string& Id) const;
    double measuredRate(const hc::operations::JobSnapshot& Snapshot) const;
    bool deletionJob(const hc::operations::JobSnapshot& Snapshot) const;
    bool acceptsControl(const hc::operations::JobSnapshot& Snapshot, hc::operations::JobControl Control) const;
    void updateManagerSelection(const hc::operations::JobSnapshot* Snapshot);
    void updateJobs();
    void updateManager();
    void showProgress(bool Foreground = true);
    void applyQueueOrder();
    void updateManagerLayout();
    void selectManagerJob(const std::string& Id);
    void controlSelected(bool Pause);
    void updateGraph(const hc::operations::JobSnapshot& Snapshot);
    void recordSamples(const std::vector<hc::operations::JobSnapshot>& Snapshots);
    void updateSelection();
    void updateProgressView(const hc::operations::JobSnapshot& Snapshot);
    void layoutProgressFooter();
    void fitProgressDialog();
    void loadResultPage(const std::string& Id);
    void answerWithSavedPassword(const std::string& Id, const std::string& Request);
    void updateInteractions(const std::vector<hc::operations::JobSnapshot>& Snapshots);
    // 서버와 끊겨 기다리는 작업: 연결별 작업 수를 알리고, 연결이 돌아오면 이어서 진행한다.
    void updateRemoteJobs(const std::vector<hc::operations::JobSnapshot>& Snapshots);
    void resumeRemoteJobs(const QString& Key);
    bool awaitsLink(const hc::operations::JobSnapshot& Snapshot) const;
    struct LinkRetry { std::string request_; uint64_t bytes_ = 0; int count_ = 0; };
    std::map<std::string, LinkRetry> linkRetries_;
    void showInteraction(const hc::operations::JobSnapshot& Snapshot, QWidget* Host = nullptr);
    void replyInteraction(const std::string& Id, const std::string& Request, hc::operations::InteractionChoice Choice, const QString& Value);
    void showInteractionDetails(const hc::operations::JobSnapshot& Snapshot);
    std::string selectedId() const;
    bool blocksClosing() const;
    std::shared_ptr<hc::operations::FileJobService> service_;
    std::shared_ptr<hc::remote::panel::PeerJobs> peers_;
    hc::operations::JobScheduler& scheduler_;
    std::map<std::string, hc::operations::JobHandle> pending_;
    std::map<std::string, QString> notifications_;
    std::set<std::string> reported_;
    int appliedConcurrency_ = hc::product::jobConcurrencyDefault;
    std::map<std::string, hc::operations::JobResult> results_;
    QPointer<QWidget> main_;
    class TaskbarProgress;
    struct WindowUi {
        QPointer<QPushButton> indicator_;
        bool compact_ = false;
        std::unique_ptr<TaskbarProgress> taskbar_;
    };
    std::map<QWidget*, WindowUi> windows_;
    bool managerAutoSize_ = true;
    QPointer<QObject> previousPermissionController_;
    QDialog* dialog_ = nullptr;
    QComboBox* jobs_ = nullptr;
    QLabel* status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QProgressBar* currentProgress_ = nullptr;
    QWidget *sourceBlock_ = nullptr, *destinationBlock_ = nullptr, *currentBlock_ = nullptr;
    bool progressResizePending_ = false;
    QWidget* pagesBlock_ = nullptr;
    QLabel *sourcePath_ = nullptr, *sourceName_ = nullptr, *destinationPath_ = nullptr, *destinationName_ = nullptr;
    QLabel *currentTitle_ = nullptr, *currentPercent_ = nullptr, *currentMetrics_ = nullptr;
    QLabel *overallTitle_ = nullptr, *overallPercent_ = nullptr, *overallMetrics_ = nullptr;
    QPushButton* graphToggle_ = nullptr;
    QWidget *footerLeft_ = nullptr, *footerRight_ = nullptr;
    QGridLayout* progressFooter_ = nullptr;
    QBoxLayout* metricsLayout_ = nullptr;
    QPlainTextEdit* details_ = nullptr;
    QPushButton* pause_ = nullptr;
    QPushButton* forcePathWait_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPointer<hc::ui::FileJobInteraction> interaction_;
    std::string interactionPasswordRequest_;
    std::string attentionRequest_;
    QTimer* timer_ = nullptr;
    bool closing_ = false, keepOnClose_ = false;
    QDialog* manager_ = nullptr;
    QTreeWidget* jobList_ = nullptr;
    QTabBar* filter_ = nullptr;
    QLineEdit* search_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel *queueHint_ = nullptr, *selectionSummary_ = nullptr, *backgroundUsage_ = nullptr;
    QSplitter* managerSplit_ = nullptr;
    bool managerSplitReady_ = false;
    QStackedWidget* managerLists_ = nullptr;
    QScrollArea* managerDetails_ = nullptr;
    fm::ui::ReorderListWidget* queueList_ = nullptr;
    QAction* clearHistory_ = nullptr;
    bool clearingHistory_ = false;
    std::string preparingRetry_;
    QLabel* metrics_ = nullptr;
    fm::ui::TransferGraph* graph_ = nullptr;
    QPushButton* managerPause_ = nullptr;
    QAction* managerCancel_ = nullptr;
    QPushButton* managerStart_ = nullptr;
    QPushButton* managerRetry_ = nullptr;
    QAction* queueUp_ = nullptr;
    QAction* queueDown_ = nullptr;
    QAction* managerForeground_ = nullptr;
    QPushButton* startQueue_ = nullptr;
    QAction* managerProgress_ = nullptr;
    QPushButton* managerRespond_ = nullptr;
    QPushButton* managerBlocker_ = nullptr;
    QPushButton* managerForcePathWait_ = nullptr;
    QSpinBox* concurrency_ = nullptr;
    std::map<std::string, hc::operations::FileOperationRequest> retryRequests_;
    struct PreparedRetryRecord { PreparedRetry build_; std::function<void(const std::string&)> submitted_; };
    std::map<std::string, PreparedRetryRecord> preparedRetries_;
    std::map<std::string, hc::storage::OperationContext> retryContexts_;
    QPushButton* managerOpen_ = nullptr;
    QString indicatorText_, indicatorShort_;
    std::function<MutationSubmitted(const QStringList&)> beforeMutation_;
    QCheckBox* autoClose_ = nullptr;
    bool detailed_ = false;
    bool appliedShowRecords_ = false;
    QLabel* notice_ = nullptr;
    std::string graphId_;
    qint64 graphElapsed_ = -1;
    qint64 graphTotal_ = -1;
    struct Sample { qint64 elapsed_; qint64 bytes_; bool paused_; };
    std::map<std::string, std::vector<Sample>> samples_;
    std::map<std::string, int> sampleKinds_;
    std::map<std::string, hc::operations::JobPhase> samplePhases_;
    std::map<std::string, QString> endpoints_;
    std::map<std::string, int> companionCounts_;
    std::map<std::string,QJsonObject> sizeFormats_;
    QPushButton* previousPage_ = nullptr;
    QPushButton* nextPage_ = nullptr;
    uint64_t resultOffset_ = 0, pageGeneration_ = 0;
    std::string resultPageId_;
    uint64_t loadedOffset_ = UINT64_MAX;
    std::vector<hc::operations::ItemOutcome> resultPage_;
    bool pageLoading_ = false;
    bool passwordDialogOpen_ = false;
    std::map<std::string, std::stop_source> passwordScopes_;
};
