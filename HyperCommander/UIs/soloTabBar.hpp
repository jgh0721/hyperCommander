#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPushButton>
#include <QTimer>
#include <QWidget>

#include <optional>

// 탭 줄과 미리 보기 도구 줄의 작은 단추(높이 24). 그림 · 글자 · 키를 한 줄에 그린다.
class CKeyButton : public QPushButton
{
    Q_OBJECT
  public:
    explicit CKeyButton( const QString& Icon, QWidget* Parent = nullptr );
    void  SetIcon( const QString& Icon );
    void  SetCaption( const QString& Text, const QString& Key = {} );
    // 경로처럼 긴 글자는 가운데를 줄여 이 너비까지만 쓴다.
    void  SetCaptionLimit( int Width );
    // 0..1. 값이 없으면 막대를 없앤다.
    void  SetProgress( std::optional<double> Value );
    void  SetDropHot( bool Hot );
    // 테두리 없는 단추. 마우스를 올리거나 켜져 있을 때만 바탕이 보인다.
    void  SetFlat( bool Flat );
    void  SetOn( bool On );
    // 자리가 모자라면 글자와 키를 접고 그림만 남긴다. 그림이 없는 단추는 키만 접는다.
    void  SetCollapsed( bool Collapsed );

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

  protected:
    void  paintEvent( QPaintEvent* Event ) override;

  private:
    QFont                 labelFont() const;
    QString               caption() const;
    bool                  iconOnly() const { return !icon_.isEmpty() && ( collapsed_ || text().isEmpty() ); }
    QString               icon_, key_;
    int                   limit_ = 0;
    std::optional<double> progress_;
    bool                  dropHot_ = false, flat_ = false, on_ = false, collapsed_ = false;
};

// 단독 모드와 전체 화면을 바꾸는 단추 묶음. 어떤 단추를 보일지는 CSoloMode 가 정한다.
class CSoloTabBar : public QWidget
{
    Q_OBJECT
  public:
    struct Look
    {
        bool    wide_ = false;       // 이 패널만 보기
        bool    swap_ = false;       // 숨은 패널로 바꾸기
        bool    fullscreen_ = false; // 전체 화면
        bool    both_ = false;       // 양쪽 보기
        bool    hiddenRight_ = true;
        int     hidden_ = 0;         // 패널이 셋 이상일 때 숨은 패널의 수
        bool    narrow_ = false;     // 단독 모드가 아니라 창이 좁아서 숨었다
        QString hiddenPath_;
        QString wideKey_, swapKey_, fullscreenKey_, bothKey_;
        bool operator==( const Look& ) const = default;
    };
    explicit CSoloTabBar( QWidget* Parent = nullptr );
    void SetLook( const Look& Value );
    void SetProgress( std::optional<double> Value ) { swap_->SetProgress( Value ); }

  signals:
    void wideRequested();
    void swapRequested();
    void fullscreenRequested();
    void bothRequested();
    // 숨은 패널 단추 위의 파일 끌기. 받는 쪽이 이벤트를 받아들이거나 거절한다.
    void fileDrag( QEvent* Event, QWidget* At );

  protected:
    bool eventFilter( QObject* Watched, QEvent* Event ) override;

  private:
    Look            look_;
    CKeyButton *wide_, *swap_, *fullscreen_, *both_;
    QTimer          hover_;
};
