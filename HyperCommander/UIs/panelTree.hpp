#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CPanelTree;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QWidget>

#include <optional>

// 패널 사이의 경계. 그림 · 두께 · 커서는 QSplitterHandle 과 같다.
class CPanelTreeHandle : public QWidget
{
    Q_OBJECT
  public:
    explicit CPanelTreeHandle( CPanelTree* Tree );
    void Place( const hc::workspace::PanelLayout::Handle& Which );
    Qt::Orientation Orientation() const { return which_.orientation_; }

  protected:
    bool event( QEvent* Event ) override;
    void paintEvent( QPaintEvent* Event ) override;
    void mousePressEvent( QMouseEvent* Event ) override;
    void mouseMoveEvent( QMouseEvent* Event ) override;
    void mouseReleaseEvent( QMouseEvent* Event ) override;
    void mouseDoubleClickEvent( QMouseEvent* Event ) override;

  private:
    int  along( const QPoint& At ) const { return which_.orientation_ == Qt::Horizontal ? At.x() : At.y(); }
    void setPressed( bool Pressed );

    CPanelTree*                        tree_;
    hc::workspace::PanelLayout::Handle which_;
    int                                grab_ = 0;
    bool                               pressed_ = false, hover_ = false;
};

// 한 워크스페이스의 패널을 놓는 자리. 자리는 PanelLayout 이 계산하고 여기서는 옮기기만 한다.
// 패널은 언제나 이 위젯의 직계 자식이다. 웹 화면 · 터미널 · 미리 보기는 자체 창 핸들이 있어, 부모가 바뀌면 핸들이 다시 만들어져
// 내용과 포커스를 잃는다. 나누기 · 닫기 · 자리 바꾸기 · 단독 모드는 모두 자리만 바꾼다.
//
// 보이는 모양은 네 가지다. 배치(Layout)는 어느 모양에서도 그대로여서 All 로 돌아오면 원래 자리다.
//  · All    : 배치대로 모두.
//  · Single : 하나가 전체를 쓰고 나머지는 숨는다.
//  · Cover  : 미리 보기가 전체를 쓰는 동안에도 목록은 키 입력을 계속 받아야 한다. 숨긴 위젯은 포커스를 가질 수 없으므로,
//             목록을 숨기지 않고 크기를 그대로 둔 채 보이는 영역 위쪽 밖으로 옮긴다. 크기가 바뀌지 않아 목록의 줄 배치와
//             스크롤 위치도 그대로다.
//  · Detail : 목록 + 오른쪽 상세 칸. 창이 좁으면 두 최소 너비를 함께 줄이고, 늘어난 너비는 목록만 받는다.
class CPanelTree : public QWidget
{
    Q_OBJECT
  public:
    enum class View { All, Single, Cover, Detail };
    using Layout_t = hc::workspace::PanelLayout;

    explicit CPanelTree( QWidget* Parent = nullptr );

    // 패널을 받아 둔다. 배치에 들 때까지 보이지 않는다.
    void            Insert( const QString& Id, QWidget* Panel );
    // 배치에서 이미 빠진 패널을 잊는다. 위젯은 숨기기만 하고 부른 쪽이 없앤다.
    void            Forget( const QString& Id );
    QWidget*        Widget( const QString& Id ) const { return panels_.value( Id ); }
    QString         IdOf( const QWidget* Panel ) const;

    const Layout_t& Layout() const { return layout_; }
    // 배치를 바꾼다. 받아 두지 않은 패널이 들어 있으면 false.
    bool            SetLayout( const Layout_t& Layout );
    // Beside 옆에 잠시 여는 칸. 배치에는 들지 않는다. Id 가 비면 없앤다.
    void            SetTemporary( const QString& Id, const QString& Beside = {} );
    QString         Temporary() const { return temporaryId_; }
    // 지금 화면에 쓰는 배치(임시 칸 포함).
    const Layout_t& Shown() const { return temporary_ ? *temporary_ : layout_; }

    View            CurrentView() const { return view_; }
    void            ShowAll();
    void            ShowSingle( QWidget* Only );
    void            ShowCover( QWidget* Front, QWidget* Behind );
    void            ShowDetail( QWidget* List, QWidget* Detail, int Width, int DetailMinimum, int ListMinimum );
    QWidget*        Covered() const { return view_ == View::Cover ? second_.data() : nullptr; }
    QWidget*        Detail() const { return view_ == View::Detail ? second_.data() : nullptr; }
    int             DetailWidth() const;

    // 모두의 최소 크기를 지킬 수 있는가. 둘까지는 창의 최소 크기가 지켜 주므로 언제나 true 다.
    bool            Fits() const { return fits_; }
    int             HandleWidth() const;
    QSize           MinimumOf( const QString& Id ) const;
    QList<CPanelTreeHandle*> Handles() const;
    // 보이는 순서대로 가로 너비( 시험 · 저장 ).
    QList<int>      Widths() const;
    // 좌우 두 패널의 경계를 옮긴다. 다른 배치면 false.
    // 좌우 두 칸이 아니면 false.
    bool            SetWidths( int First, int Second );
    bool            IsSideBySide() const;

    // 예전 QSplitter::saveState 와 같은 바이트. 좌우 두 패널일 때만 값이 있다.
    QByteArray      SaveSplitter() const;
    bool            RestoreSplitter( const QByteArray& Saved );

    QSize           minimumSizeHint() const override;
    QSize           sizeHint() const override;

  signals:
    // 사용자가 경계를 옮겼다.
    void            handleMoved();
    void            handleDoubleClicked();
    void            layoutChanged();
    void            fitsChanged( bool Fits );
    // 이 패널을 곧 숨긴다. 대신 보일 패널은 이미 보인다.
    void            aboutToHide( QWidget* Panel );

  protected:
    bool            event( QEvent* Event ) override;
    void            resizeEvent( QResizeEvent* Event ) override;

  private:
    friend class CPanelTreeHandle;
    void            moveHandle( const Layout_t::Handle& Which, int Position );
    void            equalizeHandle( const Layout_t::Handle& Which );
    void            change( View Next, QWidget* First, QWidget* Second );
    void            relayout();
    void            checkFit();
    void            showHandles( const QVector<Layout_t::Handle>& Handles );
    struct Limits { int list_ = 0, detail_ = 0, width_ = 0; };
    Limits          detailLimits() const;
    Layout_t&       shown() { return temporary_ ? *temporary_ : layout_; }

    QHash<QString, QPointer<QWidget>> panels_;
    Layout_t                          layout_;
    std::optional<Layout_t>           temporary_;
    QString                           temporaryId_;
    View                              view_ = View::All;
    // Single: 보이는 것. Cover: 앞의 것과 뒤에서 키를 받는 것. Detail: 목록과 상세 칸.
    QPointer<QWidget>                 first_, second_;
    int                               detailWidth_ = 0, detailMinimum_ = 0, listMinimum_ = 0;
    bool                              fits_ = true, sized_ = false;
    QList<CPanelTreeHandle*>          handles_;
};
