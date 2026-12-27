#pragma once

/// 모듈
#include "documentStatusBar.hpp"
#include "viewUiContribution.hpp"

/// 고유 라이브러리
#include "UniqueLibs/video/contract/videoTypes.hpp"
#include "UniqueLibs/settings/openSender.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QToolBar>
#include <memory>
#include <optional>

namespace hc::video
{
    class VideoClient;
    class IVideoSession;
    class VideoPlayerWidget;
}

namespace hc::document
{
    class VideoDocument final : public QWidget
    {
        Q_OBJECT
    public:
        VideoDocument(const QString& Path, const QJsonObject& Options, QWidget* Parent);
        ~VideoDocument() override;
        QToolBar* Toolbar() const { return toolbar_; }
        QWidget* TakeOutline();
        QAction* OutlineToggle() const { return outlineToggle_; }
        void SetHiddenTab(bool Hidden);
        ViewUiContribution Contribution() const;
        QList<DocumentStatusField> StatusFields() const;
        QJsonObject State() const;
        bool Execute(const QString& Command);
        void Configure(const QJsonObject& Settings, const QJsonObject& Keys);
        void Cancel();
        void SourceMissing();
        bool Fullscreen() const;
        bool Temporary() const { return temporary_; }
        void ExitFullscreen();

    signals:
        void Changed();
        void SourceReopened();
        void Navigated(QString Path);
        void Returned();
        void Cancelled();
        void SettingsError(QString Error);

    protected:
        void hideEvent(QHideEvent* Event) override;
        void showEvent(QShowEvent* Event) override;

    private:
        friend class VideoDocumentFixture;
        void attach(video::IVideoSession* Session);
        void play(const QJsonObject& Handoff = {});
        void requestConversion();
        void open(const QString& Path, bool InPip);
        void scan(const QStringList& Order);
        void step(int Direction, bool InPip);
        void takePip(bool Close);
        void receivePip(const QString& Key, qint64 Position, bool Close);
        void buildChrome();
        void refresh();
        void restoreSubtitles(bool Register);
        void save(const QString& Key, const QJsonValue& Value);
        void updateSettings(bool Initial);
        video::OpenRequest request() const;
        std::unique_ptr<video::VideoClient> client_;
        QPointer<video::IVideoSession> session_;
        video::VideoPlayerWidget* player_ = nullptr;
        QPointer<QWidget> outline_;
        QToolBar* toolbar_ = nullptr;
        QMenu *playMenu_ = nullptr, *tracksMenu_ = nullptr;
        QAction *outlineToggle_ = nullptr, *window_ = nullptr, *original_ = nullptr, *loop_ = nullptr;
        QString path_, title_, settingsPath_, pipPath_, pipId_;
        settings::OpenSender::Target commander_;
        std::optional<video::PlaybackSnapshot> transfer_;
        std::optional<bool> pendingTake_; // true closes, false returns after the away notification
        struct PendingSubtitle {
            QString path_;
            video::Source source_;
            bool secondary_;
        };
        QList<PendingSubtitle> pendingSubtitles_;
        QJsonObject settings_, previous_;
        QHash<QString, QKeySequence> keys_;
        QStringList files_;
        int pendingStep_ = 0;
        bool preview_ = false, temporary_ = false, away_ = false, scanned_ = false;
        bool released_ = false;
        bool hasChapters_ = false, hiddenTab_ = false, resumeNotice_ = false, outlineTaken_ = false;
    };
}
