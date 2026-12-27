#pragma once

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "tabPopups.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/tabs/tabGroups.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CSoloMode;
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

#include <array>
#include <functional>

// 탭 관리: 탭 메뉴와 탭 줄 메뉴, 닫은 탭, 탭 묶음, 탭 목록과 전환 창, 끌어 놓기.
// 탭 하나하나의 동작은 CmpPanel(cmpPanelTabs.cpp)이 하고, 여기는 두 패널을 아우르는 일과 화면을 맡는다.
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

    // Active 는 지금 쓰는 패널을 돌려준다.
    CTabManager( QMainWindow* Window, CSoloMode* Solo, CmpPanel* Left, CmpPanel* Right, std::function<CmpPanel*()> Active );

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
    // 묶음의 탭을 양쪽 패널에 연다. 연 탭 수를 돌려준다.
    int         OpenGroup( const hc::tabs::Group& Group );
    const QList<ClosedTab>& ClosedTabs() const { return closed_; }
    hc::ui::TabSwitcher&    Switcher() const { return *switcher_; }

signals:
    // 그 패널( 0 왼쪽, 1 오른쪽 )을 앞에 두고 키 입력을 옮겨 달라는 요청.
    void        panelRequested( int Index );
    void        settingsRequested();
    // 새 목록이 생겼을 수 있다.
    void        tabsOpened();

protected:
    bool        eventFilter( QObject* Object, QEvent* Event ) override;

private:
    enum class Side { Others, Left, Right };
    CmpPanel*   other( const CmpPanel* Panel ) const { return panels_[Panel == panels_[0] ? 1 : 0]; }
    CmpPanel*   left() const { return panels_[panels_[0]->IsLeft() ? 0 : 1]; }
    CmpPanel*   panelOf( const QObject* Widget ) const;
    void        bindStrip( CmpPanel* Panel );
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
    std::array<CmpPanel*, 2>   panels_;
    std::function<CmpPanel*()> active_;
    QList<ClosedTab>           closed_;
    QHash<QString, QPointer<QMenu>> sections_;
    hc::ui::TabSwitcher*       switcher_ = nullptr;
    QPointer<hc::ui::TabListPopup> list_;
    // 끌고 있는 탭과 놓은 자리. 옮기기는 끌기가 끝난 뒤에 한다.
    QPointer<CmpPanel>         dragPanel_, dropPanel_;
    QString                    dragTab_;
    int                        dropAt_ = -1;
    bool                       dropCopy_ = false;
    // 파일을 끌고 머무는 탭.
    QPointer<CmpPanel>         hoverPanel_;
    QString                    hoverTab_;
    QTimer                     hover_;
};
