#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CQuickView;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QMainWindow>
#include <QObject>
#include <QPointer>
#include <QRect>

#include <array>

// 빠른 보기의 문서가 모니터를 모두 쓰는 화면. HyperCommander 창 자체를 전체 화면으로 바꾸고 제목 줄, 메뉴, 명령 줄,
// 기능 키 막대, 탭 줄을 접는다. 문서는 다시 열지 않으므로 보던 쪽 · 배율 · 고친 내용이 그대로 남는다.
// 어느 패널을 넓힐지는 CSoloMode 가 정하고, 여기서는 창과 접은 줄만 다룬다.
class CPreviewFullscreen : public QObject
{
    Q_OBJECT
  public:
    CPreviewFullscreen( QMainWindow* Window, std::array<CmpPanel*, 2> Panels );

    bool        Active() const { return active_; }
    // 지금 열린 미리 보기를 전체 화면으로 볼 수 있는가. 들어가 있으면 언제나 true.
    bool        CanToggle() const;
    // 미리 보기가 있는 패널의 순번. 없으면 -1.
    int         PreviewPanel() const;
    CQuickView* Preview() const;

    bool        Enter();
    // Keyboard 가 List 면 들어오기 전과 상관없이 목록으로 나온다.
    enum class Keyboard { AsBefore, List };
    void        Leave( Keyboard Where = Keyboard::AsBefore );
    void        Toggle() { if( active_ ) Leave(); else Enter(); }
    // 두 패널의 자리가 바뀌었다. 전체 화면이 아닐 때만 부른다.
    void        ExchangePanels() { std::swap( panels_[0], panels_[1] ); }
    // 패널에 보이는 화면이 바뀌었다. 보던 미리 보기가 닫혔으면 나온다.
    void        ContentChanged();
    // 전체 화면이 아닐 때의 창 자리. 작업공간에는 이 값을 저장한다.
    QByteArray  WindowGeometry() const { return active_ ? geometry_ : window_->saveGeometry(); }

  signals:
    // 켜지거나 꺼졌다. 받는 쪽은 창을 바꾸기 전에 패널 배치와 여백을 맞춘다.
    void        activeChanged( bool Active );
    // 전체 화면에서 마지막으로 본 파일. 목록에서 이 파일을 골라 둔다.
    void        documentLeft( const QString& Path );
    void        listFocusRequested();

  protected:
    bool        eventFilter( QObject* Watched, QEvent* Event ) override;

  private:
    void        hideChrome();
    void        showChrome();

    QMainWindow*               window_;
    std::array<CmpPanel*, 2>   panels_;
    QPointer<CQuickView>       view_;
    bool                       active_ = false, inside_ = false;
    QString                    path_;
    QByteArray                 geometry_;
    QRect                      normal_;
    Qt::WindowStates           state_;
    QList<QPointer<QWidget>>   hidden_, watched_;
};
