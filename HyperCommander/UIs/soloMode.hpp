#pragma once

/// 모듈

/// UIs
#include "panelSet.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CSoloTabBar;
class CViewT;
class CPreviewFullscreen;
class CQuickView;
class QMenu;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QObject>
#include <QPointer>

#include <optional>

// 단독 모드: 한 패널이 모든 패널의 자리를 쓴다. 패널이 셋 이상이고 창이 좁아 다 들어가지 않을 때도 같은 길로 하나만 보인다.
// 어느 패널을 보일지는 여기 한 곳에서 정한다(Relayout). 패널이 바뀌거나 미리 보기·상세가 열리고 닫히면
// 메인 창이 알려 준다. 명령·단추·메뉴는 상태만 바꾸고 배치를 직접 건드리지 않는다.
class CSoloMode : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE( "HyperCommander/UIs/cmpPanel.hpp" )
  public:
    enum class Shape
    {
        Both,    // 양쪽 보기
        List,    // 패널 하나
        Preview, // 미리 보기가 전체를 쓰고, 목록은 뒤에서 키 입력을 받는다
        Detail,  // 목록 + 오른쪽 상세 칸
    };
    // main_: 목록이 있는 패널(또는 하나만 보이는 패널), side_: 미리 보기나 상세가 있는 패널. 모두 보일 때는 둘 다 비어 있다.
    struct Plan
    {
        Shape              shape_ = Shape::Both;
        QPointer<CmpPanel> main_, side_;
        QString            width_;          // 상세 칸 너비를 기억하는 이름
        bool               narrow_ = false; // 단독 모드가 아니라 창이 좁아서 하나만 보인다
        bool operator==( const Plan& Other ) const;
    };

    CSoloMode( QMainWindow* Window, CPanelSet* Set );
    void SetWindow( QMainWindow* Window );
    // 패널을 받아들이고 놓는다. 메인 창이 패널을 더하거나 뺄 때 한 번씩 부른다.
    void        Bind( CmpPanel* Panel );
    void        Release( CmpPanel* Panel );
    // 패널의 수 · 순서 · 이름이 바뀌었다.
    void        PanelsChanged();
    // 대상 패널이 바뀌었다. 단추와 상태 줄이 대상을 보인다.
    void        TargetChanged() { emit changed(); }

    bool        Active() const { return active_; }
    const Plan& Current() const { return plan_; }
    // 지금 화면에 없는 패널. 화면 순서다.
    QList<CmpPanel*> Hidden() const;
    // 숨은 패널 가운데 탭 줄의 단추가 가리키는 패널. 둘이면 숨은 쪽이다.
    CmpPanel*   HiddenPanel() const;
    bool        IsHidden( const CmpPanel* Panel ) const;
    // 다른 워크스페이스가 앞에 있다. 모든 패널이 폴더 변경 확인을 쉰다.
    void        SetAway( bool On );

    void        Toggle();
    void        ShowOnly( CmpPanel* Panel );
    void        ShowBoth();
    // 단독 전환 키를 눌렀다. 혼자 누르는 키(F11)는 '더 넓게'라서, 보이는 화면이 미리 보기면 전체 화면을 켜고 끈다.
    // Ctrl·Alt 를 함께 누르는 키(Ctrl+Alt+F9)는 어디서나 단독 모드와 양쪽 보기를 바꾼다.
    void        PressKey( bool Modified );
    // 미리 보기를 전체 화면으로 보거나 되돌린다(hc.viewer.fullscreen, 단추).
    void        ToggleFullscreen();
    CPreviewFullscreen& Fullscreen() const { return *fullscreen_; }
    // 단독 모드에서 화면을 채운 미리 보기의 파일 이름. 창 제목에 쓴다.
    QString     PreviewTitle() const;
    // Tab 으로 패널을 바꾸기 직전에 부른다. 단독 모드의 상세 칸은 목록에 딸린 것이라, 닫아서 그 패널의 파일 화면이
    // 보이게 한다. 목록으로 돌아오면 다시 연다. 저장 확인에서 취소하면 false.
    bool        ParkDetail();
    // 모두 보일 때만 두 패널의 자리를 바꿀 수 있다.
    bool        CanExchange() const;
    // 활성 패널이 바뀌었다. 단독 모드면 그 패널이 화면을 쓴다.
    void        SetCurrentPanel( CmpPanel* Panel );
    void        Relayout();
    // 설정에서 열 세트나 빠른 보기 방식을 바꿨다. 보고 있는 화면에 바로 반영한다.
    void        ReloadSettings();
    // 패널에서 보이는 화면이 바뀌었다(탭 전환, 미리 보기·상세·도구 열고 닫기).
    void        ContentChanged( CmpPanel* Panel );

    // 작업공간에 저장하는 값.
    QJsonObject Capture() const;
    void        Restore( const QJsonObject& Saved );

    // 상세 화면이 따라가는 화면(시스템 · 레지스트리 · 환경 변수 · 태그). 상세가 아니면 nullptr.
    static const QWidget* DetailSource( const CViewT* View );
    // 단독 모드에서 화면을 채운 미리 보기 안에 키 입력이 있으면 그 미리 보기.
    CQuickView* InsidePreview() const;
    // 지금 지정된 '양쪽 보기 · 단독 모드' 키 가운데 미리 보기와 터미널 안에서도 듣는 것, 미리 보기 안의 전체 화면 키.
    static QString BothKeyText();
    static QString FullscreenKeyText();
    // 상태 줄 왼쪽에 늘 보이는 글.
    QString     StatusText() const;
    // 숨은 패널의 폴더로 복사하는 동안 탭 줄 단추 안에 보이는 진행률(0..1). 값이 없으면 없앤다.
    void        SetHiddenProgress( const CmpPanel* Target, std::optional<double> Value );

  signals:
    // 패널을 바꿔 달라는 요청. 메인 창이 활성 패널을 바꾸고 포커스를 옮긴다.
    void        panelRequested( CmpPanel* Panel );
    void        switchRequested();
    // 닫아 두었던 상세를 다시 연다. Source 는 그 상세가 따라가는 화면이다.
    void        detailRequested( QWidget* Source );
    // 미리 보기 도구 줄의 이전/다음. 목록의 커서를 옮긴다.
    void        stepRequested( int Delta );
    // 상태 줄에 잠시 보일 글.
    void        noticeRequested( const QString& Text );
    void        changed();

  private:
    // Side 의 미리 보기나 상세가 따라가는 목록의 패널. 없으면 nullptr.
    CmpPanel*   sourceOf( const CmpPanel* Side ) const;
    // 단독 모드에서 숨은 패널로 가는 단추가 가리키는 패널.
    CmpPanel*   other( const CmpPanel* Panel ) const;
    Plan        wanted() const;
    void        apply( const Plan& Next );
    void        rememberDetailWidth();
    void        setActive( bool Active );
    void        syncTabBars();
    void        syncPreviews();
    void        syncColumns( const Plan& Next );
    void        syncPaused( const Plan& Next );
    bool        previewOpen() const;
    void        bindPreview( CQuickView* View );
    static CViewT* view( const CmpPanel* Panel );
    static QString target( const CmpPanel* Panel );

    QMainWindow*              window_;
    CPanelSet*                set_;
    bool                      active_ = false, away_ = false;
    QPointer<CmpPanel>        current_;
    Plan                      plan_;
    bool                      applying_ = false, again_ = false;
    QHash<QString, int>       widths_;
    // 열 때 바로 단독 모드로 바꾼 화면. 그 화면이 닫히면 모두 보는 화면으로 돌아간다.
    QPointer<QWidget>         automatic_;
    struct Bound
    {
        QPointer<QWidget>     seen_;
        QPointer<CSoloTabBar> bar_;
    };
    QHash<CmpPanel*, Bound>   bound_;
    CPreviewFullscreen*       fullscreen_ = nullptr;
    QPointer<QWidget>         parked_;
    QPointer<CmpPanel>        parkedMain_;
};
