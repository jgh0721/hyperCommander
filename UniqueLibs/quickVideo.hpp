#pragma once

/// 모듈
/// UIs
#include "HyperCommander/UIs/panelSet.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "video/service/videoClient.hpp"
/// 공통 라이브러리
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/storage/writableStorage.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
namespace hc::operations { struct JobResult; }
class CommandUiBridge;
class CQuickView;
class CmpPanel;
class CFSModel;
class CGridView;
namespace hc::video { class VideoPlayerWidget; }
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPersistentModelIndex>
#include <QKeySequence>
#include <stop_token>

// The panel owns its widget. The bridge owns the process client and retains the
// temporary file independently while the video is in the floating window.
class QuickVideo final : public QObject
{
    Q_OBJECT
    using Source = std::shared_ptr<hc::storage::ProviderContentSource>;
    using Lease = std::shared_ptr<hc::storage::IMaterializedFileLease>;
    using Request = hc::video::OpenRequest;
    using Snapshot = hc::video::PlaybackSnapshot;
    using Session = hc::video::IVideoSession;
    using Player = hc::video::VideoPlayerWidget;
public:
    explicit QuickVideo(CommandUiBridge* Owner);
    ~QuickVideo() override;
    void Reload();
    void Bind(CQuickView* Quick);
    bool Preview(Source Content, std::shared_ptr<hc::storage::IWritableStorage> Writer);
    bool CanPlay(const hc::storage::EntrySnapshot& Entry) const { return candidate(Entry); }
    bool PlaySelection(const hc::storage::EntrySnapshot& Entry);
    bool HasLast() const;
    bool UseVideo() const;
    bool CanStepLast() const;
    bool LeaveFullscreen();
    void Control(hc::video::Action Action, qint64 Delta = 0);
    void StepLast(int Direction);
    void Minimized();
    void HiddenToTray();
    // 워크스페이스를 떠나고 들어온다. PIP 는 계속 재생한다.
    void Leave();
    void Enter();
    // The returned callback binds the reservation to a job, or rolls it back on submission failure.
    std::function<void(const std::string&)> Release(const QStringList& Paths);
    void Rename(const std::string& Job, const QString& From, const QString& To);
    void Finished(const hc::operations::JobResult& Result);
    void Finished(const std::string& Job, bool Success);
    QJsonObject Handoff(CmpPanel* Panel, const hc::storage::EntrySnapshot& Entry);

private:
    friend class SmbTests;
    QModelIndex viewerRow() const;
    QJsonObject transfer();
    bool blocked(const QString& Path) const;
    bool candidate(const hc::storage::EntrySnapshot& Entry) const;
    void stopLoading();
    void drop();
    void configure(bool Initial);
    void save(const QString& Key, QJsonValue Value);
    void prepare(Source Content, bool Pip, std::function<void(Request, Lease)> Ready,
        std::function<void()> NotVideo = {});
    void display(Request Media, Lease File, bool Take = false, bool Pause = false);
    bool eventFilter(QObject* Object, QEvent* Event) override;
    void wire();
    void send();
    void requestTake(bool Pause);
    void take(Request Media, bool Pause);
    void replacePip(const QString& Expected, Request Media, Lease File, Source Content, qint64 Size);
    bool canStep(const Request& Media, bool Pip) const;
    void step(int Direction, bool Pip, Request Current);
    void openViewer();
    struct Resume {
        QString target_;
        Snapshot state_;
        Request media_;
        Lease lease_;
        Source content_;
        qint64 size_ = -1;
    };
    struct Replacement {
        QString expected_;
        Request media_;
        Lease lease_;
        Source content_;
        qint64 size_;
    };
    struct Mutation {
        QStringList paths_;
        QPointer<CQuickView> view_;
        QString selection_;
        std::optional<Resume> panel_, pip_;
        bool renamed_ = false;
        bool pending_ = false;
    };
    CommandUiBridge* owner_;
    hc::video::VideoClient* client_;
    QPointer<Session> session_;
    QPointer<Player> player_;
    QPointer<CmpPanel> pipSource_;
    QJsonObject settings_;
    QHash<QString, QKeySequence> keys_;
    QStringList extensions_;
    Request current_, pip_;
    QString pipId_, loadingKey_, playPending_;
    Lease lease_, pipLease_;
    Source content_, pipContent_;
    QString loadingPath_, pipLoadingPath_, probePath_;
    QStringList stepTargets_, pipStepTargets_;
    std::shared_ptr<hc::storage::IMaterializer> store_;
    std::stop_source loading_, stepping_, pipLoading_, probing_;
    bool videoLast_ = false, audioPlaying_ = false, sending_ = false;
    qint64 token_ = 0, size_ = -1, pipSize_ = -1;
    std::map<std::string, Mutation> mutations_;
    std::optional<Resume> resume_;
    // 지금 영상을 품은 미리 보기. 숨은 워크스페이스에 있을 수 있어 지금 화면의 미리 보기와 다르다.
    // 다른 워크스페이스에서 영상을 새로 열면 그 화면을 닫고 멈춘 자리를 left_ 에 적는다.
    QPointer<CQuickView> shown_;
    QHash<const CQuickView*, Resume> left_;
    void yield();
    bool hidden() const;
    CPanelSet::QuickState* stateOf(const CQuickView* View) const;
    std::optional<Replacement> replacing_;
    std::optional<bool> pendingTake_;
};
