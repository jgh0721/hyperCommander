#pragma once
#include "pluginHost/hostedViewerSession.hpp"
#include "document/imagePerformance.hpp"
#include <QPointer>
#include <QWidget>
#include <QElapsedTimer>
#include <atomic>

class QLabel;
class QProgressBar;
class QTimer;
class QtPluginViewerController final : public QObject
{
    Q_OBJECT
public:
    QtPluginViewerController(QWidget* Main, hc::plugins::PluginViewerService::MaterializerFactory Factory, int PreviewIdleMs = 60000);
    ~QtPluginViewerController() override;
    hc::storage::Result<std::shared_ptr<hc::plugins::HostedViewerSession>> Prepare(QWidget* Anchor,
        hc::plugins::PluginViewerOptions Options);
    hc::storage::Result<std::shared_ptr<hc::plugins::HostedViewerSession>> Open(QWidget* Anchor,
        hc::plugins::PluginViewerOptions Options, std::shared_ptr<hc::storage::IContentSource> Source);
    hc::storage::Result<std::shared_ptr<hc::plugins::HostedViewerSession>> OpenAutomatic(QWidget* Anchor,
        std::vector<hc::plugins::PluginViewerOptions> Candidates, std::shared_ptr<hc::storage::IContentSource> Source,
        hc::plugins::PluginViewerSelectionPolicy Policy);
    void Retire(QWidget* Anchor, const std::shared_ptr<hc::plugins::HostedViewerSession>& Session);
    // Interacted: the user entered the preview, so it can hold an edit. Then the helper is handed out again
    // only after it reported that every document closed; otherwise the next document may follow at once.
    bool CachePreview(QWidget* Anchor, const std::shared_ptr<hc::plugins::HostedViewerSession>& Session,
        const hc::plugins::PluginViewerOptions& Options, bool Interacted = false);
    // Keeps the cached helper while Owner is on screen: its preview is only waiting for the next selection.
    void HoldPreview(QWidget* Owner);
    struct CachedPreview { QPointer<QWidget> anchor_; std::shared_ptr<hc::plugins::HostedViewerSession> session_; };
    CachedPreview TakePreview(const hc::plugins::PluginViewerOptions& Options);
    // Window가 사라지기 전에 부른다. 정리 중인 화면을 남은 창 Next로 넘긴다.
    void ReleaseWindow(QWidget* Window, QWidget* Next);
    void CloseAll();
    bool IsIdle() const;
    // 모두 닫고 끝나기를 기다리는 동안에는 새 뷰어를 띄우지 않는다.
    void SetClosing(bool On) { closing_ = On; }
private:
    void park(QWidget* Anchor);
    void collect();
    void follow();
    bool held() const;
    struct Record { QPointer<QWidget> anchor_; std::shared_ptr<hc::plugins::HostedViewerSession> session_; };
    std::vector<Record> records_;
    QPointer<QWidget> parking_;
    CachedPreview previewCache_;
    std::optional<hc::plugins::PluginViewerOptions> previewOptions_;
    std::uint64_t previewClearSequence_ = 0;
    QByteArray previewFiles_;
    QElapsedTimer previewIdle_;
    int previewIdleMs_ = 60000;
    bool previewInteracted_ = false, closing_ = false;
    std::vector<QPointer<QWidget>> holders_;
    std::unique_ptr<hc::plugins::PluginViewerService> service_;
    QTimer* timer_ = nullptr;
};

class QtPluginViewerSurface final : public QWidget
{
    Q_OBJECT
public:
    explicit QtPluginViewerSurface(QtPluginViewerController* Controller, QWidget* Parent = nullptr);
    ~QtPluginViewerSurface() override;
    static bool IsFormatRejection(const QString& Code);
    void Prepare(hc::plugins::PluginViewerOptions Options);
    void Open(hc::plugins::PluginViewerOptions Options, std::shared_ptr<hc::storage::IContentSource> Source);
    void OpenDocument(hc::plugins::PluginViewerOptions Options, std::shared_ptr<hc::storage::IContentSource> Source);
    void ForceStop();
    void OpenAutomatic(std::vector<hc::plugins::PluginViewerOptions> Candidates,
        std::shared_ptr<hc::storage::IContentSource> Source, hc::plugins::PluginViewerSelectionPolicy Policy);
    hc::plugins::PluginViewerDetails Details() const;
    void Close();
    void RequestArchiveClose();
    void Execute(const QString& Command);
    void Search(const QString& Text, bool Backward);
    bool CanSearch() const;
    hc::storage::Result<std::uint64_t> SendDocument(QJsonObject Request);
    hc::storage::Result<std::uint64_t> OpenDocuments(std::vector<hc::plugins::HostedViewerSession::DocumentInput> Inputs);
    bool ReusePreview(const hc::plugins::PluginViewerOptions& Options, std::shared_ptr<hc::storage::IContentSource> Source);
    bool OpenPrepared(std::vector<hc::plugins::HostedViewerSession::DocumentInput> Inputs);
    bool IsReady() const;
    void SetReturnKey(QKeyCombination Key);
    bool WasInteracted() const;
    void EnterPreview();
    // 들어가기 전으로 되돌린다. 고친 내용이 없을 때만 부른다. 다음 클릭이나 키는 다시 들어간 것으로 친다.
    void LeavePreview();
    // HyperCommander 창이 모니터 전체를 쓰는 동안 문서는 메뉴와 도구 줄을 접는다. Key 는 도움말에 보일 키 이름이다.
    void SetFullscreen(bool Active, const QString& Key = {});
    hc::viewer::ViewerSnapshot Snapshot() const;
signals:
    void Ready(const QString& SessionId);
    void Failed(const QString& Code);
    void NoMatch();
    void CloseRequested();
    void ReturnFocusRequested();
    void ActivityChanged(const QString& Text);
    void DocumentViewChanged();
    void DocumentActivated();
    // 문서 안에서 전체 화면 단추나 키를 눌렀다. 창을 바꾸는 일은 받는 쪽이 한다.
    void FullscreenRequested(bool Enter);
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
    void focusInEvent(QFocusEvent* Event) override;
private:
    void open(std::vector<hc::plugins::PluginViewerOptions> Candidates,
        std::shared_ptr<hc::storage::IContentSource> Source, std::optional<hc::plugins::PluginViewerSelectionPolicy> Policy, bool Preparing = false, bool Document = false);
    QJsonObject lastView_;
    int previewWheel_ = 0;
    void beginPreparation(const QString& Name);
    void poll();
    void observe();
    void showPreparation();
    void resizeNative();
    QPointer<QtPluginViewerController> controller_;
    QPointer<QWidget> anchor_;
    QWidget* preparation_ = nullptr;
    QLabel* preparationImage_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* preparationDetail_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QElapsedTimer preparationElapsed_;
    QTimer* timer_ = nullptr;
    std::shared_ptr<hc::plugins::HostedViewerSession> session_;
    std::shared_ptr<std::atomic_bool> notified_;
    std::unique_ptr<hc::document::ImageTraceSpan> presentationTrace_;
    bool appearancePending_ = true;
    bool ready_ = false, preparing_ = false;
    // The document being prepared is on screen, at least its first part.
    bool preparedShown_ = false;
    bool markdownPending_ = false;
    bool loadFailureReported_ = false;
    bool preview_ = false, interacted_ = false, documentTab_ = false;
    // The first press reaches the viewer; the keyboard follows once the left button is up.
    bool pressThrough(QPoint Screen, bool Right);
    QTimer* pressed_ = nullptr;
    std::optional<hc::plugins::PluginViewerOptions> previewOptions_;
    std::uint64_t preparedSequence_ = 0;
    std::uint64_t archiveCloseSequence_ = 0;
    QByteArray previewFiles_;
    QString lastSearch_, clipboardToken_, activity_;
    void syncFullscreen();
    bool fullscreen_ = false, fullscreenPending_ = false;
    QString fullscreenKey_;
    int hostRequest_ = 0;
    QKeyCombination returnKey_;
};
