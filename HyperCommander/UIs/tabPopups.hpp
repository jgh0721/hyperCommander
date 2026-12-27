#pragma once

/// 모듈

/// UIs
#include "cmpPanel.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QAbstractButton;
class QLineEdit;
class QListView;
class QStandardItemModel;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFrame>
#include <QPointer>
#include <QTimer>

#include <functional>

namespace hc::ui
{
// 경로를 'C: › Projects › PhotoNote' 로 적는다. 구분자가 없는 글은 그대로 둔다.
QString TabCrumbs( const QString& Place );
QString TabColorName( int Color );

// 탭 색 일곱 가지( 없음 포함 ) 가운데 하나를 고르는 견본 줄. ← → 로 옮기며 고른다.
class TabColorPicker final : public QWidget
{
    Q_OBJECT
public:
    explicit TabColorPicker( QWidget* Parent = nullptr );
    int  Color() const { return color_; }
    void SetColor( int Color );

signals:
    void colorChanged( int Color );

private:
    QList<QAbstractButton*> swatches_;
    int                     color_ = 0;
};

// 그림자가 있는 떠 있는 판. 머리 · 본문 · 바닥의 바탕이 다르다. 자리는 판( 그림자 안쪽 ) 기준이다.
class TabPopupFrame : public QFrame
{
    Q_OBJECT
public:
    TabPopupFrame( Qt::WindowFlags Kind, QWidget* Parent );
    QRect PanelRect() const;
    // 판의 왼쪽 위를 At 에 둔다. 창( Owner )과 화면 밖으로 나가지 않게 옮긴다.
    void  ShowAt( const QPoint& At, const QWidget* Owner );

protected:
    void         paintEvent( QPaintEvent* Event ) override;
    QVBoxLayout* rows_ = nullptr;
    QWidget*     body_ = nullptr;   // 이 위젯 위쪽이 머리다. 없으면 판 전체가 한 바탕이다.
    QWidget*     foot_ = nullptr;
};

// 누른 탭 바로 아래에서 이름과 색을 함께 정한다.
class TabNamePopup final : public TabPopupFrame
{
    Q_OBJECT
public:
    // Folder 는 이름을 비웠을 때 보이는 이름이다.
    TabNamePopup( const QString& Name, const QString& Folder, const QString& Place, int Color, QWidget* Parent );

signals:
    // Name 이 비어 있으면 폴더 이름을 쓴다.
    void accepted( const QString& Name, int Color );

protected:
    void keyPressEvent( QKeyEvent* Event ) override;

private:
    void submit();
    QLineEdit*      name_ = nullptr;
    TabColorPicker* colors_ = nullptr;
    QString         folder_;
};

// 탭 목록과 전환 창이 함께 쓰는 줄.
struct TabRow
{
    QPointer<CmpPanel> panel_;
    CmpPanel::TabInfo  info_;
    bool               current_ = false;
    int                number_ = 0;
};

// 양쪽 패널의 탭을 한곳에서 찾고, 옮겨 가고, 닫는다.
class TabListPopup final : public TabPopupFrame
{
    Q_OBJECT
public:
    using TyRows = std::function<QList<TabRow>()>;
    TabListPopup( TyRows Rows, QWidget* Parent );
    void Refresh();

signals:
    void activated( CmpPanel* Panel, const QString& Id );
    void closeRequested( CmpPanel* Panel, const QString& Id );

protected:
    bool eventFilter( QObject* Object, QEvent* Event ) override;

private:
    void go( const QModelIndex& Index );
    void shut( const QModelIndex& Index );
    void step( int Delta );
    void fit();
    TyRows              source_;
    QLineEdit*          find_ = nullptr;
    QListView*          list_ = nullptr;
    QStandardItemModel* model_ = nullptr;
    QWidget*            empty_ = nullptr;
};

// Ctrl 을 누르고 있는 동안만 보이는 전환 창. 키 입력은 아래 창에 남고, 앱 전체의 키를 잠깐 가로챈다.
class TabSwitcher final : public QObject
{
    Q_OBJECT
public:
    explicit TabSwitcher( QWidget* Window );
    // 처리했으면 true. Ctrl 을 누르고 있지 않으면 false 이고, 부른 쪽이 바로 옮긴다.
    bool Step( CmpPanel* Panel, int Delta );
    bool Active() const { return !order_.isEmpty(); }
    void Cancel();
    // 지금 Ctrl 이 눌려 있는지. 시험에서 바꿔 끼운다.
    std::function<bool()> ctrlDown_;

protected:
    bool eventFilter( QObject* Object, QEvent* Event ) override;

private:
    void move( int Delta );
    void commit();
    void finish();
    void reveal();
    QPointer<QWidget>  window_;
    QPointer<CmpPanel> panel_;
    QStringList        order_;
    int                at_ = 0;
    QPointer<QFrame>   popup_;
    QTimer             reveal_, watch_;
};
}
