#pragma once

/// 모듈

/// UIs
#include "panelTree.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/workspaceState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CPanelSet;
class CSoloMode;
class QMainWindow;
class CWorkspaceManager;
class CTabManager;
class QStackedWidget;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <QObject>
#include <QPixmap>
#include <QPointer>


// 워크스페이스 하나: 이름 · 그림과 패널 배치, 단독 모드. 처음 볼 때까지는 저장한 값만 가지고 있고, 그 뒤로는 화면이 그 값을 대신한다.
// 창 안에서는 화면을 숨기고, 다른 창으로 갈 때도 같은 트리를 새 스택에 붙인다.
class CWorkspacePage : public QObject
{
    Q_OBJECT

  public:
    CWorkspacePage( QMainWindow* Window, QStackedWidget* Stack, const hc::workspace::Workspace& Saved, QObject* Parent = nullptr );
    // 화면도 함께 없앤다.
    ~CWorkspacePage() override;
    QMainWindow*             Attached() const;
    bool                     IsMoving() const { return moving_; }
    CWorkspaceManager*       Manager() const;
    void                     Rehost( QMainWindow* Window, QStackedWidget* Stack );

    QString                  Id() const { return saved_.id_; }
    QString                  Name() const { return saved_.name_; }
    QString                  Icon() const { return saved_.icon_; }
    void                     SetLook( const QString& Name, const QString& Icon );
    // 켤 때 정한 탭만 연다. 켜면 지금 탭이 정한 탭이 된다.
    bool                     IsFixed() const { return saved_.startup_ == hc::workspace::Startup::Fixed; }
    void                     SetFixed( bool On );

    // 패널과 단독 모드를 만든다. 탭은 Open 이 연다.
    void                     Build();
    bool                     IsBuilt() const { return set_ != nullptr; }
    // 창에서 차지할 크기가 정해진 뒤 한 번 부른다. 저장한 단독 모드로 들어간다.
    void                     Settle();
    // 다른 워크스페이스가 앞에 있다. 폴더 변경은 기록만 모으고, 돌아오면 그때 반영한다.
    void                     SetAway( bool On );
    // 저장한 탭을 연다. 활성 패널부터 읽는다.
    void                     Open( const QJsonObject& Defaults );
    bool                     IsOpened() const { return opened_; }
    // 오래 숨은 목록을 놓는다. 셸, 도구 화면, 미리 보기와 Keep 패널은 그대로 둔다. 앞에 오면 SetAway 가 다시 연다.
    void                     Rest( const QString& Keep );
    bool                     IsResting() const { return resting_; }
    // 되살릴 탭을 바꾼다. 아직 열지 않았을 때만 쓴다.
    void                     Prepare( const hc::workspace::Workspace& Saved ) { if( !opened_ ) saved_ = Saved; }

    // 저장할 값. 열지 않았으면 읽은 값 그대로다.
    hc::workspace::Workspace Capture() const;
    // 열지 않은 것까지 모든 탭의 id.
    QStringList              TabIds() const;

    CPanelTree*              Tree() const { return tree_; }
    CPanelSet*               Panels() const { return set_; }
    CSoloMode*               Solo() const { return solo_; }
    CmpPanel*                Panel( const QString& Id ) const;

    // 떠날 때 찍은 그림. 메모리에만 둔다.
    void                     TakePicture();
    void                     ClearPicture() { picture_ = {}; }
    QPixmap                  Picture() const { return picture_; }

    // 떠날 때 키 입력을 받던 위젯.
    QPointer<QWidget>        focus_;
    std::function<void( CTabManager* )> restoreTabs_;
    QPointer<QWidget>         entered_;
    // 보이지 않게 된 때(QElapsedTimer 의 msecsSinceReference). 보이는 동안은 0.
    qint64                   hiddenAt_ = 0;

  private:
    friend class CAppWindows;
    static constexpr int     PictureWidth = 960;

    QPointer<QMainWindow>    window_;
    QPointer<QStackedWidget> stack_;
    hc::workspace::Workspace saved_;
    QPointer<CPanelTree>     tree_;
    CPanelSet*               set_ = nullptr;
    CSoloMode*               solo_ = nullptr;
    bool                     settled_ = false, opened_ = false, resting_ = false, moving_ = false;
    QPixmap                  picture_;
};
