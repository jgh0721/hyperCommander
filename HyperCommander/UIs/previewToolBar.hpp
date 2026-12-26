#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CKeyButton;
class QAction;
class QLabel;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

// 빠른 보기(Ctrl+Q) 위의 도구 줄: 파일 패널로 · 선택 따라가기 · (단독 모드만) 이전/다음과 위치 · 파일 정보 · 닫기.
// 동작 셋은 빠른 보기의 QAction 이고, 여기서는 그 모습만 그린다.
class CPreviewToolBar : public QWidget
{
    Q_OBJECT
  public:
    struct State
    {
        bool    solo_ = false;      // 이전/다음과 위치, 폴더 경로를 보인다
        bool    following_ = true;  // 목록에서 고르는 대로 바뀐다
        bool    inside_ = false;    // 키 입력이 문서 안에 있다
        bool    held_ = false;      // 고친 문서라 다른 파일로 넘길 수 없다
        bool    save_ = false;      // 저장 단추를 함께 보인다
        qint64  current_ = 0, total_ = 0;
        QString folder_, detail_;
        QString returnKey_, closeKey_;
        bool operator==( const State& ) const = default;
    };
    CPreviewToolBar( QAction* Return, QAction* Follow, QAction* Close, QWidget* Parent = nullptr );
    void         SetState( const State& Value );
    const State& Current() const { return state_; }

    QSize        minimumSizeHint() const override;

  signals:
    void stepRequested( int Delta );
    void saveRequested();

  protected:
    void paintEvent( QPaintEvent* Event ) override;
    void resizeEvent( QResizeEvent* Event ) override;
    void changeEvent( QEvent* Event ) override;

  private:
    void         arrange();
    CKeyButton*  add( const char* Name, const char* Icon, QAction* Action = nullptr );

    State        state_;
    CKeyButton  *return_ = nullptr, *follow_ = nullptr, *previous_ = nullptr, *next_ = nullptr, *save_ = nullptr, *close_ = nullptr;
    QWidget     *separator_ = nullptr;
    QLabel      *position_ = nullptr, *heldIcon_ = nullptr, *held_ = nullptr, *info_ = nullptr;
};
