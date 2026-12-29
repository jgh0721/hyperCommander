#pragma once
#include "qtViewerSurface.hpp"
#include <QElapsedTimer>
#include <QPointer>

class QDialog;
class QTimer;
class QtViewerHost final : public QObject
{
public:
    explicit QtViewerHost(QWidget* Main,
        hc::plugins::PluginViewerService::MaterializerFactory Factory = {}, QtViewerSurface::ViewerChoices Choices = {},
        QtViewerSurface::ViewerSelection Selection = {});
    ~QtViewerHost() override;
    void SetMain(QWidget* Window);
    bool Drain(QWidget* Window);
    void ReleaseWindow(QWidget* Window, QWidget* Next);
    std::function<QWidget*()> owner_;
    std::function<QList<QWidget*>()> windows_;
    QWidget* Owner() const { auto* Value = owner_ ? owner_() : nullptr; return Value ? Value : main_.data(); }
    QtViewerSurface* CreateSurface(QWidget* Parent);
    QDialog* OpenFull(std::shared_ptr<hc::storage::IContentSource> Source);
    QDialog* OpenPlugin(hc::plugins::PluginViewerOptions Options,
        std::vector<hc::plugins::HostedViewerSession::DocumentInput> Inputs, const QString& Title,
        std::function<void(bool, const QString&)> Completion = {},
        std::function<std::vector<hc::plugins::PluginViewerOptions>()> AutomaticViewers = {});
    void PreparePlugin(hc::plugins::PluginViewerOptions Options);
    // Keeps the helper of a closed preview while Owner is on screen.
    void HoldPreview(QWidget* Owner);
    void CloseAll();
    bool IsIdle() const;
    std::function<void(const QString&)> reviewPlugin_;
    // 끝내면 고친 내용이 사라지는 문서.
    struct LostDocument
    {
        QPointer<QWidget> view_;
        QString           name_;
        // 닫을 때 그 화면이 스스로 물을 수 있으면 true. 아니면 하나뿐이어도 끝내기 창에서 묻는다.
        bool              asks_ = true;
        // 물을 때의 내용. 버려도 된다고 하면 이것을 Drop 에 그대로 넘긴다.
        hc::ui::UnsavedItem content_ = {};
    };
    // 창을 닫을 때 저장하지 않은 문서를 묻지 않고 보관하게 한다. 비어 있으면 지금처럼 뷰어가 묻는다.
    struct Keeper
    {
        // 다시 켰을 때 그 문서를 열 자리가 있으면 보관을 마친 뒤 부를 일을 돌려준다. 없으면 빈 함수.
        std::function<std::function<void()>(const QtViewerSurface*)> place_;
        // 뷰어가 물어야 하는 문서가 숨은 화면에 있으면 보이게 한다.
        std::function<void(const QtViewerSurface*)> reveal_;
        // 창이 닫히지 않고 트레이에 숨는다. 고치던 미리 보기와 F3 창은 묻지도 닫지도 않는다.
        std::function<bool()> hiding_;
        // 문서 탭: 보관할 것이 없거나 이미 마쳤으면 true. 아니면 보관을 시작하고 false, 마치면 DocumentsDone 을 부른다.
        std::function<bool()> documents_;
        // 문서 탭: 보관할 수 없는 문서. drop_ 은 그 가운데 사용자가 버려도 된다고 한 것을 받는다. 닫기를 새로 시작하면 비어 있다.
        std::function<QList<LostDocument>()> losing_;
        std::function<void(const QList<LostDocument>&)> drop_;
        // 보관을 마쳤는데 창이 닫히지 않았다. 문서 탭을 다시 연다.
        std::function<void()> resume_;
        // 기다리다가 끝내기를 그만두었다. 이미 보관하느라 닫은 미리 보기를 다시 열고 새 작업을 받는다.
        std::function<void()> abandoned_;
        // 취소한 파일 작업이 끝나는 대로 창을 다시 닫는다. 그때까지 끝내기를 그만둔 것이 아니다.
        std::function<bool()> continues_;
    } keeper_;
    // 문서 탭의 보관이 끝났다. false 면 사용자가 끝내기를 그만두었다.
    void DocumentsDone(bool Kept);
    // 받아들인 끝내기를 끝까지 하지 못했다. 거둔 문서와 미리 보기를 되돌린다.
    void Abandon();
    // 끝내면 고친 내용이 사라지는 문서. 닫기 전에 한 번에 묻는 데 쓴다.
    QList<LostDocument> Losing() const;
    // 버려도 된다고 답한 것. 그 뒤에 고친 문서는 버리지 않고 다시 묻는다.
    void Drop(const QList<LostDocument>& Items);
    // 이미 받아들인 끝내기를 이어 가는 중이다. 이때 다시 온 닫기는 새 끝내기가 아니다.
    bool Closing() const { return retrying_ || (main_ && main_->property("hc.viewer.closePending").toBool()); }
    // One-shot continuation for an explicit exit deferred by the close timer.
    std::function<bool()> retryClose_;
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    bool matchesPrepared(const hc::plugins::PluginViewerOptions& Options) const;
    void parkPrepared(QDialog* Window, QtPluginViewerSurface* Surface);
    void retirePlugin(QDialog* Window, QtPluginViewerSurface* Surface, bool Recyclable);
    // 창을 닫기 전에 답을 기다리는 미리 보기.
    struct Exiting
    {
        QPointer<QtViewerSurface> surface_;
        std::function<void()> kept_;
        bool asked_ = false;
    };
    bool canExit(const QtViewerSurface* Surface) const;
    void pumpExit();
    void retryClose();
    std::vector<Exiting> exits_;
    std::size_t exitAt_ = 0;
    std::vector<QPointer<QtViewerSurface>> refused_;
    // 버려도 된다고 답한 미리 보기와 그때의 내용.
    struct Dropped
    {
        QPointer<QtViewerSurface> surface_;
        hc::ui::UnsavedItem content_;
    };
    QList<Dropped> dropped_;
    const Dropped* answerOf(const QtViewerSurface* Surface) const;
    // 답한 뒤에 고쳤다. 답을 거두고 그 뷰어가 묻게 한다.
    void revoke(QtViewerSurface* Surface);
    QTimer* exitTimer_ = nullptr;
    QElapsedTimer exitClock_;
    // hurried_: 기다리지 않겠다고 답했다. 남은 문서를 또 묻지 않는다.
    // retrying_: 기다림을 마치고 창을 다시 닫는 중이다.
    bool agreed_ = false, hurried_ = false, documentsAsked_ = false, documentsKept_ = false, retrying_ = false;
    QPointer<QWidget> main_;
    QPointer<QDialog> preparedWindow_;
    QPointer<QtPluginViewerSurface> preparedSurface_;
    std::optional<hc::plugins::PluginViewerOptions> preparedOptions_;
    bool closing_ = false;
    std::unique_ptr<hc::viewer::ViewerService> service_;
    std::vector<QPointer<QtViewerSurface>> surfaces_;
    QTimer* closeTimer_ = nullptr;
    std::unique_ptr<QtPluginViewerController> pluginViewer_;
    QtViewerSurface::ViewerChoices choices_;
    QtViewerSurface::ViewerSelection selection_;
};
