#pragma once

#include <QtCore>

#include "builtInFsModel.hpp"
#include "cmnTypeDefs.hpp"

#include "ui_cmpPanel.h"
#include "Components/cmpView.hpp"
#include "Modules/mdlFileSystem.hpp"
#include "UniqueLibs/previewDocumentKey.hpp"
#include <fmstyle/Glyphs.h>
#include <fmstyle/TabMarks.h>

namespace fm::ui { class PanelTabStrip; class BreadcrumbBar; class DriveButton; class CommandLine; class SegmentedControl; class PanelStatusBar; class ProgressBar; class ErrorPanel; class StatusBand; }
namespace hc::remote::panel { enum class State; }
namespace hc::wfx { class Mount; }
class GitPanel;
class CFsModelT;
class QMainUI;
class CFSProxyModel;
class CFSModel;
class CViewT;
class CSystemView;
class CTerminalPage;
class CDocumentPage;
namespace hc::document { class DocumentTab; class DocumentTabs; }
namespace hc::workspace { struct Draft; }
class CWorkspacePage;
class QMainWindow;
namespace hc::tag { class TagView; class TagDetailView; }
class CEnvironmentView;
class CEnvironmentDetailView;
class CRegistryView;
class CRegistryDetailView;
namespace hc::ui { class PanelPathBar; class RecycleBar; class RecyclePage; struct RecycleNotice; }
namespace hc::recycle { struct PanelView; }
namespace hc::jobs { struct JobProgressLine; }

namespace Qtitan
{
    class Grid;
    class GridViewBase;
    class GridSelection;
    class GridBandedTableView;
    class ContextMenuEventArgs;
    class CellClickEventArgs;
    class RowClickEventArgs;
    class EditorEventArgs;
}

/*!
 * 
 *
 * 초기화 순서
 * 1. UI 초기화, 컨트롤 설정
 * 2. UI 에 색상 구성표 적용
 * 3. 패널에 기본 탭 추가( GridView )
 * 4. 비동기로 각 탭마다 새로고침 시도
 *      Set CurrentVolume On cbxVolume
 *          -> 헤더의 VolumeInfo 갱신
 *          -> View 에서 Model 을 획득 후 경로 등 설정 후 새로고침
 *              -> Model 에서 새로고침 후 디렉토리 변경 통지를 받아 DirectoryInfo 갱신
 *
 */

class CmpPanel : public QWidget
{
    Q_OBJECT

    friend class GitPanel;
    friend class BookPanel;
    friend class CTabTransfer;
    GitPanel* git_ = nullptr;
    struct TyTabState
    {
        int                         Index = -1;
        CViewT*                     View = nullptr;
        CViewT*                     QuickView = nullptr;
        // 프로세스·서비스 보기. 파일 보기(View)와 모델은 숨긴 채 유지하고 탭 페이지만 덮는다.
        CViewT*                     SystemView = nullptr;
        QString                     revealName_;
        QString                     revealFolder_;
        CFsModelT*                  Model = nullptr;
        CFSProxyModel*              ProxyModel = nullptr;
        QString                    navigationStatus_, navigationTarget_;
        // 마지막 이동 실패(오류 화면 · 패널 상태 줄): 실패한 경로 · 시각 · 파일(압축 · 컨테이너)로 열었는가.
        QString                    failedPath_;
        QDateTime                  failedAt_;
        bool                       navigationArchive_ = false, failedFile_ = false;
        // 영향 줄(er-01): 실패한 폴더의 상위 폴더가 있는지 한 번만 본다(로컬 고정 드라이브만). 비면 없음 · 확인 안 함.
        QString                    parentCheckedFor_, parentOpenName_;

        quint64                     SelectedSize = 0;
        int                         SelectedFileCount = 0;
        int                         SelectedDirectoryCount = 0;
        quint64                     footerTotalSize_ = 0;
        int                         footerFileCount_ = 0, footerDirectoryCount_ = 0;
        bool                        footerValid_ = false, automaticSnapshot_ = false;
        hc::workspace::TabState     workspace_;
        std::optional<hc::workspace::TabState> searchOrigin_;
        QJsonObject searchScroll_, searchGroups_;
        bool restoreSearchGroups_ = false;
        // 평면 보기 중 패널 메뉴에서 고른 평면 폴더 세트. 평면을 끝내면 지운다.
        QUuid flatChosen_;
        bool                       pending_ = false, restoreSelection_ = false;
        // 잠긴 탭이 잠근 폴더를 떠나기 직전의 모습. 잠근 폴더에 있으면 비어 있다.
        std::optional<hc::workspace::TabState> lockKept_;
        // 잠근 폴더를 다시 여는 중이다. 이때 도착한 위치는 사용자가 옮긴 것이 아니라 그 폴더의 다른 표기다.
        bool                       lockSettling_ = false;
        QString                    lockTarget_;
        // 뒤에 있는 동안 끊겼던 연결이 돌아왔다. 앞으로 올 때 목록을 새로 읽는다.
        bool                       remoteStale_ = false;
        // 파일 목록 없이 QuickView 자리의 화면만 보이는 탭(만화 정보). 작업공간에 저장하지 않고, 화면을 닫으면 탭도 닫는다.
        bool                       tool_ = false;
        QString                    toolFrom_;

        CViewT::TyEnViewMode        GetViewMode() const { return QuickView != nullptr ? QuickView->GetViewMode() : SystemView ? SystemView->GetViewMode() : View ? View->GetViewMode() : CViewT::VM_GRID; }
        QModelIndex                 ConvertToSrcIndex( const QModelIndex& Index ) const { if( ProxyModel != nullptr ) return ProxyModel->mapToSource( Index ); return Index; }

// QVector< QModelIndex >      SelectedRowIndex;      // 데이터를 획득하려면 ProxyModel 을 통해 SourceIndex 로 변환해야한다.
//        //int                             LastFocusedRowIndex = -1;
    };

    using TySpTabState = std::shared_ptr<TyTabState>;

public:
    CmpPanel( QWidget* parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );

    // 이 패널이 무엇인가. 배치(CPanelSet)가 만들 때 한 번 정하고, 자리를 바꿔도 그대로다. ColumnKey 는 열 너비와 기본 열 세트를
    // 기억하는 이름이다.
    void                            SetIdentity(const QString& Id, const QString& ColumnKey);
    QString                         Id() const { return id_; }
    QString                         ColumnKey() const { return columnKey_; }
    // 사용자가 붙인 이름. 화면에 쓰는 이름은 CPanelSet::DisplayName 이 정한다.
    QString                         Name() const { return name_; }
    void                            SetName(const QString& Name) { name_ = Name; }
    // 빠른 보기나 상세를 여는 동안만 있는 칸. 탭이 하나뿐이고 파일을 읽지 않으며 저장하지 않는다.
    void                            SetTemporary();
    bool                            IsTemporary() const { return temporary_; }
    // 앞에 있는 탭을 미리 보기나 상세가 덮고 있는가.
    bool                            HasOverlay() const
    {
        const auto State = vecTabStates.value(CurrentTabIndex());
        return State && State->QuickView;
    }
    static constexpr int            MaxTabs = 64;
    // 이 패널에 둘 수 있는 탭의 수.
    int                             TabLimit() const { return temporary_ ? 1 : MaxTabs; }
    // 패널을 없애기 전에 부른다. 저장하지 않은 내용이 있으면 그 탭을 보이며 묻고, 취소하면 false.
    // Remember 면 폴더 탭을 닫은 탭으로 알린다. Answered 는 이미 물어 버리기로 한 내용이다. 있으면 묻지 않고 모두 닫는다.
    // 그때는 이 패널을 덮은 빠른 보기의 답을 먼저 받아 두어야 한다(SettleQuick).
    bool                            RequestClose(bool Remember = true, const hc::ui::UnsavedItems* Answered = nullptr);
    // 목록 아래의 만화 정보를 닫는다. 저장하지 않은 내용을 남기겠다고 하면 false.
    bool                            RequestCloseBottom();
    QJsonObject                     WorkspaceDefaults() const { return workspaceDefaults_; }

    Q_INVOKABLE void                RefreshVolumeList() const;
    void                            NotifyDriveRemoved(const QString& Root);

    bool                            MoveCurrentTabTo(CmpPanel* Target);
    // 탭 관리(cmpPanelTabs.cpp). 순번은 지금 보이는 순서다.
    struct TabInfo
    {
        QString                     id_, title_, note_, place_;
        QIcon                       icon_;
        QJsonObject                 bookView_;
        int                         color_ = 0;
        hc::workspace::TabLockKind  lock_ = hc::workspace::TabLockKind::None;
        // tool_: 폴더가 아닌 화면(프로세스, 터미널, 태그 …), preview_: 빠른 보기, away_: 잠근 폴더를 떠나 있다.
        bool                        tool_ = false, preview_ = false, away_ = false;
    };
    TabInfo                         DescribeTab(int Index) const;
    // 이 탭에서 끝나지 않은 일. unsaved_: 저장하지 않은 문서나 고치던 값, lost_: 끊긴 연결, shell_: 실행 중인 셸.
    struct TabWork
    {
        bool                        unsaved_ = false, lost_ = false, shell_ = false;
    };
    TabWork                         DescribeWork(int Index) const;
    // 이 탭에 있는 저장하지 않은 내용을 하나씩. 버려도 되는지 이것으로 묻고, 답한 것을 버리는 곳까지 그대로 넘긴다.
    // Cover 면 탭을 덮은 화면의 것만. 덮은 화면만 닫을 때 쓴다.
    hc::ui::UnsavedItems            UnsavedOf(int Index, bool Cover = false) const;
    static hc::ui::UnsavedItems     UnsavedOf(const hc::workspace::TabState& Saved);
    static hc::ui::UnsavedItem      UnsavedOf(const hc::workspace::Draft& Item, const QString& Tab);
    // 문서 탭이 아닌 탭에 적어 둔 문서.
    hc::ui::UnsavedItems            KeptOf(int Index) const;
    // 오래 숨은 목록의 메모리와 폴더 감시를 놓는다. 위치 · 선택 · 보기 설정은 남아 Wake 가 그대로 다시 연다. 셸과 도구 화면,
    // 미리 보기 · 검색 · 평면 목록은 그대로 둔다. 놓은 탭의 수를 돌려준다.
    int                             Rest();
    void                            Wake();
    // 저장해 둔 상세 화면과 문서 세션. 한 번 꺼내면 비운다. 꺼내기 전까지는 다시 저장할 값에 남는다.
    QJsonObject                     SavedDetail(int Index) const;
    // 문서 탭이 아닌 탭에 저장하지 않은 문서가 적혀 있다. 아직 보지 않은 탭도 본다.
    bool                            KeepsDocument(int Index) const;
    void                            KeepDetail(int Index, const QJsonObject& Value);
    QJsonObject                     TakeDetail(int Index);
    QString                         TakeViewerSession(int Index);
    // 붙인 이름과, 이름을 비웠을 때 보이는 이름.
    std::pair<QString, QString>     DescribeName(int Index) const;
    void                            ActivateTab(int Index);
    // 탭 정보만으로 아는 이름 · 위치 · 그림. 끊긴 네트워크 위치에 묻지 않는다.
    static QString                  PlaceTitle(const hc::workspace::TabState& Tab);
    static QString                  PlaceText(const hc::workspace::TabState& Tab);
    static fm::style::Glyph         PlaceGlyph(const hc::workspace::TabState& Tab);
    static QIcon                    PlaceIcon(const hc::workspace::TabState& Tab, const QWidget* Widget);
    static QString                  ToolTitle(const hc::workspace::TabState& Tab);
    fm::ui::PanelTabStrip*          TabStrip() const { return tabs_; }
    int                             FindTab(const QString& Id) const;
    QStringList                     TabIds() const;
    // 최근에 본 순서. 지금 탭이 맨 앞이다.
    QStringList                     RecentTabs() const;
    // Ctrl+Tab 이 따르는 순서(설정).
    QStringList                     SwitchOrder() const;
    bool                            CanCloseTab(int Index) const;
    bool                            CloseTabAt(int Index) { return closeTabAt(Index); }
    // Ctrl+W 와 가운데 단추. 잠긴 탭은 닫지 않고 알린다(설정).
    void                            RequestCloseTab(int Index);
    void                            ClearLockNotice();
    // 잠긴 탭은 남긴다. 닫은 수를 돌려준다.
    int                             CloseTabs(const QStringList& Ids, const hc::ui::UnsavedItems* Confirmed = nullptr);
    // 같은 위치를 연 탭 가운데 닫을 것. 잠긴 탭, 지금 탭, 앞에 있는 탭 순으로 하나를 남긴다.
    QStringList                     DuplicatePlaces() const;
    // 새 탭 위치(설정)에 따른 순번.
    int                             NewTabIndex(int From) const;
    int                             InsertTab(hc::workspace::TabState Tab, int At, bool Show);
    void                            DuplicateTab(int Index);
    // 목록의 폴더나 탭의 상위 폴더를 새 탭으로 열 때 쓸 정보. 열 수 없는 항목이면 비어 있다.
    std::optional<hc::workspace::TabState> FolderTab(const QModelIndex& SrcIndex) const;
    // 선택을 읽지 않는 가벼운 확인. 메뉴와 명령의 사용 가능 상태에 쓴다.
    bool                            IsFolder(const QModelIndex& SrcIndex) const;
    static bool                     SupportsDocument( const QString& Name );
    static bool                     ConfirmDocuments( const QList<QPair<CmpPanel*, QStringList>>& Groups, hc::ui::UnsavedItems& Approved, bool Panel = false );
    static void                     DiscardDocuments( QMainWindow* Window, CWorkspacePage* Workspace, const hc::ui::UnsavedItems& Approved );
    // 아직 열지 않은 워크스페이스에서 없앤 탭의 보관한 문서를 정리한다. Approved 에 없으면 뷰어가 확인한 뒤 그 워크스페이스에 되돌린다.
    static void                     DiscardSaved( QMainUI* Main, const QString& Workspace, const QList<hc::workspace::TabState>& Tabs, const hc::ui::UnsavedItems& Approved );
    // 들어갔거나 고친 빠른 보기는 뷰어가 답해야 고친 것이 남았는지 안다. 화면과 배치는 그대로 둔 채 Until 까지 기다리며, 뷰어는 그 내용이
    // Approved 에 있거나 고친 것이 없을 때만 문서를 닫는다. 닫지 못하면 상태 줄에 알리고 그 글을 돌려준다. 화면은 부른 쪽이 닫는다.
    static QString                  SettleQuick( CQuickView* View, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until = QDeadlineTimer( 5000 ) );
    // 그 답을 기다리는 중이다. 그동안 패널과 워크스페이스를 만들거나 없애지 않고, 끝내지도 않는다.
    static bool                     Settling() { return settling_ > 0; }
    static bool                     ShowExistingDocument( QWidget* Window, const hc::workspace::TabState& Tab );
    // 닫은 탭으로 남길 때 문서의 세션을 뺀다. 버렸거나 문서 탭으로 돌아온 것이라, 남기면 다시 연 탭이 없어진 세션을 찾는다.
    static void                     ForgetDocument( hc::workspace::TabState& Tab );
    bool                            CanOpenDocument( QModelIndex Index ) const;
    bool                            OpenDocument( QModelIndex Index );
    CDocumentPage*                  Document( int Index = -1 ) const;
    std::optional<hc::storage::Locator> ParentPlace(int Index) const;
    std::optional<hc::workspace::TabState> ParentTab(int Index) const;
    // 이미 같은 폴더를 연 탭이 있으면(설정) 그 탭으로 간다.
    int                             OpenFolderTab(const hc::workspace::TabState& Tab, int From);
    int                             FindPlace(const hc::storage::Locator& Place) const;
    void                            RenameTab(int Index, const QString& Name, int Color);
    void                            SetTabColor(int Index, int Color);
    void                            SetTabLock(int Index, hc::workspace::TabLockKind Kind);
    // 이동 허용 탭: 잠근 폴더로 돌아가거나, 지금 폴더로 다시 잠근다.
    void                            ReturnToLock(int Index);
    void                            RelockHere(int Index);
    // 배치 축소에도 쓰는 한 탭 이동. 출발 패널은 호출자가 정리한다. At 이 음수면 끝에 놓는다.
    bool                            MoveTabTo(CmpPanel* Target, int Index, int At = -1);
    bool                            CopyTabTo(CmpPanel* Target, int Index, int At = -1);
    void                            SetTabEmphasis(int Index, fm::style::TabEmphasis Emphasis);
    // 끌어 온 파일을 이 탭의 폴더가 받는다. 폴더가 아닌 탭이면 false.
    bool                            TabFileDrag(QEvent* Event, int Index, QWidget* At);
    GitPanel*                       Git() const { return git_; }
    // 새 탭을 앞에 연다. 탭이 가득 차 만들지 못했으면 false.
    bool                            AddTab(bool Navigate = true);
    // 새 탭에 열 것이 있을 때 쓴다. 만들지 못하면 상태 줄에 알리고 false. 그대로 이어 가면 보던 탭이 바뀐다.
    bool                            AddTabOrTell(bool Navigate = true);
    hc::workspace::PaneState        CaptureWorkspace(int OnlyTab = -1) const;
    void                            RestoreWorkspace(const hc::workspace::PaneState& Pane, const QJsonObject& Defaults = {});
    QString                         CurrentPath() const;
    QString                         CommandLinePath(hc::storage::Locator* Location = nullptr) const;
    // 이 탭에서 새 폴더 탭을 연다. 새 탭 · 탭 복제 · 패널 나누기가 함께 쓴다. 문서 탭은 그 문서가 있는 폴더가 되고,
    // 열어 둔 문서와 도구의 상태는 원래 탭의 것이므로 넘기지 않는다.
    hc::workspace::TabState         CopyAsFolder(int Index) const;
    // 보고 있는 위치를 사람이 읽는 이름으로 돌려준다. 터미널 탭이면 셸의 폴더다.
    QString                         PlaceText() const;
    // 다른 패널에서 복사할 때 받는 목록. 없으면 nullptr 이고, 부르는 쪽이 폴더를 묻는다.
    CFSModel*                       TargetModel() const;
    // 그 목록의 위치. 없으면 비어 있다.
    QString                         TargetText() const;
    // 창 제목에 쓰는 이름은 탭 글자와 같다. 원격 위치와 터미널은 어느 컴퓨터인지 알 수 있게 위치를 모두 적는다.
    QString                         TitleText() const;
    QString                         SearchScopePath() const;
    // The status line shows a job of this panel. Owner is the job; only it can take the line back (Line == nullptr).
    void                            ShowJobProgress(const QString& Owner, const hc::jobs::JobProgressLine* Line, std::function<void()> Stop = {});
    QString                         Search() const;
    QString                         SearchMatch() const;
    void                            SetSearch(const QString& Query, const QString& Match = {});
    void StartEverythingSearch(const QString& Query, const QString& Match, int Interval);
    void StopEverythingSearch(bool Restore = true);
    void StopEverythingSearchForModel(CFsModelT* Model);
    // 평면 보기(Ctrl+B): 현재 폴더 아래 항목을 한 목록에 모은다. Folders가 있으면 그 폴더들만 열거한다.
    // 시작 전 탭 상태(위치 · 선택 · 스크롤 · 그룹 펼침)는 Everything 검색과 같은 경로로 보관 · 복원한다.
    void StartFlatView(const QStringList& Folders = {});
    void StopFlatView(bool Restore = true);
    // 선택한 폴더가 있으면 그 폴더들만, 없으면 현재 폴더 전체.
    void ToggleFlatView();
    bool CanStartFlatView();
    bool IsFlatView();
    // 열거 중이면 열거만 멈추고 그때까지의 결과를 남긴다(Esc).
    bool StopFlatEnumeration();
    // 평면 보기 중인 탭에 평면 폴더 세트를 고른다(패널 메뉴). 그 평면 보기가 끝날 때까지 유지한다.
    void ChooseFlatProfile(const QUuid& Id);
    // 평면 보기 옵션. 평면 중이면 같은 기준 폴더를 다시 열거하고, 아니면 다음 평면 보기에 쓴다.
    void SetFlatOptions(hc::flat::Items Items, int MaxDepth, bool FollowReparse);
    void ShowFlatSkipped();
    // 설정 저장 후 평면 보기 중인 탭에 평면 폴더 세트를 다시 적용한다.
    void RefreshFlatProfiles();
private:
    void stopEverythingSearch(int Index, bool Restore);
    void syncFlatChrome();
    void populateFlatMenu(QMenu* Menu);
    void applyFlatProfile(const TySpTabState& State, const QString& Base, const QUuid& Chosen = {});
    QString flatStatusText(const CFSModel* Model) const;
public:
    void OpenSearchLocation();
    // Folder로 이동해 선택 키 Key 항목에 커서를 둔다. 이미 그 폴더면 커서만 옮긴다.
    void RevealItem( const QString& Folder, const QString& Key );
    void                            NavigateHistory(int Offset);
    bool                            CanNavigateHistory(int Offset) const;
    void                            PrevTab();
    void                            NextTab();
    void                            CloseTab();
    int                             TabCount() const { return int(vecTabStates.size()); }
    int                             CurrentTabIndex() const;
    void                            SetFocusView( int TabIndex );
    CViewT*                         GetFocusView( int TabIndex ) const;

    void                            OpenQuickView( int TabIndex, const QString& FilePath );
    // Ask 가 아니면 이미 답을 받은 화면이다(SettleQuick).
    bool                            CloseQuickView( int TabIndex, bool Ask = true );
    // 패널이나 배치와 함께 닫을 때 쓴다. 들어갔더라도 고친 것이 없는 문서는 묻지 않는다.
    bool                            CloseCover( int TabIndex );
    // 다른 패널의 시스템 보기를 따라가는 상세 보기를 빠른 보기 자리에 연다.
    void                            OpenDetailView( int TabIndex, CSystemView* Source );
    CRegistryDetailView*            OpenRegistryDetailView(int TabIndex, CRegistryView* Source);

    // 현재 탭을 프로세스(0)·서비스(1) 보기로 덮는다. 이미 같은 보기면 그대로 돌려준다.
    CSystemView*                    ShowSystemView( int Kind );
    bool                            HideSystemView( int TabIndex = -1, bool Ask = true );
    hc::tag::TagView*               ShowTagView();
    hc::tag::TagView*               TagEditor(int TabIndex=-1) const;
    CFSModel*                       TagSource() const;
    bool                            OwnsTagModel(const CFSModel* Model) const;
    hc::tag::TagDetailView*         OpenTagDetailView(int Index,hc::tag::TagView* Source);
    hc::tag::TagDetailView*         TagDetail(int Index=-1) const;
    void                            ToggleTagDetail(hc::tag::TagView* Source,bool On);
    // 새 탭에 Page 만 보인다. 탭을 만들 수 없으면 -1. 소유권은 탭이 가진다.
    int                             OpenToolTab(CViewT* Page, const QString& Title);
    int                             ToolTab(const CViewT* Page) const;
    // 숨은 패널의 단추 위로 끌어 온 파일을 이 패널의 파일 목록이 받는다.
    void                            FileDragEvent(QEvent* Event, QWidget* At);
    // 단독 모드의 상세 칸. 목록에 딸린 칸이라 탭 줄과 위치 줄을 두지 않는다.
    void                            SetDetailPane(bool On);
    // 전체 화면에서는 보이는 화면 말고 탭 줄, 위치 줄, 상태 줄을 모두 접는다.
    void                            SetBare(bool On);
    // 창에 이 패널의 화면만 보인다. 키 입력이 덮인 목록에 있어도 탭은 활성으로 그린다.
    void                            SetAlone(bool On);
    // 단독 모드에서 숨은 동안 폴더 변경 확인을 쉰다. 다시 보이면 그 사이의 변화를 반영한다.
    void                            SetPaused(bool On);
    // 단독 모드의 넓은 목록( 확장자 · 만든 날짜 · 속성 열을 더 보인다 ).
    void                            SetWideColumns(bool On);
    void                            ShowTab(int TabIndex) { ui.tabWidget->setCurrentIndex(TabIndex); }
    // 저장한 작업공간을 되돌리는 중이다. 이때 나타나는 화면은 사용자가 연 것이 아니다.
    bool                            IsRestoring() const { return restoringSystem_ || restoringTabs_; }
    void                            UpdateStatus() { processPanelStatusText(); }
    // 휴지통: 탭이 보고 있는 곳, 경로 줄 아래의 결과 안내( 같은 탭의 같은 폴더에 있는 동안만 남는다 ).
    hc::recycle::PanelView          RecycleView(int TabIndex = -1) const;
    void                            ShowRecycleNotice(hc::ui::RecycleNotice Notice);
    void                            ClearRecycleNotice();
    bool                            IsToolTab(int TabIndex = -1) const;
    // 서버나 다른 PC의 셸 탭. At 폴더에서 시작한다. 원격 위치가 아니거나 탭을 만들 수 없으면 nullptr.
    CTerminalPage*                  OpenTerminal(const hc::storage::Locator& At);
    CTerminalPage*                  Terminal(int TabIndex = -1) const;
    // Key 연결의 셸 탭. 살아 있는 셸이 먼저다. Key가 비면 아무 연결이나 찾는다.
    CTerminalPage*                  FindTerminal(const QString& Key) const;
    // 파일 시스템 플러그인 위치의 명령 줄과 속성 창(cmpPanelPlugin.cpp). 플러그인 위치가 아니면 false.
    bool                            RunInPlugin(const QString& Command);
    void                            DescribePluginCommandLine(fm::ui::CommandLine* Line) const;
    bool                            ShowPluginProperties(CFSModel* Model, const QModelIndex& Index);
    static void                     ApplyPluginConsent();
    // 저장하지 않은 내용이 있으면 묻는다. 취소하면 false.
    bool                            CloseToolTab(const CViewT* Page);
    // 화면만 보이는 탭이 앞에 있으면 옆 파일 탭으로 옮긴다. 파일 보기를 덮거나 옮기는 명령이 먼저 부른다.
    int                             UseFileTab();
    // 이 패널에서 마지막에 쓴 폴더의 목록. 도구 화면이나 미리 보기가 덮고 있어도 찾는다. 읽어 둔 것이 없으면 nullptr.
    CFSModel*                       FolderModel() const;
    // 목록과 상태 줄 사이에 두는 화면. 같은 자리에 하나만 있다. 빼면 소유권을 돌려준다(부모 없음).
    void                            SetBottomPane(QWidget* Pane);
    QWidget*                        BottomPane() const { return bottomPane_; }
    // 상태 줄 오른쪽에 덧붙는 글.
    void                            SetPaneStatus(const QString& Text);
    CSystemView*                    SystemView( int TabIndex = -1 ) const;
    CRegistryView*                  RegistryView( int TabIndex = -1 ) const;
    CRegistryView*                  ShowRegistryView();
    CEnvironmentView*               EnvironmentView(int TabIndex = -1) const;
    CEnvironmentView*               ShowEnvironmentView();
    CEnvironmentDetailView*         OpenEnvironmentDetailView(int TabIndex, CEnvironmentView* Source);
    bool                            HasSystemToolView( int TabIndex = -1 ) const;
    int                             FindSystemTab( int Kind ) const;
    // 위치 메뉴(드라이브·시스템 보기)를 드라이브 단추 아래에 연다.
    void                            ShowLocationMenu();
    // 파일이 있는 폴더로 이동해 그 파일에 커서를 둔다. 시스템 보기는 걷는다.
    void                            RevealFile( const QString& Path );
    // 'PC 추가' 창을 연다. 등록하면 그 PC로 이동한다.
    void                            AddPeerComputer();

    void                            RefreshSource( int TabIndex );
    void                            SelectRowOnCurrentTab( const QModelIndex& SrcIndex, bool IsMoveDown );
    void                            ReturnOnCurrentTab( const QModelIndex& SrcIndex );
    void                            ExternalEditorMenu( const QModelIndex& SrcIndex );
    void                            ChangeVolume( const QString& Drive );
    void                            ChangeCurrentPath( const QString& Path, const QString& Parameter );
public slots:
    void ShowRuleTargets(QStringList Targets);

    void                            OnColorSchemeChanged( const TyColorScheme& ColorScheme );
    void                            OnChangedDirectory( const QString& CurrentPath );

    void                            changeVolumeIndex( int index, const QString& Path = "" );
    void                            on_tabWidget_currentChanged( int Index );

signals:
    void                            sig_NotifyPanelActivated();
    void                            sigViewSettingsChanged();
    void                            sigDeferredWorkspaceSave();
    void                            sigNavigationStateChanged();
    // 다른 화면에서 고른 파일을 이 패널에 보였다. 단독 모드에서 숨어 있었으면 앞으로 나온다.
    void                            sigFileRevealed();
    void                            sigRegistryCommandRequested(const QString& Command);
    void                            sigRecycleCommandRequested(const QString& Command);
    void                            sigTagDetailRequested(hc::tag::TagView* Source,bool On);
    void                            sigEnvironmentCommandRequested(const QString& Command);
    void                            sig_NotifyCurrentDirectory( const QString& CurrentPath );
    void                            sigTerminalRequested(const QString& Path);
    void                            sigTerminalFolderRequested(const QString& Path);
    void                            sigTerminalToggle();
    void                            sigTerminalChanged();
    // 탭 이름이 바뀌었을 수 있다. 표본마다 오므로 받는 쪽은 가벼워야 한다.
    void                            sigTitleChanged();
    // 보이는 화면이 바뀌었다(탭 전환, 미리 보기·상세·도구 열고 닫기). 같은 화면이어도 여러 번 올 수 있다.
    void                            sigContentChanged();
    // 파일 탭을 닫았다. 닫기 직전의 모습과 순번.
    void                            sigTabClosed(const hc::workspace::TabState& Tab, int Index);
    // 탭의 수 · 순서 · 이름 · 색 · 잠금이 바뀌었을 수 있다.
    void                            sigTabsChanged();

private:
    friend class QMainUI;
    QString                         id_, columnKey_, name_;
    bool                            temporary_ = false;
    void                            setActivePanel(bool Active);
    void                            updateActiveAppearance();

    bool                            eventFilter( QObject* Object, QEvent* Event ) override;
    void                            resizeEvent( QResizeEvent* event ) override;

    void                            initializeUIs();
    void                            initializeRecycle();
    void                            syncRecycle();
    void                            applyRecycleTitles();
    void                            applyChromeMetrics();
    QTimer refreshChromeTimer_;
    void                            syncPanelChrome();
    bool                            closeTabAt(int Index, const hc::ui::UnsavedItems* Confirmed = nullptr);
    // 탭 이름 · 잠금(cmpPanelTabs.cpp).
    hc::storage::Locator            placeOf(const TySpTabState& State) const;
    bool                            awayFromLock(const TySpTabState& State) const;
    hc::workspace::TabState         lockedState(const TySpTabState& State) const;
    // 이 탭의 방문 기록만 이어받은 새 탭. 이름 · 색 · 잠금 · 선택 · 보기 방식은 비운다.
    hc::workspace::TabState         freshTab(int Index) const;
    // 잠근 폴더를 떠나기 직전에 부른다. 선택과 커서까지 기억한다.
    void                            keepLocked(const TySpTabState& State);
    // 폴더 고정 탭이 다른 폴더에 도착했다. 잠근 탭은 그 자리에 남기고, 도착한 목록은 새 탭이 된다.
    void                            splitLockedTab(const TySpTabState& State);
    // 보이지 않게 된 이동 허용 탭을 잠근 폴더로 되돌린다. 목록은 다시 볼 때 읽는다.
    void                            rewindLocked(int Index);
    QString                         tabCaption(int Index, QString* Note = nullptr) const;
    // 상세 화면에서 고치고 저장하지 않은 값의 이름. 고친 것이 없으면 nullopt, 이름을 모르면 빈 글자다.
    std::optional<QString>          draftTitle(int Index) const;
    // 고치기 시작하거나 그만두면 탭 이름과 상태 줄을 맞춘다.
    template <class T> static void  followDraft(T* Detail);
    QString                         tabTip(int Index) const;
    fm::style::Glyph                tabGlyph(int Index) const;
    // 시스템 도구 탭의 메뉴 그림 이름. 다른 탭이면 비어 있다.
    QString                         toolIcon(int Index) const;
    void                            moveTab(int From, int To);
    void                            renumberTabs();
    void                            stepTab(int Delta);
    int                             tabAfterClose(int Closed) const;
    void                            markRecent(const QString& Id);
    void                            showLockNotice(int Index);
    QStringList                     recent_;
    QPointer<QWidget>               lockNotice_;
    int                             fileTabCount() const;
    hc::workspace::PaneState        captureTabs(int OnlyTab, bool Tools) const;
    void                            navigateHistoryIndex(int Index);
    void                            restoreTab(int Index);
    void                            bindTabViews(const TySpTabState& State);
    void                            bindSystemView(CViewT* Page);
    void                            bindTagView(const TySpTabState& State);
    void                            materializeTab(int Index);
    QJsonObject                     workspaceDefaults_;
    void                            updateWorkspaceStatus();
    void                            placeError(fm::ui::ErrorPanel* Panel, bool Page);
    // 원격 위치의 상태 표시(cmpPanelRemote.cpp).
    void                            initializeRemote();
    hc::remote::panel::State         remoteState(int Index) const;
    void                            remoteFailure(CFSModel* Model, const QString& Target, const QString& Code);
    void                            remoteChanged(const QString& Key);
    void                            resumeRemote(int Index);
    void                            activateRemote(int Index);
    bool                            showRemoteStatus();
    void                            remoteAction(const QString& Id);
    void                            disconnectRemote(const QString& Key);
    void                            syncRemoteTab(int Index);
    void                            syncRemoteHeader();
    bool                            remoteStatusText();
    // 다른 PC의 드라이브와 상태 줄(cmpPanelPeer.cpp).
    void                            addPeerLocations(QMenu* Menu);
    void                            fillPeerDrives(QMenu* Menu, QAction* End, const QString& Id, const QString& Name);
    bool                            syncPeerDrive(const hc::storage::Locator& Where);
    bool                            openRemoteFile(const QModelIndex& Index);
    QString                         peerStatusText(const hc::storage::Locator& Where) const;
    void                            setRemoteVolume(const QString& Text);
    QObject*                        remoteVolume_ = nullptr;
    QLabel*                         remoteDot_ = nullptr;
    fm::ui::StatusBand*              remoteBand_ = nullptr;
    fm::ui::ErrorPanel*              remoteError_ = nullptr;
    // 터미널 탭의 머리 줄과 상태 줄(cmpPanelTerminal.cpp).
    void                            initializeTerminal();
    bool                            syncTerminal();
    bool                            syncDocument();
    bool                            closeDocument( int Index );
    bool                            isDocument( int Index ) const;
    // 닫은 문서 탭이 있던 곳. 닫지 못하면 이곳으로 돌아간다.
    struct Place
    {
        QString                     workspace_;
        QPointer<CmpPanel>          panel_;
    };
    void                            retireDocument( int Index, const hc::ui::UnsavedItems& Approved );
    // Answer: 버려도 된다고 답한 내용. 없으면 고친 것이 없을 때만 닫는다.
    static void                     retireViewer( QMainUI* Main, const Place& From, hc::document::DocumentTab* Tab, const std::optional<hc::ui::UnsavedItem>& Answer );
    static void                     retireSaved( QMainUI* Main, const Place& From, const hc::workspace::TabState& Saved, const hc::ui::UnsavedItems& Approved );
    static void                     returnDocument( QMainUI* Main, const Place& From, hc::document::DocumentTab* Tab );
    static inline int               settling_ = 0;
    void                            mergeSavedDocument( CDocumentPage* Page );
    hc::document::DocumentTabs*     bookDocuments();
    void                            bindDocument( CDocumentPage* Page );
    void                            prepareDocument( const TySpTabState& State );
    void                            restoreDocument( int Index );
    // 이 패널이 셸 탭에서 받는 신호를 잇는다. 탭이 다른 패널로 가면 받는 쪽이 다시 부르고, 옛 패널과의 연결은 여기서 끊는다.
    void                            bindTerminal(CTerminalPage* Page);
    // 저장한 셸 탭을 받는다. 처음 볼 때까지는 이름만 보인다.
    void                            prepareTerminal(const TySpTabState& State);
    void                            restoreTerminal(int Index);
    // 화면만 보이는 탭뿐인 패널에 폴더 탭을 하나 더한다. 셸이 있던 폴더, 없으면 홈이다.
    void                            addFolderTab(bool Show);
    // 문서 탭의 파일이 있는 폴더. 찾지 못하면 빈 글이고 Location 은 그대로다.
    QString                         documentFolder(int Index, hc::storage::Locator* Location) const;
    QPushButton*                    terminalOpen_ = nullptr;
    QPushButton*                    terminalFolder_ = nullptr;
    QPushButton*                    terminalNew_ = nullptr;
    // 파일 시스템 플러그인(WFX) 위치의 머리 줄과 동작(cmpPanelPlugin.cpp).
    void                            initializePlugin();
    std::shared_ptr<hc::wfx::Mount> pluginMount(QString* Path = nullptr) const;
    void                            pluginMessage(const QString& Text);
    void                            pluginChanged(const QString& Key);
    void                            askPluginBackground(const hc::wfx::Mount& At);
    void                            syncPluginHeader();
    void                            syncPluginLocation();
    bool                            setPluginTabText(int Index, const QString& Path);
    bool                            openPluginEntry(CFSModel* Model, const QModelIndex& Index);
    void                            openPluginLocal(const std::shared_ptr<hc::wfx::Mount>& At, const QString& Path);
    void                            followPluginTarget(CFSModel* Model, const std::shared_ptr<hc::wfx::Mount>& At, const QString& Target, const QString& Name);
    void                            disconnectPlugin();
    void                            leavePlugin(const hc::wfx::Mount& At, const QString& Name);
    void                            showPluginEvents();
    QLabel*                         pluginDot_ = nullptr;
    QPushButton*                    pluginEvents_ = nullptr;
    QPushButton*                    pluginDisconnect_ = nullptr;
    void                            workspaceErrorAction(const QString& Id);
    // 이동 실패를 탭이 어떻게 보이는가(Carbon 시안 er-01..04): 빈 상태(page_) · 알림 띠(inline_), 대체 목록(이미 실패 위치),
    // 실패한 경로 · 탭 제목 · 이전 위치(모델이 머문 곳). 표시만 정하고 모델 · 이동은 건드리지 않는다.
    struct NavigationFailureView { bool page_ = false, inline_ = false, fallback_ = false; QString path_, title_, previous_; };
    NavigationFailureView           navigationFailure(int Index);
    void                            applyFailureChrome();
    bool                            failureChromeShown_ = false;
    void                            updateNavigationProgress();

    // 탭 페이지 위젯을 바꾼다(제목·도움말 유지, 현재 탭 유지).
    void                            replacePage( int Index, QWidget* Page );
    void                            applySystemTitle( int Index );
    void                            restoreFileTitle( int Index );
    QString                         pendingSystemKind( int Index ) const;
    void                            applyPendingTitle( int Index );
    void                            restoreSystemView( int Index );
    void                            finishReveal( const TySpTabState& State );
    int                             retrieveCurrentIndex() const;
    TySpTabState                    retrieveFocusState();
    CViewT*                         retrieveFocusView() const;

    // 현재 마우스 커서의 전역 위치( GetCursorPos 를 통해 획득 ) 와 모델 색인을 통해
    // 실제 메뉴를 표시할 위치를 계산하여 전역 위치값으로 반환한다. 
    QPoint                          retrieveMenuPoint( const QPoint& GlobalCursor, QModelIndex SrcIndex );
    QVector< QModelIndex >          makeSrcModel( const TySpTabState& SrcState );

    Q_INVOKABLE void                processVolumeStatusText( const nsHC::TySpFileSystem& SpFileSystem );
    Q_INVOKABLE void                processPanelStatusText();

    Ui::cmpPanel                    ui;

    // 벡터의 색인은 tabWidget 의 색인과 동기화 되어야 한다. 
    QVector< TySpTabState >         vecTabStates;
    bool                            workspaceRestored_ = false;
    fm::ui::PanelTabStrip*           tabs_ = nullptr;
    hc::ui::PanelPathBar*            path_ = nullptr;
    QWidget*                        pathRow_ = nullptr;
    hc::ui::RecycleBar*             recycleBar_ = nullptr;
    hc::ui::RecyclePage*            recyclePage_ = nullptr;
    QString                         recycleResultKey_;
    fm::ui::ProgressBar*             navigationProgress_ = nullptr;
    fm::ui::DriveButton*             drive_ = nullptr;
    fm::ui::SegmentedControl*        viewMode_ = nullptr;
    fm::ui::PanelStatusBar*          status_ = nullptr;
    QWidget*                        jobRow_ = nullptr;
    QPointer<QWidget>               bottomPane_;
    QString                         paneStatus_;
    QString                         jobRowOwner_;
    std::function<void()>           jobRowStop_;
    QPushButton*                    historyButton_ = nullptr;
    // 평면 보기 토글(목록 모드 옆)과 경로 옆 상태 칩(누르면 평면 보기 종료).
    QToolButton*                    flatChip_ = nullptr;
    // 패널별 평면 보기 옵션(저장하지 않는다).
    hc::flat::Items flatItems_ = hc::flat::Items::Files;
    int flatMaxDepth_ = std::numeric_limits<int>::max();
    bool flatFollowReparse_ = false;
    quint64                         capacityGeneration_ = 0;
    QLineEdit*                      search_ = nullptr;
    // 이동 오류 화면(Carbon 시안 er-01..04): 폴더 오류는 목록 자리를 덮는 빈 상태(Page), 파일로 연 압축 · 컨테이너 오류는
    // 목록 위 알림 띠(Inline). 같은 패널 하나를 옮겨 쓰고, 단추는 한 번 만들어 상황마다 보이기 · 순서만 바꾼다(포인터 유지).
    fm::ui::ErrorPanel*             workspaceError_ = nullptr;
    QPushButton*                    retry_ = nullptr;
    QComboBox*                      history_ = nullptr;
    QLabel*                        activeIndicator_ = nullptr;
    bool                           activePanel_ = false;
    bool                           darkTheme_ = false;
    // 위치 메뉴의 드라이브 여유 / 전체 용량(루트별 마지막 값). 메뉴를 열 때 먼저 보이고 백그라운드로 다시 잰다.
    QHash<QString, QString>        capacityText_;
    // 위치 메뉴의 휴지통 묶음. 세는 동안은 지난번 값을 보인다.
    void addRecycleLocations(QMenu* Menu);
    QHash<QString, QString>        recycleText_;
    bool                           restoringTabs_ = false;
    bool                           detailPane_ = false, bare_ = false, alone_ = false, paused_ = false, wideColumns_ = false;
    void                           syncStatusRow();
    bool                           restoringSystem_ = false;   // 작업공간 복원 중에는 패널 활성화를 바꾸지 않는다
};

//class CmpPanel : public QWidget
//{
//    Q_OBJECT
//
//public:
//    CmpPanel( QWidget* parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );
//
//    Q_INVOKABLE void                    Initialize();
//
//    //Qtitan::GridBandedTableView*        GetFocusView() const;
//
//
//    //void                                FileCopyToOtherPanel( CmpPanel* Dst );
//    //void                                FileNormalization( const QModelIndex& SrcIndex );
//    //void                                FileSetAttrib( const QModelIndex& SrcIndex );
//    //Q_INVOKABLE void                    RenameFileName( const QModelIndex& SrcIndex );
//
//    //void                                ViewOnLister( const QModelIndex& SrcIndex );
//
//    //int                                 InitializeGrid();
//
//public slots:
////
////    void                                on_btnGridStyle_clicked( bool checked = false );
//private:
//
//    void                                initializeVolumeList();
//    Qtitan::GridBandedTableView*        initializeGrid( Qtitan::Grid* Grid );
//
////
//
//    Ui::cmpPanel                        ui;
//};
