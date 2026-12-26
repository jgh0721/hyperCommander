#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QSplitter>

// 양쪽 패널을 나누는 칸. 평소에는 QSplitter 와 같다.
// 단독 모드에서 쓰는 두 가지를 더한다.
//  · 덮기(Cover): 미리 보기가 창 전체를 쓰는 동안에도 목록은 키 입력을 계속 받아야 한다. 숨긴 위젯은 포커스를
//    가질 수 없으므로, 목록을 숨기지 않고 크기를 그대로 둔 채 보이는 영역 위쪽 밖으로 옮긴다.
//    크기가 바뀌지 않아 목록의 줄 배치와 스크롤 위치도 그대로다.
//  · 상세 칸(SetDetail): 목록과 상세가 함께 보일 때의 최소 너비. 창이 좁으면 두 최소 너비를 함께 줄인다.
class CPanelSplitter : public QSplitter
{
    Q_OBJECT
  public:
    explicit CPanelSplitter( QWidget* Parent = nullptr );
    explicit CPanelSplitter( Qt::Orientation Orientation, QWidget* Parent = nullptr );

    // Hidden 이 보이는 영역 밖에서 살아 있고 나머지가 전체를 쓴다. nullptr 이면 되돌린다.
    void     Cover( QWidget* Hidden );
    QWidget* Covered() const { return covered_; }
    // Detail 칸을 Width 로 두고 창 크기가 바뀌어도 그 너비를 지킨다. nullptr 이면 되돌린다.
    void     SetDetail( QWidget* Detail, int Width, int DetailMinimum, int ListMinimum );
    QWidget* Detail() const { return detail_; }
    int      DetailWidth() const;

    QSize    minimumSizeHint() const override;

  signals:
    void     sigHandleDoubleClicked();

  protected:
    QSplitterHandle* createHandle() override;
    void             resizeEvent( QResizeEvent* Event ) override;
    bool             event( QEvent* Event ) override;

  private:
    QWidget* other( const QWidget* Widget ) const;
    void     holdCovered();
    void     applyDetailLimits( int Width );
    void     setHandleShown( bool Shown );

    QPointer<QWidget> covered_;
    QPointer<QWidget> detail_;
    int               coveredMinimum_ = 0;
    int               detailMinimum_ = 0, listMinimum_ = 0;
    int               savedDetailMinimum_ = 0, savedListMinimum_ = 0;
    int               savedHandleWidth_ = -1;
};
