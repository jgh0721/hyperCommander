#pragma once

// 패널 탭을 덮는 시스템 보기(프로세스 트리·서비스 목록)와 반대 패널 상세 보기.
// 탭의 파일 보기는 숨긴 채 유지하고 이 보기가 페이지를 대신한다(빠른 보기와 같은 방식).

#include <QElapsedTimer>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <array>
#include <functional>
#include <optional>

#include "cmpView.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/system/processModel.hpp"
#include "UniqueLibs/system/serviceModel.hpp"

class QLabel;
class QComboBox;
class QCheckBox;
class QStackedWidget;
class QTabWidget;
class QFormLayout;
class QTreeWidget;
class QPushButton;
namespace fm::ui { class Button; class SegmentedControl; class Tag; }
namespace hc::ui { class CChoiceButton; }
namespace Qtitan { class TreeGrid; class GridTreeView; }
namespace hc::system { class ServiceMonitor; class ProcessCollector; }

struct ProcessRef
{
    hc::system::ProcessKey key;
    QString                name, image, commandLine;
    quint32                parentPid = 0;
    bool                   suspended = false, critical = false, opened = false;
    quint32                priorityClass = 0;
    int                    basePriority = 0;
};

class CSystemView : public CViewT
{
    Q_OBJECT
public:
    enum class Kind { Processes = 0, Services = 1 };
    explicit CSystemView( Kind Value, QWidget* Parent = nullptr, bool Restoring = false );
    ~CSystemView() override;

    Kind                ViewKind() const { return kind_; }
    hc::ui::InputScope  Scope() const { return kind_ == Kind::Processes ? hc::ui::InputScope::ProcessView : hc::ui::InputScope::ServiceView; }
    static QString      KindKey( Kind Value ) { return Value == Kind::Processes ? QStringLiteral( "processes" ) : QStringLiteral( "services" ); }

    void ApplyColorScheme( const TyColorScheme& ColorScheme ) override;
    void EnsureKeyboardFocusOnView() const override;
    void CloseView() override;
    void SetPanelActive( bool Active );
    // 탭이 보이지 않으면 수집을 멈춘다(설정의 pauseWhenHidden).
    void SetShown( bool Shown );
    void ApplySettings();

    void    SetSearch( const QString& Text );
    QString Search() const;

    QJsonObject CaptureView() const { return CaptureState(); }
    void RestoreView( const QJsonObject& State ) { RestoreState( State ); }
    QJsonObject CaptureState() const;
    void        RestoreState( const QJsonObject& State );

    QString PathText() const;
    QString SummaryText() const;
    QString StatusLeft() const;
    QString StatusRight() const;

    std::optional<ProcessRef> CurrentProcess() const;
    QVector<ProcessRef>       SelectedProcesses() const;
    QVector<ProcessRef>       TreeOf( const hc::system::ProcessKey& Root ) const;
    QString                   CurrentService() const;
    QStringList               SelectedServices() const;
    const hc::sys::ServiceRow* ServiceRow( const QString& Name ) const;

    const hc::sys::ProcessTreeModel* Processes() const { return processes_; }
    const hc::sys::ServiceListModel* Services() const { return services_; }

    void SelectProcess( quint32 Pid );
    void SelectService( const QString& Name );
    void SelectServiceByPid( quint32 Pid );
    void Refresh();
    void RefreshServices( const QStringList& Names, bool Configuration );
    void SelectProcessKey( const hc::system::ProcessKey& Key );
    void TogglePause();
    bool Paused() const { return paused_; }
    // 사용자가 고른 보기 방식. 트리로 돌아갈 때 숫자 열 정렬은 트리에서 쓰던 정렬로 되돌린다.
    void SetFlat( bool Flat );
    bool Flat() const;
    // 숫자 열 정렬 때문에 목록으로 바뀐 상태인가
    bool AutoFlat() const { return autoFlat_; }
    void SetIncludeDrivers( bool Include );
    bool IncludeDrivers() const { return includeDrivers_; }
    // 바로 가기 메뉴. Global이 비어 있으면 커서 행 근처에 연다.
    void ShowContextMenu( QPoint Global = {} );
    // 커서 행의 화면 위치(하위 메뉴를 띄울 때 쓴다)
    QPoint CursorPoint() const;
    bool   HasDenied() const;
    // 시험용: 표에 보이는 행 수, 커서 행이 펼쳐졌는지
    int    VisibleRowCount() const;
    bool   CursorExpanded() const;

signals:
    void sigCursorChanged();
    void sigSummaryChanged();
    void sigServiceInvalidated( const QStringList& Names );

protected:
    bool eventFilter( QObject* Watched, QEvent* Event ) override;

private:
    struct SortKey
    {
        int column = -1;   // 모델 열
        int order = 0;     // Qtitan::SortOrder
    };
    void buildProcessBar( QWidget* Bar );
    void buildServiceBar( QWidget* Bar );
    void configureGrid();
    void updateBackgroundWork();
    bool serviceMapping_ = false;
    SortKey primarySort() const;
    void applySortMode();
    void applyFlat( bool Flat );
    void restoreTreeSort();
    void expandProcessSearchResults();
    void updateAutoFlatTag();
    void fitColumns();
    void sample();
    void startMonitor();
    void queueRefresh( std::function<void()> Apply );
    void applyRefresh();
    void clearPendingRefresh();
    void updateBar();
    void updateNotice();
    void restoreRows();
    void resumeSelection();
    QJsonObject rowIdentity( const QModelIndex& Index ) const;
    QModelIndex rowFor( const QJsonObject& Identity ) const;
    QJsonObject pendingRows_;
    QString missingSelection_;
    bool restoringRows_ = false;
    bool handleKey( QKeyEvent* Event );
    QModelIndex sourceIndex( const QModelIndex& ViewIndex ) const;
    QModelIndex focusedSource() const;
    ProcessRef  refOf( const hc::sys::ProcessNode& Node ) const;

    Kind                               kind_;
    Qtitan::TreeGrid*                  grid_ = nullptr;
    Qtitan::GridTreeView*              view_ = nullptr;
    hc::sys::ProcessTreeModel*         processes_ = nullptr;
    hc::sys::ProcessFilterProxy*       processProxy_ = nullptr;
    int                                processRowOffset_ = -1;
    int                                processRowCount_ = 0;
    hc::sys::ServiceListModel*         services_ = nullptr;
    hc::sys::ServiceFilterProxy*       serviceProxy_ = nullptr;
    std::shared_ptr<hc::system::ProcessCollector> collector_;
    std::unique_ptr<hc::system::ServiceMonitor>   monitor_;
    QTimer                             timer_;
    QTimer                             servicesTimer_;
    QTimer                             refreshApplyTimer_;
    QElapsedTimer                      refreshWait_, lastInput_;
    std::function<void()>              pendingRefresh_;
    quint64                            refreshGeneration_ = 0;
    bool                               sampling_ = false;
    // 수집기는 표본 작업자만 만진다. 기준점 초기화는 다음 표본을 시작할 때 GUI 스레드에서 한다.
    bool                               resetPending_ = false;
    bool                               paused_ = false;
    bool                               shown_ = true;
    bool                               panelActive_ = false;
    bool                               includeDrivers_ = false;
    bool                               expandedOnce_ = false;
    // 숫자 열 정렬로 목록이 된 상태. 그 정렬이 풀리면 트리로 돌아간다.
    bool                               autoFlat_ = false;
    // 트리에서 마지막으로 쓴 정렬(숫자 열 제외). [트리]로 돌아갈 때 되살린다.
    SortKey                            treeSort_;
    // 머리글 클릭은 정렬 지우기·설정으로 sortingChanged를 두 번 낸다. 다음 차례에 한 번만 판단한다.
    QTimer                             sortModeTimer_;
    // 글자 열이 남는 너비를 나눌 비율(모델 열 → 선호 너비). 사용자가 열을 끌어 바꾸면 그때의 너비로 바꾼다.
    QHash<int, int>                    preferredWidths_;
    // 숫자 열의 너비(좁을 때, 넓을 때)와 사용자가 끌어 정한 너비
    QHash<int, QPair<int, int>>        numericWidths_;
    QHash<int, int>                    userWidths_;
    // 자리가 넉넉할 때만 앞에서부터 차례로 보이는 열
    QVector<int>                       wideColumns_;
    // 마지막으로 맞춘 열 너비. 지금 너비와 다르면 사용자가 바꾼 것이다.
    QHash<int, int>                    fittedWidths_;
    // 마지막으로 맞출 때 남는 너비를 받은 열과, 자리가 모자라 줄였는지
    QVector<int>                       stretched_;
    bool                               squeezed_ = false;
    QTimer                             fitTimer_;
    bool                               fitting_ = false;
    hc::sys::Settings                  settings_;
    QLabel*                            summary_ = nullptr;
    QLabel*                            notice_ = nullptr;
    QWidget*                           noticeRow_ = nullptr;
    QWidget*                           searchRow_ = nullptr;
    QLabel*                            searchStatus_ = nullptr;
    QComboBox*                         searchScope_ = nullptr;
    QCheckBox*                         keepAncestors_ = nullptr;
    fm::ui::SegmentedControl*          mode_ = nullptr;
    fm::ui::Tag*                       autoFlatTag_ = nullptr;
    fm::ui::SegmentedControl*          stateFilter_ = nullptr;
    hc::ui::CChoiceButton*             interval_ = nullptr;
    fm::ui::Button*                    pause_ = nullptr;
    fm::ui::Button*                    drivers_ = nullptr;
    std::shared_ptr<std::atomic_bool>  alive_;
    class TreeBranchStyle*             branchStyle_ = nullptr;
    QStringList                        stateLabels_;
};

// 반대 패널의 상세 보기. 시스템 보기의 커서 행을 따라간다.
namespace hc::ui { class ProcessInspectionTabs; class CDetailValue; }

class CSystemDetailView : public CViewT
{
    Q_OBJECT
public:
    explicit CSystemDetailView( QWidget* Parent = nullptr );
    void SetSource( CSystemView* Source );
    QJsonObject CaptureView() const;
    void RestoreView( const QJsonObject& State );
    CSystemView* Source() const { return source_; }
    void Update();
    void CloseView() override;

signals:
    void sigServiceLoaded( const QString& Name );

private:
    void showProcess( const hc::sys::ProcessNode& Node );
    void showService( const QString& Name );
    void clear( const QString& Message );

    QPointer<CSystemView> source_;
    void clearActions();
    void setActions( const QVector<std::array<QString, 3>>& Buttons );
    void setBadges( const QStringList& Texts );
    void setDependencies( const hc::sys::ProcessNode& Node );

    QLabel*               title_ = nullptr;
    QWidget*              badges_ = nullptr;
    QTabWidget*           tabs_ = nullptr;
    QFormLayout*          form_ = nullptr;
    // 그래프 아래의 나머지 정보
    QFormLayout*          extra_ = nullptr;
    QPointer<hc::ui::CDetailValue> signatureRow_;
    QString               dependencyKey_;
    QWidget*              graphs_ = nullptr;
    hc::ui::ProcessInspectionTabs* inspection_ = nullptr;
    QTreeWidget*          dependencies_ = nullptr;
    QWidget*              actions_ = nullptr;
    QString               shownKey_;
    QString               signature_;
    QString               signatureFor_;
    hc::system::ServiceConfig config_;
    QString               configFor_, renderedStatus_;
    quint64               queryGeneration_ = 0;
    quint32               configError_ = 0, dependentError_ = 0;
    std::vector<hc::system::ServiceStatusInfo> dependents_;
};
