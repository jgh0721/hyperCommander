#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

class QLabel;
class QAbstractButton;

namespace hc::search
{
    struct WindowServices;
    class PreviewController;
    class Strip;

    // 다른 PC에 있는 항목의 주소와 그 PC. 내 PC의 항목이면 비어 있다.
    struct PreviewOrigin {
        QString uri_, pc_;
        bool lost_ = false;
        bool operator==(const PreviewOrigin&) const = default;
    };

    class PreviewPane final : public QWidget
    {
        Q_OBJECT
    public:
        PreviewPane(QWidget* Window, const WindowServices& Services, const QJsonObject& Dock);
        ~PreviewPane() override;
        void Select(const index::SearchRow* Row, QString Phrase = {}, bool Disconnected = false, PreviewOrigin Origin = {});
        void Configure(const QJsonObject& Dock,const QFont& Font);
        void ToggleFollow();
        bool Following() const { return follow_; }
        const index::SearchRow& Current() const { return current_; }
        const PreviewOrigin& Origin() const { return origin_; }
    signals:
        void command(QString Name);
        void followed(bool On);
        void viewerReady();

    protected:
        void showEvent(QShowEvent* Event) override;
        void hideEvent(QHideEvent* Event) override;
        void paintEvent(QPaintEvent*) override;

    private:
        void display(const index::SearchRow& Row, const QString& Phrase, const PreviewOrigin& Origin);
        void setFollow(bool Follow);
        PreviewController* controller_;
        QAbstractButton *followButton_, *open_, *location_;
        QLabel *file_, *format_, *engine_, *empty_;
        Strip* lost_;
        QList<QLabel*> labels_, values_;
        index::SearchRow current_, selection_;
        QString currentPhrase_, selectionPhrase_;
        PreviewOrigin origin_, selectionOrigin_;
        bool follow_, active_ = false, disconnected_ = false;
    };
}
