#pragma once

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "panelSet.hpp"
#include "tabPopups.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/tabs/tabGroups.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CSoloMode;
class CWorkspacePage;
class CPanelCommands;
namespace hc::ui::workspace { class TabDropOverlay; }
class QDropEvent;
class QMenu;
namespace fm::ui { class Menu; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <QHash>
#include <QMainWindow>
#include <QObject>
#include <QPointer>
#include <QTimer>


// 탭 관리: 탭 메뉴와 탭 줄 메뉴, 닫은 탭, 탭 묶음, 탭 목록과 전환 창, 끌어 놓기.
// 탭 하나하나의 동작은 CmpPanel(cmpPanelTabs.cpp)이 하고, 여기는 여러 패널을 아우르는 일과 화면을 맡는다.
class CTabManager : public QObject
{
    Q_OBJECT
public:
    // 닫은 탭. HC 를 끝내면 사라진다.
    struct ClosedTab
    {
        hc::workspace::TabState tab_;
        QPointer<CmpPanel>      panel_;
        int                     index_ = 0;
    };

    CTabManager( QMainWindow* Window, CSoloMode* Solo, CPanelSet* Set );
    // '왼쪽 패널로'.
    static QString Toward( const QString& PanelName );
    // 패널을 받아들이고 놓는다. 메인 창이 패널을 더하거나 뺄 때 한 번씩 부른다.
    void        Bind( CmpPanel* Panel );
    void        Release( CmpPanel* Panel );
    // 패널 등록과 단독 보기 줄이 준비된 뒤에 만든다. 작업공간별 연결은 SetHooks로 받는다.
    CPanelCommands* Commands() const;
    bool        CanDropOnWorkspace( const QString& Id, const QString& Tab, bool Copy ) const;
    void        DropOnWorkspace( const QString& Id, bool Copy );

    // 다루는 워크스페이스를 바꾼다. 닫은 탭 기록은 워크스페이스마다 따로다.
    void        Use( CSoloMode* Solo, CPanelSet* Set );
    // 보고 있던 워크스페이스를 떠난다. 떠 있는 목록과 메뉴, 끌던 것을 거둔다.
    void        Leave();
    QList<ClosedTab> Detach( CWorkspacePage* Page );
    void        Attach( CWorkspacePage* Page, QList<ClosedTab> History );

    // 없앤 워크스페이스의 탭을 닫은 탭에 넣는다. 다시 열면 그때 보고 있는 패널에 연다.
    void        Remember( const QList<hc::workspace::TabState>& Tabs );

    // 이 클래스가 실행하는 명령. 예전부터 있던 새 탭 · 닫기 · 옮기기 명령은 브리지가 그대로 처리한다.
    static bool Handles( const QString& Id );
    bool        CanInvoke( const QString& Id ) const;
    // Index 는 명령을 부른 목록의 항목이다. 없으면 커서의 항목을 쓴다.
    void        Invoke( const QString& Id, const QModelIndex& Index = {} );
    // Ctrl+Tab. 전환 창이 맡았으면 true.
    bool        Step( int Delta );
    // 같은 폴더를 연 탭이 있고 그렇게 설정했으면 그 탭으로 간다( 즐겨찾기 ).
    bool        ShowExisting( const QString& Path );

    // 주 메뉴가 끼워 넣는 하위 메뉴( tabColor, tabLock, tabRecent, tabGroups ). 열 때 지금 탭에 맞춰 채운다.
    QHash<QString, QPointer<QMenu>> Sections() const { return sections_; }
    void        RefreshSections();

    // 탭 메뉴를 연다. Keyboard 면 탭 바로 아래에 열고 첫 항목을 고른다.
    void        OpenTabMenu( CmpPanel* Panel, int Index, const QPoint& At, bool Keyboard );
    void        OpenStripMenu( CmpPanel* Panel, const QPoint& At );
    void        OpenList( CmpPanel* Panel );
    void        OpenName( CmpPanel* Panel, int Index );
    void        Reopen( int Which = 0 );
    // 묶음의 왼쪽 탭은 첫째 패널에, 오른쪽 탭은 대상 패널에 연다. 연 탭 수를 돌려준다.
    int         OpenGroup( const hc::tabs::Group& Group );
    const QList<ClosedTab>& ClosedTabs() const { return closed_; }
    hc::ui::TabSwitcher&    Switcher() const { return *switcher_; }

signals:
    // 그 패널을 앞에 두고 키 입력을 옮겨 달라는 요청.
    void        panelRequested( CmpPanel* Panel );
    void        settingsRequested();
    // 새 목록이 생겼을 수 있다.
    void        tabsOpened();

protected:
    bool        eventFilter( QObject* Object, QEvent* Event ) override;

private:
    enum class Side { Others, Left, Right };
    // 보내고 여는 대상. 패널이 하나뿐이면 nullptr.
    CmpPanel*   other( const CmpPanel* Panel ) const { return set_->Target( Panel ); }
    // 묶음의 왼쪽 · 오른쪽 탭이 갈 패널: 첫째 패널과, 첫째에서 본 대상 패널. 하나뿐이면 둘 다 그 패널이다.
    // 탭을 여는 동안 활성이 바뀌면 대상도 달라진다. 시작할 때 한 번만 정한다.
    struct GroupPanels { CmpPanel *left_ = nullptr, *right_ = nullptr; };
    GroupPanels groupPanels() const;
    CmpPanel*   panelOf( const QObject* Widget ) const;
    void        run( const QString& Id, CmpPanel* Panel, int Index, const QModelIndex& Item = {} );
    bool        can( const QString& Id, CmpPanel* Panel, int Index, const QModelIndex& Item = {} ) const;
    QStringList closable( CmpPanel* Panel, int Index, Side Which ) const;
    void        fillTabMenu( fm::ui::Menu* Menu, CmpPanel* Panel, int Index );
    void        fillColor( QMenu* Menu, CmpPanel* Panel, const QString& Tab );
    void        fillLock( QMenu* Menu, CmpPanel* Panel, const QString& Tab );
    void        fillRecent( QMenu* Menu );
    void        fillGroups( QMenu* Menu );
    fm::ui::Menu* newMenu( const char* Name, int Width );
    void        saveGroup();
    void        manageGroups();
    QList<hc::ui::TabRow> rows() const;
    QModelIndex cursorItem( const CmpPanel* Panel ) const;
    void        activate( CmpPanel* Panel );
    void        message( const QString& Text ) const;
    void        overflow( const CmpPanel* Panel ) const;
    // 끌어 놓기.
    void        startDrag( CmpPanel* Panel, int Index );
    bool        tabDrag( QEvent* Event, QWidget* At, CmpPanel* Panel );
    bool        fileDrag( QEvent* Event, QWidget* At, CmpPanel* Panel );
    void        clearDrop();
    void        hint( const QString& Text, QWidget* At ) const;

    QMainWindow*               window_;
    CSoloMode*                 solo_;
    CPanelSet*                 set_;
    QList<ClosedTab>           closed_;
    // 지금 보지 않는 워크스페이스에서 닫은 탭.
    QHash<const QObject*, QList<ClosedTab>> closedElsewhere_;
    QHash<QString, QPointer<QMenu>> sections_;
    hc::ui::TabSwitcher*       switcher_ = nullptr;
    QPointer<hc::ui::TabListPopup> list_;
    // 끌고 있는 탭과 놓은 자리. 옮기기는 끌기가 끝난 뒤에 한다.
    QPointer<CmpPanel>         pressedPanel_, dragPanel_, dropPanel_;
    QPointer<CTabManager>      dropOwner_;
    QString                    pressedTab_, dragTab_;
    // 열려 있는 탭 메뉴와 그 메뉴가 다루는 패널.
    QPointer<QMenu>            menu_;
    QPointer<CmpPanel>         menuPanel_;
    int                        dropAt_ = -1;
    bool                       dropCopy_ = false, onWorkspace_ = false;
    std::optional<hc::workspace::Edge> dropSide_;
    QString                    dropWorkspace_;
    QPointer<hc::ui::workspace::TabDropOverlay> overlay_;
    // 파일을 끌고 머무는 탭.
    QPointer<CmpPanel>         hoverPanel_;
    QString                    hoverTab_;
    QTimer                     hover_;
};
