#pragma once

/// UIs
#include "workspaceMarks.hpp"

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogHeader.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLabel>
#include <QPushButton>
#include <QWidget>

class QAction;
class QDialog;
class QHBoxLayout;
class QVBoxLayout;

namespace hc::ui::workspace {
// 떠 있는 큰 판의 그림자(시안 .swp: 0 8px 32px + 0 2px 8px). 판은 이만큼 안쪽에 그린다.
inline constexpr QMargins SoftShadow(32, 24, 32, 40);
void PaintSoftShadow(QPainter* Painter, const QRectF& Panel, const QColor& Color);

// 선 그림 하나.
class MarkLabel final : public QWidget {
public:
    MarkLabel(Mark Which, Ink Color, QWidget* Parent = nullptr, int Pixels = 16);
    void SetMark(Mark Which, Ink Color);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Mark mark_;
    Ink  ink_;
};

// 크기와 역할 색을 정한 글. 화면 글꼴 크기와 테마를 바꾸면 따라간다.
class TextLabel final : public QLabel {
public:
    explicit TextLabel(const QString& Text = {}, int Pixels = 15, Ink Color = Ink::Text, QWidget* Parent = nullptr, int Weight = QFont::Normal);
    // 한 줄로 두고, 넘치면 줄임표와 도구 설명으로 보인다.
    void  SetElide(Qt::TextElideMode Mode);
    void  SetInk(Ink Color);
    QSize minimumSizeHint() const override;

protected:
    void  paintEvent(QPaintEvent* Event) override;
    void  changeEvent(QEvent* Event) override;

private:
    void  apply();

    int               pixels_, weight_;
    Ink               ink_;
    Qt::TextElideMode elide_ = Qt::ElideNone;
    bool              applying_ = false;
};

// 높이 24, 글 12 px 의 작은 단추(시안 .btn.xs).
class SmallButton final : public fm::ui::Button {
public:
    explicit SmallButton(const QString& Text, QWidget* Parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void  changeEvent(QEvent* Event) override;

private:
    void  apply();

    bool  applying_ = false;
};

// 이 라이브러리의 선 그림을 배지에 넣은 대화 상자 머리.
class MarkHeader final : public fm::ui::DialogHeader {
public:
    explicit MarkHeader(Mark Which, QWidget* Parent = nullptr);

protected:
    void paintEvent(QPaintEvent* Event) override;

private:
    Mark mark_;
};
// 대화 상자에 제품 공통의 머리 · 바닥을 두른다. Dialog 에 넣어 둔 배치가 본문이 된다. 돌려주는 줄의 오른쪽부터 단추를 더한다.
QHBoxLayout* FrameDialog(QDialog* Dialog, Mark Which, const QString& Title, const QString& Subtitle);

// 목록 바탕과 둥근 테두리의 상자(시안 .lst.bx). 안에 줄을 넣는다.
class ListBox final : public QWidget {
public:
    explicit ListBox(QWidget* Parent = nullptr);

protected:
    void paintEvent(QPaintEvent*) override;
};

// 단축키 칩 하나(시안 .kbd).
class KeyLabel final : public QWidget {
public:
    explicit KeyLabel(const QString& Keys, QWidget* Parent = nullptr);
    void  SetKeys(const QString& Keys);
    QSize sizeHint() const override;

protected:
    void  paintEvent(QPaintEvent*) override;

private:
    QString keys_;
};

// 판 아래의 키 안내 줄. 자리가 모자라면 오른쪽 안내, 그다음 왼쪽의 뒤 항목부터 뺀다.
struct KeyHint { QString keys_, text_; };
class HintLine final : public QWidget {
public:
    explicit HintLine(QWidget* Parent = nullptr);
    void SetHints(const QList<KeyHint>& Left, const KeyHint& Right);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QList<KeyHint> left_;
    KeyHint        right_;
};

// 그림과 꺾쇠가 있는 고르기 단추(시안의 '그림 ▾'). 눌러 그림을 고른다.
class CIconButton final : public QPushButton {
    Q_OBJECT
public:
    explicit CIconButton(QWidget* Parent = nullptr);
    void    SetIcon(const QString& Name);
    QString Icon() const { return name_; }
    QSize   sizeHint() const override { return {74, 32}; }

signals:
    void    iconPicked(const QString& Name);

protected:
    void    paintEvent(QPaintEvent*) override;

private:
    void    choose();

    QString name_ = QStringLiteral("folder");
    bool    open_ = false;
};

// 스타일의 단추 바탕만 그린다. On 이면 켜진 모양(시안 .btn.on)이다. 글과 그림은 부른 쪽이 그린다.
void PaintButtonFrame(QPainter* Painter, const QPushButton* Button, bool On);

// 메뉴 항목의 이름 뒤에 배지를 붙인다. fm::ui::Menu 의 fm.afterLabelIcon 자리를 쓴다.
void MarkNow(QAction* Item, const QWidget* Menu, bool Other = false);
}
