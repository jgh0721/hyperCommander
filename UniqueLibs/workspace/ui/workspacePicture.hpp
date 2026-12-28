#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

class QPainter;

namespace hc::ui::workspace {
// 배치 그림의 상자 하나. 전환 화면 · 새로 만들기 · 설정이 같은 그리기를 쓴다.
struct PictureBox {
    enum class Look { Plain, Chosen, Empty };   // Chosen: 고른 패널, Empty: 점선(복제할 것의 내용)
    QString     id_;
    QRectF      area_;                          // 0..1
    QStringList lines_;                         // 위에서부터 한 줄씩, 넘치면 줄임표
    Look        look_ = Look::Plain;
};
// 이름과 앞 탭 이름. 둘이 같으면 한 줄만 쓴다.
QList<PictureBox> BoxesOf(const Entry& Value);
// Outer: 상자 전체의 바깥 테두리가 놓일 자리. 상자 사이는 4 px 다.
QRectF            BoxRect(const QRectF& Outer, const QRectF& Area);
void              PaintBoxes(QPainter* Painter, const QRectF& Outer, const QList<PictureBox>& Boxes, const QWidget* On);
// 창 그림을 Size 에 맞춘 것. 비율이 다르면 잘라 내지 않고 안에 맞춘다. 돌려주는 자리는 Size 안의 좌표다.
struct Fitted { QPixmap picture_; QRectF place_; };
Fitted            FitPicture(const QPixmap& Source, const QSizeF& Size, qreal Scale);

// 24×16 의 배치 표시. On 의 패널을 채워 그린다. 메뉴와 단추, 패널 목록이 함께 쓴다.
void              PaintLayoutMark(QPainter* Painter, const QRectF& Area, const hc::workspace::PanelLayout& Layout, const QString& On, const QWidget* Widget);
QIcon             LayoutIcon(const hc::workspace::PanelLayout& Layout, const QString& On, const QWidget* Widget);
QString           PresetTitle(hc::workspace::PanelLayout::Preset Kind);
// 패널마다의 자리(0..1). 배치 그림의 상자를 만들 때 쓴다.
QHash<QString, QRectF> PanelAreas(const hc::workspace::PanelLayout& Layout);

// 워크스페이스의 작은 그림. 떠날 때 찍은 그림이 있으면 그것을, 없으면 배치를 그린다.
class WorkspacePicture final : public QWidget {
    Q_OBJECT
public:
    explicit WorkspacePicture(QWidget* Parent = nullptr);

    void    SetEntry(const Entry& Value);
    // 그림 대신 상자를 직접 정한다(틀 고르기, 설정).
    void    SetBoxes(const QList<PictureBox>& Boxes);
    // 그 패널 자리에 강조 테두리를 얹는다. 빈 글자면 지운다.
    void    Highlight(const QString& PanelId);
    // 켜면 상자를 눌러 패널을 고를 수 있다.
    void    SetPickable(bool On);
    QRectF  PanelRect(const QString& PanelId) const;

signals:
    void    panelClicked(const QString& PanelId);

protected:
    void    paintEvent(QPaintEvent*) override;
    void    mousePressEvent(QMouseEvent* Event) override;

private:
    const Fitted& fitted() const;

    QPixmap           picture_;
    QRectF            inside_{0, 0, 1, 1};
    QList<PictureBox> boxes_;
    QString           highlight_;
    bool              pickable_ = false;
    mutable Fitted    fitted_;
    mutable QSizeF    fittedFor_;
    mutable qreal     fittedScale_ = 0;
};
}
