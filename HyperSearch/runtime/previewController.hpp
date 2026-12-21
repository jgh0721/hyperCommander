#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QFont>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class QtViewerHost;
class QtViewerSurface;
class QWidget;

namespace hc::settings { class Repository; }

namespace hc::search
{
    class PreviewController final : public QObject
    {
        Q_OBJECT
    public:
        using ResolvePath = std::function<QString(const QString&)>;
        PreviewController(QWidget* Window, QWidget* View, QString Config, ResolvePath Resolve, int Limit);
        ~PreviewController() override;
        void Select(index::SearchRow Row, QString Phrase = {});
        void Configure(int Limit,const QFont& Font);
        void Stop();
        void Resume();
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
        int limit_;
        QFont textFont_;
        index::SearchRow row_;
        quint64 generation_ = 0, opening_ = 0;
        QTimer delay_, focus_;
        QPointer<QtViewerHost> host_;
        QPointer<QtViewerSurface> surface_;
        std::unique_ptr<settings::Repository> settings_;
        QString format_, phrase_;
        bool closing_ = false;
    };
}
