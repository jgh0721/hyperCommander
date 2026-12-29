#pragma once

/// UIs
#include "workspaceBar.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>

class QAbstractButton;

namespace hc::ui::workspace {
class DragPicture;

// 누른 단추가 마우스를 붙들고 있는 동안만 움직임과 Esc를 가로챈다.
// 분리 여부는 팝업이 아니라 그 팝업을 연 창의 테두리를 기준으로 정한다.
class WorkspaceDrag final : public QObject {
    Q_OBJECT
public:
    using Read = std::function<Entry()>;
    WorkspaceDrag(QAbstractButton* Source, QWidget* Host, Read Value);
    ~WorkspaceDrag() override;

signals:
    void pictureRequested(const QString& Id, QPixmap* Picture);
    void dragging(bool On);
    void inside(const QString& Id, const QPoint& Global);
    void detach(const QString& Id, const QPoint& Global);
    void merge(const QString& Id, CWorkspaceButton* Target);

protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;

private:
    void move(const QPoint& Global);
    void stop();

    QAbstractButton*           source_;
    QPointer<QWidget>          host_;
    Read                       read_;
    QPoint                     start_;
    QString                    id_;
    bool                       armed_ = false, outside_ = false, merging_ = false, cancelled_ = false;
    QPointer<DragPicture>      picture_;
    QPointer<CWorkspaceButton> target_;
    QPointer<QWidget>          outline_;
};
}
