#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"
#include "UniqueLibs/qtViewerSurface.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QFont>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class QtViewerHost;
class QWidget;

namespace hc::settings { class Repository; }
namespace hc::storage { class IContentSource; }

namespace hc::search
{
    class PreviewController final : public QObject
    {
        Q_OBJECT
    public:
        using ResolvePath = std::function<QString(const QString&)>;
        // 다른 PC의 파일을 연다. 원본을 받지 않고 뷰어가 보이는 부분만 요청한다.
        using OpenPeer = std::function<std::shared_ptr<storage::IContentSource>(const QString& Uri, std::stop_token Stop)>;
        PreviewController(QWidget* Window, QWidget* View, QString Config, ResolvePath Resolve, int Limit, OpenPeer Peer = {});
        ~PreviewController() override;
        // Uri가 있으면 Row의 경로는 다른 PC의 것이다. 이 PC의 파일로 열지 않는다.
        void Select(index::SearchRow Row, QString Phrase = {}, QString Uri = {});
        void Configure(int Limit,const QFont& Font);
        void Stop();
        void Resume();
        // 미리 보기 아래에 보이는 형식 · 쪽 정보
        static QString Describe(const index::SearchRow& Row, const QtViewerSurface::DocumentInfo& Info, bool Peer);
        bool Pinned() const;
        bool Ready() const;
        bool Idle() const;
    signals:
        void opened(QString Format, QString Viewer);
        void formatChanged(QString Format);
        void message(QString Text);
        void created(QDateTime Time);
        void followRequested();
        void openedPath(QString Path);
    private:
        void open();
        void init();
        void restoreFocus();
        bool eventFilter(QObject* Object,QEvent* Event) override;
        void unavailable(const QString& Text);
        QWidget *window_, *view_;
        QString config_;
        ResolvePath resolve_;
        OpenPeer peer_;
        std::stop_source stop_;
        int limit_;
        QFont textFont_;
        index::SearchRow row_;
        quint64 generation_ = 0, opening_ = 0;
        QTimer delay_, focus_;
        QPointer<QtViewerHost> host_;
        QPointer<QtViewerSurface> surface_;
        std::unique_ptr<settings::Repository> settings_;
        QString format_, phrase_, uri_;
        bool closing_ = false;
    };
}
