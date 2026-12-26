#pragma once

/// 모듈

/// UIs
#include "panelSplitter.hpp"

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
#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QObject>
#include <QPointer>

#include <array>
#include <optional>

// 단독 모드: 한 패널이 양쪽 패널 자리를 모두 쓴다.
// 어느 패널을 보일지는 여기 한 곳에서 정한다(Relayout). 패널이 바뀌거나 미리 보기·상세가 열리고 닫히면
// 메인 창이 알려 준다. 명령·단추·메뉴는 상태만 바꾸고 배치를 직접 건드리지 않는다.
class CSoloMode : public QObject
{
    Q_OBJECT
  public:
    enum class Shape
    {
        Both,    // 양쪽 보기
        List,    // 패널 하나
        Preview, // 미리 보기가 전체를 쓰고, 목록은 뒤에서 키 입력을 받는다
        Detail,  // 목록 + 오른쪽 상세 칸
    };
    // main_: 목록이 있는 패널(또는 하나만 보이는 패널), side_: 미리 보기나 상세가 있는 패널. 없으면 -1.
    struct Plan
    {
        Shape   shape_ = Shape::Both;
        int     main_ = 0;
        int     side_ = -1;
        QString width_; // 상세 칸 너비를 기억하는 이름
        bool operator==( const Plan& ) const = default;
    };

    CSoloMode( QMainWindow* Window, CPanelSplitter* Splitter, CmpPanel* Left, CmpPanel* Right );

    bool        Active() const { return active_; }
    const Plan& Current() const { return plan_; }
    // 지금 보이는 배치에서 화면에 없는 패널. 없으면 nullptr.
    CmpPanel*   HiddenPanel() const;
    bool        IsHidden( const CmpPanel* Panel ) const { return Panel && Panel == HiddenPanel(); }

    void        Toggle();
    void        ShowOnly( int Index );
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
    // 양쪽 보기에서만 두 패널의 자리를 바꿀 수 있다.
    bool        CanExchange() const;
    // 두 패널이 자리를 바꾼다. 너비는 패널을 따라가고, 패널 안의 화면은 다시 만들지 않는다.
    void        ExchangePanels();
    // 활성 패널이 바뀌었다. 단독 모드면 그 패널이 화면을 쓴다.
    void        SetCurrentPanel( int Index );
    void        Relayout();
    // 설정에서 열 세트나 빠른 보기 방식을 바꿨다. 보고 있는 화면에 바로 반영한다.
    void        ReloadSettings();
    // 패널에서 보이는 화면이 바뀌었다(탭 전환, 미리 보기·상세·도구 열고 닫기).
    void        ContentChanged( CmpPanel* Panel );

    // 작업공간에 저장하는 값. 단독 모드여도 나눔 비율은 양쪽 보기의 것을 쓴다.
    QByteArray  SplitterState() const;
    QJsonObject Capture() const;
    void        Restore( const QJsonObject& Saved );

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
    void        panelRequested( int Index );
    void        switchRequested();
    // 닫아 두었던 상세를 다시 연다. Source 는 그 상세가 따라가는 화면이다.
    void        detailRequested( QWidget* Source );
    // 미리 보기 도구 줄의 이전/다음. 목록의 커서를 옮긴다.
    void        stepRequested( int Delta );
    void        changed();

  private:
    CmpPanel*   panel( int Index ) const { return panels_[Index == 1 ? 1 : 0]; }
    int         indexOf( const CmpPanel* Panel ) const { return Panel == panels_[1] ? 1 : 0; }
    Plan        wanted() const;
    void        apply( const Plan& Next );
    void        captureBoth();
    void        rememberDetailWidth();
    void        setActive( bool Active );
    void        syncTabBars();
    void        syncPreviews();
    void        syncColumns( const Plan& Next );
    void        buildTabBar( int Index );
    void        fillTabMenu( QMenu* Menu, int Index );
    bool        previewOpen() const;
    void        bindPreview( CQuickView* View );
    static CViewT* view( const CmpPanel* Panel );
    static QString target( const CmpPanel* Panel );

    QMainWindow*              window_;
    CPanelSplitter*           splitter_;
    std::array<CmpPanel*, 2>  panels_;
    bool                      active_ = false;
    int                       current_ = 0;
    Plan                      plan_;
    bool                      applying_ = false, again_ = false;
    QByteArray                bothState_;
    QList<int>                bothSizes_;
    QHash<QString, int>       widths_;
    // 열 때 바로 단독 모드로 바꾼 화면. 그 화면이 닫히면 양쪽 보기로 돌아간다.
    QPointer<QWidget>         automatic_;
    std::array<QPointer<QWidget>, 2> seen_;
    std::array<CSoloTabBar*, 2>      bars_{};
    CPreviewFullscreen*       fullscreen_ = nullptr;
    QPointer<QWidget>         parked_;
    int                       parkedMain_ = 0;
};
