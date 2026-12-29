#pragma once

#include <QtWidgets>
#include <QCache>
#include <QtitanDef.h>
#include <array>
#include <functional>
#include <stop_token>
#include <fmfilelist/RecordPainting.h>
#include "filePanelSettings.hpp"
#include "UniqueLibs/previewDocumentKey.hpp"
#include "commonLibs/columns/columnGrouping.hpp"
#include "commonLibs/columns/flatProfile.hpp"

#include "cmnTypeDefs.hpp"
#include "Modules/mdlFileSystem.hpp"

// Panel 에 표시되는 뷰 형태의 기초 클래스
// 또는 Lister 에 표시되는 WLX 등을 호스트한다.

namespace Qtitan { class GridViewBase; }

class CFsModelT;
class CFSModel;
struct ColumnView;
class QtitanColumnAdapter;
class QtViewerHost;
class QtViewerSurface;
namespace hc::video { class VideoPlayerWidget; class IVideoSession; }
class ThumbnailModel;
namespace fm::filelist { class ThumbnailView; }
namespace hc::audio { class AudioSession; }
namespace hc::storage { struct EntrySnapshot; class IContentSource; class IWritableStorage; }
namespace hc::document { struct DocumentHandlerCatalog; }
// Detached: the change goes on as a job. A second call with the final result follows.
namespace hc::ui { enum class InlineRenameResult { Completed, Cancelled, Failed, Detached }; }

class CViewT : public QWidget
{
    Q_OBJECT
public:
    enum TyEnViewMode { VM_NONE, VM_GRID, VM_QUICK, VM_LISTER, VM_SYSTEM, VM_DETAIL, VM_TERMINAL };
    CViewT( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );

    TyEnViewMode                    GetViewMode() const { return viewMode_; }
    virtual void                    ApplyColorScheme( const TyColorScheme& ColorScheme );
    virtual bool                    IsEditing() const { return false; };
    virtual void                    AdjustSizeToContents() const {};
    virtual void                    EnsureKeyboardFocusOnView() const {};
    virtual void                    CloseView() {};

signals:
    void                            sig_NotifyViewActivated();

protected:
    // Navigation: 옆 목록을 고르는 트리. 고른 줄이 지금 위치이므로 포커스가 떠나도 같은 색을 지킨다.
    void                            useFileRowFocus(Qtitan::GridViewBase* View, int UnsupportedCellRole = 0, bool Navigation = false);
    // 상세 칸의 바탕. 목록과 같은 바탕이라야 옆 목록에 딸린 칸으로 보인다.
    void                            useListBackground();
    // 시스템 도구와 태그 목록의 줄 높이를 파일 목록과 같은 '행 밀도' 설정에 맞춘다.
    static void                     fitListRows(Qtitan::GridViewBase* View);
    bool                            eventFilter( QObject* watched, QEvent* Event ) override;

    TyEnViewMode                    viewMode_ = VM_NONE;
};

namespace Qtitan
{
    class Grid;
    class GridViewBase;
    class GridSelection;
    class GridRecordPainter;
    class GridBandedTableView;
    class ContextMenuEventArgs;
    class CellClickEventArgs;
    class RowClickEventArgs;
    class EditorEventArgs;
} // Qtitan

class CGridView : public CViewT
{
    Q_OBJECT
public:
    CGridView( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );
    ~CGridView() override;
    bool SetListMode(const QString& Mode);
    void SetEverythingPresentation(bool Enabled);
    bool EverythingPresentation() const { return everythingPresentation_; }
    // 평면 보기: 이름 앞에 상대 경로를 그린다. 목록 모드 · 썸네일은 사용자 설정을 유지한다.
    void SetFlatPresentation(bool Enabled);
    bool FlatPresentation() const { return flatPresentation_; }
    // 이름 앞 상대 경로(시안 D). 다른 평면 세트(경로 열 · 둘째 줄 · 그룹)에서는 그리지 않는다.
    bool FlatPrefixVisible() const { return flatPresentation_ && flatPrefix_; }
    bool FlatPrefixDim() const { return flatPrefixDim_; }
    // 평면 트리(시안 E): 이름 칸 들여쓰기 한 단계의 폭.
    static constexpr int FlatTreeStep = 16;
    bool FlatTreeVisible() const { return flatPresentation_ && flatTree_; }
    bool FlatTreeLines() const { return flatTreeLines_; }
    QString ListMode() const;
    void MoveQuickFindCursor(const QString& Query, const QString& Match, int Direction = 0);
    void CancelQuickFind();
    QString ListModeOverride() const { return listModeOverride_.isEmpty() ? "inherit" : listModeOverride_; }
    int OtherColumnPx() const { return otherColumnPx_; }
    const QString& OtherColumnFamily() const { return otherColumnFamily_; }
    const fm::filelist::ListAppearance& ListAppearance() const { return listAppearance_; }
    const fm::filelist::detail::RecordGeometry& RecordGeometry() const { return recordGeometry_; }
    const fm::style::ThemeColors& RecordColors() const { return recordColors_; }
    // 레코드 블록 높이에 맞춘 아이콘 크기(논리 px)와 2줄 보기의 글자 들여쓰기.
    int ListIconSize() const;
    int TwoLineTextIndent() const;
    bool IsPanelActive() const { return panelActive_; }
    QModelIndexList VisibleSourceRows(int Overscan = 0) const;
    // Source rows below the viewport, up to Screens screen heights, in view order.
    QModelIndexList AheadSourceRows(int Screens) const;
    void RecordStartupPaint(const QModelIndex& Index,int Part);
    void StartupPaintCompleted();
    bool IsTwoLine() const;
    bool IsThumbnailMode() const;
    // 제목표시줄 미리 듣기가 재생 중일 때 재생 행의 막대를 움직인다.
    void SetNowPlayingAnimated(bool On);
    bool NowPlayingAnimating() const;
    QPoint ListContentTopLeft() const;
    void SetRuleTargets(const QString& Root,const QStringList& Paths);
    int RuleSpace(int Row) const { const auto I=ruleGaps_.constFind(Row); return I==ruleGaps_.cend()?0:I->height_; }
    bool HasRuleTargets() const { return !ruleGaps_.isEmpty(); }
    using RenameCompletion = std::function<void(hc::ui::InlineRenameResult)>;
    using RenameHandler = std::function<void(const QModelIndex&, const QString&, RenameCompletion)>;
    bool BeginRename(const QModelIndex& Index, bool SelectExtension, RenameHandler Handler);
    void CancelRename();
    void SyncThumbnailCursor();
    void ClearThumbnailCache();
    ThumbnailModel* Thumbnails() const;


    void                            SetModel( CFsModelT* Source, QAbstractProxyModel* Proxy, ColumnView* Columns );
    void                            ApplyColorScheme( const TyColorScheme& ColorScheme ) override;
    void                            ApplyDisplaySettings();
    void                            SetPanelActive(bool Active);
    bool                            IsEditing() const override;
    void                            AdjustSizeToContents() const override;
    void                            EnsureKeyboardFocusOnView() const override;

    nsHC::TySpFileSource            SelectRowOnCurrentTab( const QModelIndex& SrcIndex, bool IsMoveDown, bool& IsSelected );
    // 목록 문맥 메뉴(설계 261110 6절 · 9절). Shell이면 탐색기 메뉴, 아니면 HC 문맥 메뉴를 연다.
    // 마우스로 선택 밖의 행을 열면 선택을 그 행으로 바꾼다(이전 선택은 hc.selection.restore).
    enum class MenuOrigin { Mouse, Keyboard };
    bool ShowContextMenu(const QModelIndex& Index, MenuOrigin Origin, bool Shell = false);
    // general.filePanel.rightClickMenu 가 "shell"이면 오른쪽 클릭이 탐색기 메뉴를 연다.
    static bool RightClickOpensShellMenu();
    // 커서 행(없으면 목록 왼쪽 위)의 아래 모서리. 키보드로 연 메뉴의 기준점이며 전역 논리 좌표다.
    QPoint MenuAnchor(const QModelIndex& Index);
    QModelIndex CursorIndexForMenu() const { return retrieveCursorIndex(); }
    // Global(전역 논리 좌표)에 Paths의 탐색기 메뉴를 연다. Source가 오디오 파일 하나면 "오디오 재생"을 더한다.
    bool OpenShellMenuAt(const QStringList& Paths, const QPoint& Global, const QModelIndex& Source = {});
    // 원본 모델 색인을 목록(프록시) 색인으로. 명령 경로의 CursorIndex 와 같은 종류다.
    QModelIndex ViewIndex(const QModelIndex& Source) const;
    bool ShowsHiddenItems() const;
    QStringList DragPaths(const QModelIndex& Index) const;
    QString FileDropDirectory(const QModelIndex& Index, bool SameView) const;
    // 끌어 온 파일을 받는다. Background 면 At 이 목록 밖이라도 이 목록의 폴더를 대상으로 한다.
    // OtherTab 이면 같은 패널의 다른 탭으로 놓는 것이고, Folder 가 있으면 이 목록 대신 그 폴더에 놓는다.
    void HandleFileDrag(QEvent* Event, QWidget* At, bool Background, bool OtherTab = false, const QString& Folder = {});
    Qt::DropAction ChooseFileDropAction(int Count, const QString& Destination, Qt::DropActions Allowed, const QPoint& Position);
    QStringList ShellMenuPaths(const QModelIndex& Index = {}, bool UseSelection = true) const;
    bool ShowShellMenu(const QModelIndex& Index = {}, bool AtCursor = false);

    Qtitan::GridViewBase*           BaseView() const;
    CFsModelT*                      BaseModel() const;
    QtitanColumnAdapter*            ColumnWidths() const { return columnAdapter_; }
    void                           ConfigureColumns();
    // Flat: 평면 폴더 세트 적용. 수동 고정(manualColumns_)을 켜지 않고, 종료 시 원래 상태 복원으로 되돌린다.
    // Wide: 단독 모드의 넓은 목록을 덧씌우거나 걷을 때. 세트의 선택 상태는 그대로다.
    enum class ApplyReason { Manual, Sync, Flat, Wide };
    bool                           ApplyColumnProfile(const hc::columns::ColumnProfile& Profile, ApplyReason Reason = ApplyReason::Manual);
    hc::columns::ColumnProfile      ColumnProfile() const;
    // 넓은 목록( 단독 모드 ). ColumnProfile() 과 저장되는 값은 언제나 원래 세트다.
    void SetWide(bool On);
    bool IsWide() const { return bool(wideBase_); }
    bool AutomaticColumns() const { return !manualColumns_; }
    void SetAutomaticColumns(bool Automatic);
    QJsonObject                    CaptureWorkspaceView() const;
    bool SetWorkspaceModel(CFsModelT* Source, QAbstractProxyModel* Proxy, const QJsonObject& Workspace);
    void RestoreWorkspaceView(const QJsonObject& View, bool DefinitionBound = false);
    QStringList                    CaptureSelection() const;
    QString                        CaptureFocus() const;
    QJsonObject CaptureScrollState() const;
    void RestoreScrollState(const QJsonObject& State);
    void                           RestoreSelection(const QStringList& Selection, const QString& Focus);
    void                           RemoveSelection(const QStringList& Selection);
    bool SetGrouping(const hc::columns::GroupingState& State);
    bool SetGroupingLevels(const QVector<hc::columns::GroupingState>& Levels);
    const QVector<hc::columns::GroupingState>& GroupingLevels() const { return groupingLevels_; }
    QString ColumnSourceText() const;
    // 위치의 기본 열 세트를 늦게 알게 되었을 때 다시 고른다(파일 시스템 플러그인).
    void RequestAutomaticColumns() { requestAutomaticColumns(); }
    // 평면 폴더 세트를 이 탭에 적용한다. Origin은 평면 보기를 시작한 탭의 일반 세트다. Source는 상태 표시줄의 출처 문구다.
    bool ApplyFlatProfile(const hc::columns::FlatProfile& Profile, const hc::columns::ColumnProfile& Origin, const QString& Source);
    void ClearFlatProfile();
    const std::optional<hc::columns::FlatProfile>& ActiveFlatProfile() const { return flatProfile_; }
    // 평면 세트를 적용하기 전의 일반 세트(열 출처 "시작한 탭"의 기준).
    const hc::columns::ColumnProfile& FlatOriginProfile() const { return flatOrigin_; }
    hc::columns::GroupingState Grouping() const { return grouping_; }
    bool GroupingActive() const;
    bool IsGroupFocused() const;
    void SetGroupsExpanded(bool Expanded);
    QJsonObject CaptureGroupExpansion() const { return {{"defaultExpanded", groupsExpandedByDefault_}, {"groups", groupExpansion_}}; }
    void RestoreGroupExpansion(const QJsonObject& State);
    QModelIndexList SelectionCandidates() const;
    QModelIndexList SelectedSourceIndexes() const;
    bool IsSourceSelected(const QModelIndex& Index) const;
    // Selection keys in the order they were selected: one press appends one file, select-all · patterns ·
    // Shift ranges append their batch in display order. Empty for very large selections (display order).
    QStringList SelectionOrderKeys() const { return selectionOrder_; }
    // 커서가 몇 번째 항목인지(1부터)와 전체 개수. ".."과 그룹 머리글은 세지 않는다. 셀 수 없으면 둘 다 0.
    struct ListPosition { qint64 current_ = 0, total_ = 0; };
    ListPosition CursorPosition() const;
    // 커서를 앞뒤 항목으로 옮긴다. 선택은 화살표 키처럼 건드리지 않는다. 끝이면 false.
    bool StepCursor(int Delta);

signals:
    void                           sigViewSettingsChanged();
    void                           sigAutomaticColumnsChanged(bool ProfileChanged);
    void                           sigListPresentationChanged();
    void sigThumbnailSelectionChanged();
    void sigSelectionIdentityChanged();
    void sigPreviewSelectionChanged();
    // 평면 보기에서 Backspace · 썸네일의 상위 이동: 패널이 평면을 끝내고 기준 폴더로 돌아간다.
    void sigFlatExitRequested();

protected slots:
    void                            oo_grid_contextMenu( Qtitan::ContextMenuEventArgs* Args );
    void                            oo_grid_cellClicked( Qtitan::CellClickEventArgs* Args );
    void                            oo_grid_rowDblClicked( Qtitan::RowClickEventArgs* Args );
    void                            oo_grid_rowFocusChanged( int OldRowIndex, int NewRowIndex );
    void                            oo_grid_editorStarting( Qtitan::EditorEventArgs* Args );
    void                            oo_grid_editorStarted( Qtitan::EditorEventArgs* Args );
    void                            oo_grid_editorPosting( Qtitan::EditorEventArgs* Args );
    void                            oo_grid_selectionChanged( Qtitan::GridSelection* NewSelection, Qtitan::GridSelection* OldSelection );

protected:
    bool                            eventFilter( QObject* watched, QEvent* Event ) override;
    void hideEvent(QHideEvent* Event) override;
    void showEvent(QShowEvent* Event) override;
    void                            resizeEvent( QResizeEvent* event ) override;
    bool                            nativeEvent( const QByteArray& eventType, void* message, qintptr* result ) override;

private:
    struct StartupPaint { int parts_=0; QString focus_; quint64 directory_=0, rules_=0; };
    QHash<int,StartupPaint> startupPaints_;
    bool startupInput_=false; QString startupInputFocus_; QTimer startupTraceTimer_;
    void initializeGrouping();
    void applyGrouping();
    bool parentPinned_ = false;
    bool configureGrouping();
    void finishDirectoryColumns(CFSModel* Model, const hc::columns::ColumnProfile& Previous, const ColumnView& View, const QByteArray& Signature);
    void focusFirstEntry();
    void applySetGrouping(const hc::columns::ColumnProfile& Profile);
    void rememberGrouping();
    QHash<QUuid, QVector<hc::columns::GroupingState>> groupingBySet_;
    QList<QUuid> groupingBySetOrder_;
    hc::columns::ProfileGrouping::Expand expandPolicy_ = hc::columns::ProfileGrouping::Expand::All;
    bool hideGroupedColumn_ = false;
    void applyGroupExpansion();
    void projectGroupedSelection();
    QString sourceSelectionKey(QModelIndex Index) const;
    void showGroupingMenu(Qtitan::ContextMenuEventArgs* Args);
    hc::columns::GroupingState grouping_;
    QVector<hc::columns::GroupingState> groupingLevels_;
    int automaticColumnRule_ = -1;
    QJsonObject unsupportedGrouping_, groupExpansion_;
    QSet<QString> groupedSelection_;
    QStringList selectionOrder_;
    void trackSelectionOrder();
    QHash<QString, QString> groupLastFocus_;
    QString groupingContext_;
    bool groupingProjection_ = false, groupingReset_ = false, userGroupCollapse_ = false;
    bool groupsExpandedByDefault_ = true, groupInteractionPending_ = false;
    QString groupCollapseFocus_, groupInteractionFocus_;
    int groupingUpdateDepth_ = 0;
    QTimer groupingTimer_, groupingDateTimer_, groupInteractionTimer_;
    void queueSelectionKey(QKeyCombination Key);
    void drainSelectionKeys();
    bool invertSelectionAlongNavigation(QKeyCombination Key);
    void selectVisibleFileRange(int First, int Last, Qtitan::SelectionOperation Operation);
    bool forwardingSelectionNavigation_ = false;
    int pendingNavigationKey_ = 0;
    quint64 navigationKeyGeneration_ = 0;
    void applyNavigationKey();
    void finishSelectionInput();
    void syncSelectionInputActivity();
    QList<QKeyCombination> pendingSelectionKeys_;
    CFsModelT* selectionKeyModel_ = nullptr;
    QString selectionKeyLocation_;
    bool processingSelectionKey_ = false;
    int selectionHeldKey_ = 0;
    QTimer selectionKeyTimer_;
    void resetRenameClicks();
    void selectRenameText(bool IncludeExtension);
    void positionRenameEditor();
    void applyColumnHeight();
    bool focusRenameRow();
    void restoreRenameAfterReset();
    void commitRename(int Direction);
    void clearRenameEditor();
    void finishRename(hc::ui::InlineRenameResult Result, quint64 Generation);
    void continueRename();
    QPointer<QLineEdit> renameEditor_;
    QPointer<QWidget> renameFrame_;      // 편집기 아래 입력 틀(아이콘 칸까지 감싼다)
    QPersistentModelIndex renameIndex_, renameNextIndex_;
    RenameHandler renameHandler_;
    QTimer renameTimer_;
    QString renameLocation_, renameOriginal_, renameDraft_, renameNext_, renameResetKey_;
    bool renameSelectExtension_ = false, renameSubmitting_ = false, renameAwaitingRefresh_ = false, renameRetry_ = false;
    bool renameHomePending_ = false;
    int renameDirection_ = 0;
    quint64 renameGeneration_ = 0;
    QModelIndex                     retrieveCursorIndex() const;
    void syncViewportBackground();
    void requestPresentation();
    void requestIconViewport();
    void updateIconViewport();
    QTimer iconViewportTimer_;
    void captureListingReset(bool ChangingColumns = false);
    void bindGridColumns(const ColumnView& Columns);
    void setColumnProfilePresentation(const hc::columns::ColumnProfile& Profile);
    void applyColumnProfileGrouping(const hc::columns::ColumnProfile& Previous, const hc::columns::ColumnProfile& Profile);
    void connectAutomaticColumns(CFSModel* Model);
    bool canSelectAutomaticColumns() const;
    void requestAutomaticColumns();
    bool manualColumns_ = false, applyingAutoColumns_ = false, publishingDirectoryColumns_ = false;
    QByteArray automaticColumnsSignature_;
    quint64 automaticColumnsGeneration_ = 0;
    std::stop_source automaticColumnsStop_;
    std::optional<hc::columns::ColumnProfile> automaticColumnsBase_;
    // 화면에 묶인 세트( 넓은 목록이면 더한 열까지 ).
    hc::columns::ColumnProfile shownProfile() const;
    std::function<ColumnView(const hc::columns::ColumnProfile&)> columnBinder() const;
    bool wideWanted_ = false;
    std::shared_ptr<const hc::columns::ColumnProfile> wideBase_;
    // 넓은 목록에서 사용자가 바꾼 폭. 이 창에서만 기억한다.
    QUuid wideWidthsOf_;
    QMap<QUuid, hc::view::ColumnWidthPolicy> wideWidths_;
    void applyThumbnailPresentation();
    void ensureThumbnails();
    QFont thumbnailFont_;
    int captionBase_ = 21, otherColumnPx_ = 20;
    QString otherColumnFamily_;
    fm::filelist::ThumbnailView* thumbnails_ = nullptr;
    ThumbnailModel* thumbnailModel_ = nullptr;
    QStackedWidget* presentationStack_ = nullptr;
    std::optional<int> thumbnailSizeOverride_;
    bool syncingThumbnailCursor_ = false;
    void applyPresentation();
    QJsonObject capturePresentation() const;
    void restorePresentation(const QJsonObject& View);
    QString listModeOverride_;
    bool everythingPresentation_ = false;
    bool flatPresentation_ = false;
    bool flatPrefix_ = true, flatPrefixDim_ = true, flatTree_ = false, flatTreeLines_ = true;
    // 평면 썸네일(시안 F): 폴더 구획 · 타일 아래 폴더 칩 · 구획 제목을 마지막 폴더 이름으로.
    bool flatSections_ = false, flatChips_ = false, flatLeafTitles_ = false;
    // 트리 접기 표시를 누른 위치면 그 행을 펼치거나 접는다.
    bool toggleFlatTreeAt(const QPoint& Position);
    bool flatTreeKey(int Key);
    std::optional<hc::columns::FlatProfile> flatProfile_;
    hc::columns::ColumnProfile flatOrigin_;
    QString flatSource_;
    std::optional<bool> nameBelowOverride_;
    QJsonObject unsupportedPresentation_;
    fm::filelist::ListAppearance listAppearance_;
    fm::filelist::detail::RecordGeometry recordGeometry_;
    fm::style::ThemeColors recordColors_;
    QTimer presentationTimer_;
    QTimer selectionSummaryTimer_;
    bool panelActive_ = false, applyingPresentation_ = false, restoringPresentation_ = false;
    bool nameSamplesValid_ = false;
    QVector<int> nameSampleWidths_;
    QFont nameSampleFont_;
    int nameSampleDpi_ = 0;
    qreal nameSampleRatio_ = 0;
    QList<QMetaObject::Connection> nameSampleConnections_;
    bool autoInitialized_ = false, autoTwoLine_ = false;
    QString autoLocation_;
    struct RuleGap {
        QWidget* layer_=nullptr;
        int height_=0;
        QList<QPair<QString,int>> rows_;
    };
    QHash<int,RuleGap> ruleGaps_;
    void positionRuleTargets();
    Qtitan::GridRecordPainter* recordPainter_ = nullptr;
    quint64 quickFindGeneration_ = 0;
    QMetaObject::Connection quickFindPageConnection_;


    QVBoxLayout*                    vbox_ = nullptr;
    Qtitan::Grid*                   grid_ = nullptr;
    Qtitan::GridBandedTableView*    view_ = nullptr;

    QJsonObject                     appliedDisplaySettings_;
    CFsModelT*                      model_ = nullptr;
    QAbstractProxyModel*            proxy_ = nullptr;
    QtitanColumnAdapter*            columnAdapter_ = nullptr;
    QMetaObject::Connection         selectionReset_;
    QMetaObject::Connection         selectionRestore_;
    QMetaObject::Connection         automaticInsertScroll_, automaticRemoveScroll_;
    QJsonObject                     automaticScroll_;
    QStringList                    resetSelection_, resetFocusFallback_;
    QString                        resetFocus_, resetPath_;
    // Keep only recent positions; a long-lived tab may visit many paths.
    QCache<QString, QJsonObject>    navigationScroll_{128};
    
    // DataGrid 의 클릭 상태 추적을 위한 타이머
    QTimer                          viewClickTimer_;
    QTimer                          nowPlayingTimer_;
    QPersistentModelIndex           mouseRenameIndex_;
    QPersistentModelIndex           lastNameClickIndex_;
    QElapsedTimer                   lastNameClickTime_;
    QPoint                          dragPressPosition_;
    // 가운데 단추로 누른 폴더. 같은 폴더에서 떼면 새 탭에서 연다.
    QPersistentModelIndex           middlePress_;
    bool                            middleClick(const QMouseEvent& Event, bool Tile);
    QStringList                     dragPaths_;
    Qt::MouseButton                 dragButton_ = Qt::NoButton;
    QPointF                         rightPressGlobalPosition_;
    bool                            rightPressActive_ = false;
    bool                            suppressMouseContextMenu_ = false;
    // 메뉴 키 · Shift+F10이 명령으로 연 메뉴가 닫힌 시각. 같은 키에서 뒤따라 온 키보드 문맥 메뉴 이벤트를 삼킨다.
    QElapsedTimer                   keyboardMenuClosed_;
    QPoint                          contextGlobal_;    // 마지막 마우스 문맥 메뉴 이벤트의 전역 위치와 수정 키
    Qt::KeyboardModifiers           contextModifiers_;
    QPoint anchorInViewport(const QModelIndex& Source, QWidget*& Viewport);
    QList<QPair<QString, std::function<void()>>> shellExtras(const QStringList& Paths, const QModelIndex& Source) const;   // ShellMenuExtras
    bool                            rightDrop_ = false;
    QPoint                          renamePressPosition_;
    bool                            plainLeftClick_ = false;
    QTimer                          columnSortTimer_;
    void                            positionColumnStatus();
    void                            showColumnStatus();
    QLabel*                         columnStatus_ = nullptr;
    // The query overlay appears only for checks still running after this delay.
    static constexpr int            ColumnStatusDelayMs = 400;
    QTimer                          columnStatusDelay_, networkStatusHide_;
    bool                            networkStatusFolded_ = false;
    QString                         columnStatusText_;
    QStringList                     querySelection_;
    QString                         queryFocus_;
    QJsonObject queryScroll_;
    int                             fileNameColumnIndex = -1;       // 추후 사용.
};

class CCardView : public CViewT
{
    Q_OBJECT
public:

private:
    QVBoxLayout*                    vbox_ = nullptr;
    Qtitan::Grid*                   grid_ = nullptr;

};

class CViewBase : public CViewT
{
    Q_OBJECT
public:
    CViewBase( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() )
        : CViewT( Parent, f )
    {}

    void                            SetFilePath( const QString& FilePath ) { filePath_ = FilePath; }
    QString                         GetFilePath() const { return filePath_; }

protected:

    QString                         filePath_;

private:
};

class CInternalViewer : public CViewBase
{
    Q_OBJECT
public:
    CInternalViewer( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );

};

class CExternalViewer : public CViewBase
{
    Q_OBJECT
public:
    CExternalViewer( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::FramelessWindowHint  );
    ~CExternalViewer();

    void                            SetWLX( TySpWLX Viewer );
    bool                            Initialize();

    ///////////////////////////////////////////////////////////////////////////
    ///

    HWND                            ListLoad( HWND ParentWin, const QString& FilePath, int ShowFlags );

private:
    void                            setDefaultParams();

    static LRESULT CALLBACK         cbWndProc( _In_ HWND hWnd, _In_ UINT uMsg, _In_ WPARAM wParam, _In_ LPARAM lParam );
    static LRESULT CALLBACK         cbWndProcChild( _In_ HWND hWnd, _In_ UINT uMsg, _In_ WPARAM wParam, _In_ LPARAM lParam );

protected:

    TySpWLX                         viewer_;
    ATOM                            atom;
    QWidget*                        wParent = nullptr;
    HWND                            hParent = nullptr;

    QWidget*                        wChild = nullptr;
    HWND                            hChild = nullptr;

    QVBoxLayout*                    vbox_ = nullptr;
};

class CPreviewToolBar;

class CQuickView : public CViewT, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    CQuickView( QWidget* Parent = nullptr, Qt::WindowFlags f = Qt::WindowFlags() );
    ~CQuickView() override;

    void                            SetFilePath( const QString& FilePath );
    void                            SetContent(QtViewerHost& Host, std::shared_ptr<hc::storage::IContentSource> Source,
                                        std::shared_ptr<hc::storage::IWritableStorage> Writer = {});
    // 보관해 둔, 저장하지 않은 문서를 연다. 원본에 닿지 않아도 사본을 연다. 결과는 Resumed 로 알린다.
    void                            Resume(QtViewerHost& Host, const hc::storage::Locator& At, const QString& Session);
    std::optional<hc::ui::UnsavedDocument> Unsaved() const;
    bool                            Shows(const QtViewerSurface* Surface) const { return Surface && surface_ == Surface; }
    void                            SetInformation(const QString& Information);
    hc::video::VideoPlayerWidget* SetVideo(hc::video::IVideoSession* Session, const QString& Name, qint64 Size, bool Network,
        const hc::storage::EntrySnapshot* Entry = nullptr);
    void SetVideoAway(bool Away);
    void ToggleVideoFullscreen();
    bool HasVideo() const { return video_ != nullptr; }
    void ShowVideoProgress(const QString& Text, int Percent);
    void                            SetAudioInformation(hc::audio::AudioSession& Session, const hc::storage::EntrySnapshot& Entry, const QString& Path);
    bool                            RequestClose();
    bool                            IsPinned() const;
    void                            CloseView() override;
    void                            EnsureKeyboardFocusOnView() const override;
    // 도구 줄의 '선택 따라가기'(hc.viewer.followSelection): 현재 선택이 바뀌었을 때만 미리 보기를 교체한다.
    void                            FollowSelection();

    // 탭에 보이는 이름과 고침 표시.
    QString                         Title() const { return title_; }
    bool                            IsModified() const { return modified_; }
    // 닫으면 잃을 것이 있는가. 고침 표시는 뷰어의 상태를 0.25초마다 읽어 늦으므로, 지우기 전에는 이것으로 묻는다.
    bool                            HasChanges() const;
    // 고친 것이 없음을 뷰어의 상태로 안다. 저장 상태를 알리지 않는 플러그인은 언제나 false.
    bool                            IsClean() const;
    // 닫아도 되는지 그 화면만 물을 수 있다. 저장 상태를 알리지 않는 플러그인에 들어갔을 때다.
    bool                            AsksItself() const;
    // 아래 넷은 QtViewerSurface 의 것과 같다.
    std::optional<hc::ui::UnsavedItem> Content() const;
    bool                            NeedsReply() const;
    hc::ui::CloseReply              Retire(const std::optional<hc::ui::UnsavedItem>& Approved);
    void                            KeepOpen();
    // 보관해 둔 문서를 다시 여는 중이거나 그 문서를 보이고 있다.
    bool                            IsResumed() const { return held_; }
    // 그림이 아니라 읽는 문서다. 다음 파일을 읽는 동안에는 앞 파일의 값이다.
    bool                            IsDocument() const { return document_; }
    // 미리 보기 안으로 들어가면 할 수 있는 일. 그림 한 장처럼 따로 할 일이 없으면 비어 있다.
    QString                         EnterHint() const { return enterHint_; }
    // 단독 모드면 도구 줄에 이전/다음과 위치, 폴더 경로를 더한다.
    void                            SetSolo(bool Solo);
    void                            SetPosition(qint64 Current, qint64 Total);
    // 이미지 · 텍스트 · 문서처럼 창을 모두 채워 볼 수 있는 형식인가.
    bool                            CanFullscreen() const;
    void                            SetFullscreen(bool Active, const QString& Key = {});
    // 지금 보이는 문서의 파일 경로. 그림을 넘겨 봤으면 처음 연 파일과 다르다.
    QString                         DocumentPath() const;
    // 고치지 않았으면 고정을 풀어 다시 선택을 따라가게 한다.
    bool                            Unpin();
    // 키 입력이 문서 안에 있다.
    bool                            HasKeyboard() const;
    // 보기 방식 메뉴. 도구 줄과 탭의 오른쪽 단추 메뉴에 나온다.
    QMenu*                          OptionsMenu() const;
    // 보고 있는 문서의 주요 키. 문서 안에 키 입력이 있을 때 기능 키 막대에 보인다.
    QList<hc::ui::DocumentKey>      DocumentKeys() const;
    void                            RunDocumentKey(const QString& Id);

signals:
    // 도구 줄의 이전/다음.
    void                            StepRequested(int Delta);
    // 문서 안의 단추나 키가 전체 화면을 켜거나 끄라고 했다.
    void                            FullscreenRequested(bool Enter);
    // 문서 안에서 전체 화면 키 · 단독 전환 키를 눌렀다. Modified 는 Ctrl·Alt 를 함께 누르는 키다.
    void                            FullscreenKeyPressed();
    void                            SoloKeyPressed(bool Modified);
    void                            ShowBothRequested();
    // 이름, 고침 표시, 형식, 키 입력 위치 가운데 하나가 바뀌었다.
    void                            Changed();
    void                            CloseRequested();
    void                            ReturnFocusRequested();
    void                            FollowSelectionRequested(bool Closed);
    // 보관해 둔 문서를 다 읽었다. 열지 못했으면 Error 가 비어 있지 않다.
    void                            Resumed(const QString& Error);
    // 되살린 문서를 사용자가 닫았거나 다시 선택을 따라가게 했다.
    void                            Released();
    void VideoCancelled();
    void VideoClosed();
    void VideoViewerRequested();

protected:
    void                            showEvent( QShowEvent* event ) override;
    void resizeEvent(QResizeEvent* Event) override;
    void paintEvent(QPaintEvent* Event) override;
    bool                            nativeEventFilter( const QByteArray& Type, void* Message, qintptr* Result ) override;

private:

    bool                            isInitOnce_ = false;
    QtViewerSurface*                surface_ = nullptr;
    // Keys typed into a preview child of another process (EPUB reader, plugin host) reach neither
    // the bar's actions nor the host's hook. While such a child has the keyboard, the bar's keys
    // (return · follow selection · close) are hotkeys.
    QTimer                          foreignInputTimer_;
    // Tab or a click (EnsureKeyboardFocusOnView) entered the preview. Until then a child that takes the keyboard
    // itself (the EPUB reader activates its window when created) gives it back to the file panel.
    mutable bool                    entered_ = false;
    // A left click enters once the button is up, so the control under it keeps the press.
    bool                            mouseDown_ = false, pressedInside_ = false;
    QKeyCombination                 returnKey_{ Qt::Key_unknown };
    enum ForeignKeyIndex { ForeignReturn, ForeignFollow, ForeignClose, ForeignQuick, ForeignFullscreen, ForeignSoloPlain, ForeignSolo, ForeignKeyCount };
    struct ForeignKey { QKeyCombination key_{ Qt::Key_unknown }; int hotKeyId_ = 0; bool refused_ = false; };
    std::array<ForeignKey, ForeignKeyCount> foreignKeys_{};
    void                            updateForeignKeys();
    void                            releaseForeignKeys();
    QString                         filePath_;
    QWidget*                        information_ = nullptr;
    QObject*                        audioInformation_ = nullptr;
    QString                         informationText_;
    hc::video::VideoPlayerWidget* video_ = nullptr;
    QWidget* videoBar_ = nullptr;
    QWidget* videoProgress_ = nullptr;
    QString videoName_, videoSize_;
    void closeVideo();
    void updateVideoBar();
    QAction*                        returnAction_ = nullptr;
    QAction*                        followAction_ = nullptr;
    QAction*                        closeAction_ = nullptr;
    CPreviewToolBar*                bar_ = nullptr;
    struct { QString name_, folder_; qint64 size_ = -1; } entry_;
    bool                            solo_ = false, modified_ = false, document_ = false, inside_ = false, fullscreen_ = false, canFullscreen_ = false;
    QString                         title_, fullscreenKey_, enterHint_;
    qint64                          current_ = 0, total_ = 0;
    void                            describe(const hc::storage::EntrySnapshot& Entry);
    void                            refreshBar();
    std::stop_source                probeStop_;
    std::uint64_t                   probeGeneration_ = 0;
    void                            cancelProbe();
    void                            showInformation(const QString& Information);
    void                            openContent(QtViewerHost& Host, std::shared_ptr<hc::storage::IContentSource> Source,
                                        std::shared_ptr<hc::storage::IWritableStorage> Writer, bool TextContent, const QString& Session = {});
    // 되살린 문서가 있다. 선택이 바뀌어도 다른 파일로 바꾸지 않는다.
    bool                            held_ = false;
    QTimer                          resume_;
    void                            finishResume(const QString& Error);
    void                            release();
    void                            refreshKeys();
    CInternalViewer*                internalViewer_ = nullptr;
    CExternalViewer*                externalViewer_ = nullptr;

    QVBoxLayout*                    vbox_ = nullptr;
};
