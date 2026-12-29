#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"
#include "UniqueLibs/workspace/ui/workspaceCreateDialog.hpp"
#include "UniqueLibs/workspace/ui/workspaceModel.hpp"
#include "UniqueLibs/workspace/ui/workspaceSettingsPage.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CPanelSet;
class CommandUiBridge;
class CWorkspaceManager;
class CWorkspacePage;
class QDialog;
class QMainUI;
namespace hc::ui::workspace
{
class CInputStateLabel;
class CWorkspaceButton;
class CWorkspaceSwitcher;
}

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <chrono>
#include <optional>


// 워크스페이스를 고르고 고치는 화면: 메뉴 줄의 입력 상태와 단추, 전환 화면, 새로 만들기 · 이름 바꾸기 · 삭제와 되돌리기,
// 끝내기 확인. 목록과 전환 자체는 CWorkspaceManager 가 한다.
class CWorkspaceUi : public QObject
{
    Q_OBJECT
    friend class CAppWindows;
    Q_MOC_INCLUDE( "HyperCommander/UIs/cmpPanel.hpp" )

  public:
    using Entry = hc::ui::workspace::Entry;
    using RunningItem = hc::ui::workspace::RunningItem;
    using CreateOptions = hc::ui::workspace::CreateOptions;
    using CreateRequest = hc::ui::workspace::CreateRequest;

    CWorkspaceUi( QMainUI* Main, CommandUiBridge* Bridge );

    QWidget*          InputState() const;
    QWidget*          Button() const;

    static bool       Handles( const QString& Id ) { return Id.startsWith( u"hc.workspace." ); }
    bool              CanInvoke( const QString& Id ) const;
    void              Invoke( const QString& Id );
    // 파일 작업 창처럼 메인 창과 함께 쓰는 창에서도 전환 단축키를 받는다. 같은 창에 여러 번 불러도 된다.
    void              ShareKeys( QDialog* Dialog );

    // 카드와 메뉴, 보낼 곳 목록이 그리는 자료. 아직 열지 않은 워크스페이스는 저장한 값으로 만든다.
    QList<Entry>      Entries() const;
    // 없애거나 끝내면 끊기는 일. Workspace 가 비면 모든 워크스페이스. Panels 가 있으면 그 패널의 것만.
    QList<RunningItem> Running( const QString& Workspace = {}, const QStringList& Panels = {} ) const;
    // 워크스페이스나 그 패널을 없애면 끊기는 일과 사라지는 내용을 보이고 묻는다. 없으면 묻지 않는다.
    // 묻기 전에 있던 저장하지 않은 내용을 돌려준다. 그만두면 빈 값.
    std::optional<hc::ui::UnsavedItems> AskLoss( const QString& Workspace, const QStringList& Panels, const QString& Title, QWidget* Parent, bool Confirm = false ) const;
    CreateOptions     Options() const;
    // 틀대로 채운 새 워크스페이스. 만들 수 없으면 패널이 비어 있다.
    hc::workspace::Workspace Fill( const CreateRequest& Request ) const;
    // 틀대로 만들고 그 워크스페이스의 id 를 돌려준다. 자리가 없으면 빈 글자.
    QString           Make( const CreateRequest& Request );

    void              OpenSwitcher();
    void              Create();
    void              Rename( const QString& Id );
    void              Duplicate( const QString& Id );
    void              Delete( const QString& Id );
    void              Manage();
    // 끝내면 끊기는 일이 있으면 한 번 묻는다. 끝내도 되면 true.
    bool              ConfirmQuit( bool Exiting = false );
    // 되돌리기를 기다리는 것을 마저 지운다. 저장하고 끝내기 전에 부른다.
    void              FinishUndo();

    // 설정이 바뀌었다.
    void              ApplySettings();
    // 보관한 '고치던 값'의 수와, 모두 지우기.
    int               DraftCount() const;
    void              ClearDrafts();
    // 설정 화면의 목록: 채울 값과, 고친 것을 적용하기.
    QList<hc::ui::workspace::WorkspaceSetup> Setups() const;
    // Approved: 설정 화면에서 버리기로 답한 내용. 그 뒤에 고친 것은 다시 묻는다.
    void              ApplySetups( const QList<hc::ui::workspace::WorkspaceSetup>& Items, hc::ui::UnsavedItems Approved = {} );
    // 상태가 바뀐 것 같을 때마다 부른다. 여러 번 불러도 한 번만 다시 만든다.
    void              Refresh();
    // 음악을 틀기 시작했다. 소리가 나는 곳을 적어 둔다.
    void              AudioStarted( const CmpPanel* Panel );

  private:
    friend struct CommandWindowTests;
    // 카드의 표시 하나와, 그 워크스페이스로 갔을 때 처음 보일 곳.
    struct Mark
    {
        hc::ui::workspace::Badge kind_ = hc::ui::workspace::Badge::None;
        QString                  text_, panel_, tab_;
        std::string              job_;
    };
    Entry             describe( const CWorkspacePage* Page, int Number ) const;
    Mark              mark( const CWorkspacePage* Page ) const;
    // 그 일을 시작할 때 보고 있던 워크스페이스와 패널.
    struct Visit
    {
        std::chrono::steady_clock::time_point at_;
        QString                               workspace_, panel_;
    };
    const Visit*      visit( std::chrono::steady_clock::time_point When ) const;
    void              remember();
    void              rebuild();
    // 함께 쓰는 창에서 눌렀다. 메인 창으로 옮겨 간 뒤에 전환한다.
    void              leaveDialog( const QString& Id );
    void              invokeActive( const QString& Id, int Tries );
    void              go( const QString& Id );
    void              select( const QString& Id, bool Alternate, bool BadgeClick = false );
    void              reorder( const QString& Id, int Index );
    void              detachAt( const QString& Id, const QPoint& At );
    void              mergeAt( const QString& Id, hc::ui::workspace::CWorkspaceButton* Target );
    void              applyWindowSettings( const hc::workspace::Settings& Settings );
    void              updateUndoHeight();
    void              openTab( const QString& Workspace, const QString& Panel, const QString& Tab );
    static void       activateTab( CPanelSet* Set, const QString& Panel, const QString& Tab );
    void              openFolder( const QString& Place );
    void              notice( const QString& Text ) const;
    QList<hc::ui::workspace::FolderEntry> folders();
    // 지운 워크스페이스를 없앤다. 고친 문서를 닫지 못해 되돌렸으면 까닭을 알리고 false.
    bool              discard( const QString& Id, const hc::ui::UnsavedItems& Approved = {} );
    // 저장하지 않은 내용(CmpPanel::UnsavedOf). 아직 다시 열지 않아 보관해 둔 것도 센다.
    hc::ui::UnsavedItems unsaved( const CWorkspacePage* Page, const QStringList& Panels = {} ) const;
    // 이미 만든 화면을 설정에서 정한 배치로 바꾼다. 안 되면 까닭을 돌려준다.
    QString           reshape( CWorkspacePage* Page, const hc::ui::workspace::WorkspaceSetup& Item, const hc::ui::UnsavedItems& Approved );

    QMainUI*                                       main_;
    CommandUiBridge*                               bridge_;
    CWorkspaceManager*                             manager_;
    hc::ui::workspace::CInputStateLabel*           input_ = nullptr;
    hc::ui::workspace::CWorkspaceButton*           button_ = nullptr;
    QPointer<hc::ui::workspace::CWorkspaceSwitcher> switcher_;
    QPointer<hc::ui::workspace::CUndoLine>         undo_;
    QTimer                                         refresh_, tick_;
    QList<Visit>                                   visits_;
    // 전환 화면에 보인 최근 폴더의 원래 위치.
    QHash<QString, hc::storage::Locator>           places_;
    bool                                           asking_ = false, leavingDialog_ = false;
};
