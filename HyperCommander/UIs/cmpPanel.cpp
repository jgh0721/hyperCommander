#include "stdafx.h"
#include "cmpPanel.hpp"
#include "UniqueLibs/fileContextProbes.hpp"
#include "UniqueLibs/gitDisplay.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "startupTrace.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "panelPathBar.hpp"
#include "cmpPanelGit.hpp"
#include "cmpPanelBooks.hpp"
#include "bookService.hpp"
#include "UniqueLibs/workspace/ui/workspaceMarks.hpp"
#include "panelSet.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "dlgOpts.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/remote/peerCommands.hpp"
#include "UniqueLibs/remote/peerDrives.hpp"
#include "UniqueLibs/quickFindSettings.hpp"
#include "UniqueLibs/qtWorkspaceRestore.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"
#include "UniqueLibs/shellDriveSort.hpp"
#include "UniqueLibs/columnAutoSelection.hpp"
#include "commonLibs/columns/flatProfile.hpp"
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/BreadcrumbBar.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DriveButton.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/PanelStatusBar.h>
#include "UniqueLibs/jobProgressRow.hpp"
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/ErrorPanel.h>
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QDir>
#include <QtConcurrent>
#include <QGridLayout>
#include "UniqueLibs/qtitanColumnAdapter.hpp"

#include "Modules/mdlFileSystem.hpp"
#include "Modules/mdlFileModel.hpp"
#include "Components/cmpView.hpp"
#include "Components/cmpSystemView.hpp"
#include "Components/cmpRegistryView.hpp"
#include "Components/cmpEnvironmentView.hpp"
#include "Components/detailClose.hpp"
#include "Components/terminalPage.hpp"
#include "Components/documentPage.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/tag/tagDetailView.hpp"
#include "UniqueLibs/comic/comicDetailView.hpp"
#include "UniqueLibs/comic/comicPanes.hpp"
#include "UniqueLibs/recycle/recycleProvider.hpp"
#include "UniqueLibs/recycle/recycleView.hpp"
#include "UIs/recycleBar.hpp"
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "UniqueLibs/registry/registryFavorites.hpp"


#include "UniqueLibs/columnMgr.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/permissionService.hpp"
#include "UniqueLibs/navigationError.hpp"
#include "UniqueLibs/errorPanelView.hpp"
#include "UniqueLibs/externalEditorMgr.hpp"
#include "UniqueLibs/solTCPluginMgr.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/builtinIso.hpp"

#include <shtypes.h>
#include <ShlObj.h>
#include <ShObjIdl.h>

#include <QtitanGrid.h>

#include "Modules/mdlFileEngine.hpp"

namespace {
// 방문 기록 단추 메뉴에 보이는 최대 항목 수
constexpr int HistoryMenuItems = 10;
constexpr int SideMargin = 3;   // 패널 양쪽 여백. 전체 화면의 미리 보기에서는 없앤다.
namespace RemotePanel = hc::remote::panel;
QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}

QString ArchiveDisplayPath(const hc::storage::Locator& Location)
{
    if (RemotePanel::IsRemote(Location)) return RemotePanel::Path(Location);
    auto Path = QString::fromStdString(Location.root_);
    for (const auto& Hop : Location.nesting_) {
        if (!Path.endsWith('/') && !Path.endsWith('\\')) Path += '/';
        auto Entry = QString::fromStdString(Hop.entry_);
        while (Entry.startsWith('/') || Entry.startsWith('\\')) Entry.remove(0, 1);
        Path += Entry;
    }
    return QDir::toNativeSeparators(Path);
}
struct VolumeDiscovery {
    DWORD mask_ = 0;
    QElapsedTimer age_;
    QFuture<QList<nsHC::VolumeInformation>> future_;
    quint64 generation_ = 0;
};
VolumeDiscovery& SharedVolumes()
{
    // Accessed only from the GUI thread. The worker captures the drive mask
    // and returns plain values; filesystem QObjects are constructed below.
    static VolumeDiscovery Value; return Value;
}
}

DECLARE_CMNLIBSV2_NAMESPACE

//////////////////////////////////////////////////////////////////////////////
///

CmpPanel::CmpPanel( QWidget* parent, Qt::WindowFlags f )
    : QWidget( parent, f )
{
    ui.setupUi( this );
    refreshChromeTimer_.setSingleShot(true);
    connect(&refreshChromeTimer_, &QTimer::timeout, this, [this] { updateWorkspaceStatus(); syncPanelChrome(); });

    initializeUIs();

    const auto StColorSchemeMgr = TyStColorSchemeMgr::GetInstance();
    OnColorSchemeChanged( StColorSchemeMgr->Current() );

    QMetaObject::invokeMethod( this, "RefreshVolumeList", Qt::QueuedConnection );
    QTimer::singleShot(0, this, [this] { QTimer::singleShot(0, this, [this]() {
        if( workspaceRestored_ )
            return;

        // Start in the user's home; restored tabs keep their saved location.
        // Never probe a mapped drive just to populate the first window.
        hc::workspace::PaneState Initial;
        hc::workspace::TabState Tab; Tab.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Tab.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
        Initial.tabs_.append(Tab);
        RestoreWorkspace(Initial);
    }); });
}

void CmpPanel::SetIdentity(const QString& Id, const QString& ColumnKey)
{
    id_ = Id;
    columnKey_ = ColumnKey;
    setObjectName(ColumnKey);
    // 열 설정을 읽고 쓰는 쪽(qtitanColumnAdapter)은 패널을 모르고 이 값만 찾는다.
    setProperty("hc.columnKey", ColumnKey);
}

void CmpPanel::SetTemporary()
{
    if (temporary_) return;
    temporary_ = true;
    setObjectName("cmpTemporaryPanel");
    // 첫 폴더를 읽지 않는다. 덮을 자리로 쓸 빈 탭 하나면 되고, 그 탭은 패널을 만들 때 이미 생겼다.
    workspaceRestored_ = true;
    tabs_->newTabButton()->hide();
    vecTabStates[0]->pending_ = false;
    materializeTab(0);
    on_tabWidget_currentChanged(0);
}

bool CmpPanel::RequestClose(bool Remember, const hc::ui::UnsavedItems* Answered)
{
    const QPointer<CmpPanel> Alive = this;
    const bool Ask = !Answered;
    auto Approved = Answered ? *Answered : hc::ui::UnsavedItems{};
    if( Ask && !ConfirmDocuments( { { this, TabIds() } }, Approved, true ) ) return false;
    // 아래는 모두 이 목록의 차례로 읽는다. 묻거나 뷰어의 답을 기다리는 동안 탭이 바뀌면 묻지 않은 것이 섞이므로 그만둔다.
    const auto Ids = TabIds();
    const auto Same = [&] { return Alive && TabIds() == Ids; };
    auto Kept = captureTabs(-1, true);
    QList<bool> Files;
    for (const auto& State : vecTabStates)
        Files.append(!State->tool_ || (State->workspace_.provider_ == "hc.document" &&
            !(State->QuickView && State->QuickView->property("hc.book.preview").toBool())));
    ClearLockNotice();
    if ((Ask && !RequestCloseBottom()) || !Same()) return false;
    // 폴더 탭에 적어 둔 문서도 버리기로 했으면 지운다. 답하지 않은 것은 닫은 탭에 남아 다시 열 때 돌아온다.
    QStringList Thrown;
    for (int Index = 0; Index < vecTabStates.size(); ++Index)
        if (const auto Held = KeptOf(Index); !Held.isEmpty() && hc::ui::AllAnswered(Approved, Held)) Thrown.append(Ids[Index]);
    // 셸은 묻지 않고 끝난다. 다른 탭이 모두 닫기로 한 뒤에 닫아야 취소했을 때 남아 있다.
    for (const bool Tools : {false, true}) for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        if (vecTabStates[Index]->tool_ != Tools || isDocument( Index )) continue;
        bool Closed = !vecTabStates[Index]->QuickView || (Ask ? CloseCover(Index) : CloseQuickView(Index, false));
        // 기다리는 동안 앞 탭이 없어졌으면 같은 자리에 다른 탭이 있거나 아무것도 없다.
        if (!Same()) return false;
        if (Closed) Closed = !vecTabStates[Index]->SystemView || HideSystemView(Index, Ask);
        if (!Same()) return false;
        if (Closed) continue;
        // 남기겠다고 한 내용이 있는 탭을 앞에 둔다.
        { QSignalBlocker Blocker(ui.tabWidget); ui.tabWidget->setCurrentIndex(Index); }
        on_tabWidget_currentChanged(Index);
        return false;
    }
    for( int Index = 0; Index < vecTabStates.size(); ++Index )
        if( isDocument( Index ) || Thrown.contains( Ids[Index] ) )
        {
            ForgetDocument( Kept.tabs_[Index] );
            retireDocument( Index, Approved );
        }
    if (Remember && !temporary_)
        for (int Index = 0; Index < Kept.tabs_.size(); ++Index)
            if (Files.value(Index)) emit sigTabClosed(Kept.tabs_[Index], Index);
    return true;
}

void CmpPanel::DiscardSaved(QMainUI* Main, const QString& Workspace, const QList<hc::workspace::TabState>& Tabs, const hc::ui::UnsavedItems& Approved)
{
    for (const auto& Tab : Tabs) retireSaved(Main, {Workspace, nullptr}, Tab, Approved);
}

bool CmpPanel::RequestCloseBottom()
{
    auto* Bar = qobject_cast<hc::comic::ComicBar*>(bottomPane_);
    if (!Bar) return true;
    emit Bar->closeRequested();
    return !bottomPane_;
}

void CmpPanel::RefreshVolumeList() const
{
    hc::startup::Span Trace("volumes.refresh");
    auto& Discovery = SharedVolumes();
    const DWORD Drives = GetLogicalDrives();
    if (!Discovery.generation_ || (Discovery.future_.isFinished() &&
        (Discovery.mask_ != Drives || Discovery.age_.elapsed() > 1000))) {
        Discovery.mask_ = Drives; ++Discovery.generation_; Discovery.age_.start();
        Discovery.future_ = QtConcurrent::run([Drives] {
            hc::startup::Span Trace("volumes.metadata");
            QList<nsHC::VolumeInformation> Result;
            for (int Index = 0; Index < 26; ++Index) {
                if (!(Drives & (1 << Index))) continue;
                nsHC::VolumeInformation Info; Info.root_ = QString(QChar('A' + Index)) + ":";
                const auto Native = (Info.root_ + "\\").toStdWString(); Info.type_ = GetDriveTypeW(Native.c_str());
                if (Info.type_ == DRIVE_REMOTE) { Info.valid_ = true; Result.append(Info); continue; }
                WCHAR Name[MAX_PATH]{}, System[MAX_PATH]{};
                Info.valid_ = GetVolumeInformationW(Native.c_str(), Name, MAX_PATH, nullptr,
                    &Info.maxComponentLength_, &Info.flags_, System, MAX_PATH);
                Info.name_ = QString::fromWCharArray(Name); Info.fileSystem_ = QString::fromWCharArray(System);
                if (Info.valid_) Result.append(std::move(Info));
            }
            return Result;
        });
    }
    if (!Discovery.future_.isFinished()) {
        auto* Self = const_cast<CmpPanel*>(this);
        if (Self->property("hc.volumeGeneration").toULongLong() != Discovery.generation_) {
            Self->setProperty("hc.volumeGeneration", QVariant::fromValue(Discovery.generation_));
            auto* Watcher = new QFutureWatcher<QList<nsHC::VolumeInformation>>(Self);
            connect(Watcher, &QFutureWatcher<QList<nsHC::VolumeInformation>>::finished, Self, [Self, Watcher] {
                Watcher->deleteLater(); SharedVolumes().age_.restart(); Self->RefreshVolumeList();
            });
            Watcher->setFuture(Discovery.future_);
        }
        return;
    }
    const auto Previous = ui.cbxVolume->currentData().value<nsHC::TySpFileSystem>();
    const auto PreviousRoot = Previous ? Previous->GetRoot() : QString{};
    const QSignalBlocker Blocker(ui.cbxVolume);
    ui.cbxVolume->clear();
    QFileIconProvider Icons;
    const auto DriveIcon = Icons.icon(QAbstractFileIconProvider::Drive);
    for (const auto& Info : Discovery.future_.result()) {
        nsHC::TySpFileSystem Fs;
        if (Info.type_ == DRIVE_REMOTE) Fs.reset(new nsHC::CFSNetworkDrive(Info.root_));
        else if (Info.fileSystem_.compare("NTFS", Qt::CaseInsensitive) == 0) Fs.reset(new nsHC::CFSNtfs(Info));
        else Fs.reset(new nsHC::CFSLocal(Info));
        const auto Name = Info.name_.trimmed();
        const auto Label = Info.root_ + (Name.isEmpty() ? QString{} : "  " + Name);
        ui.cbxVolume->addItem(DriveIcon, Label, QVariant::fromValue(Fs));
    }
    const auto Network = nsHC::TySpFileSystem(nsHC::CFileSystemT::MakeFileSystem(R"(\\)"));
    if (Network) ui.cbxVolume->addItem(DriveIcon, tr("네트워크 환경"), QVariant::fromValue(Network));
    int Current = -1;
    for (int Index = 0; Index < ui.cbxVolume->count(); ++Index) {
        const auto Fs = ui.cbxVolume->itemData(Index).value<nsHC::TySpFileSystem>();
        if (Fs && Fs->GetRoot() == PreviousRoot) { Current = Index; break; }
    }
    ui.cbxVolume->setCurrentIndex(Current);
    if (const auto State = vecTabStates.value(ui.tabWidget->currentIndex()); State && State->Model) {
        auto* Self = const_cast<CmpPanel*>(this); Self->updateWorkspaceStatus(); Self->syncPanelChrome();
    }
}


bool CmpPanel::AddTab(bool Navigate)
{
    if (vecTabStates.size() >= TabLimit()) return false;
    const int PreviousIndex = ui.tabWidget->currentIndex();
    hc::workspace::PaneState Previous;
    if (Navigate && PreviousIndex >= 0) Previous.tabs_.append(CopyAsFolder(PreviousIndex));
    auto State = std::make_shared<TyTabState>(); State->Index = vecTabStates.size();
    State->workspace_.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    vecTabStates.append(State);
    { QSignalBlocker Blocker(ui.tabWidget);
      ui.tabWidget->addTab(new QWidget(this), tr("새 탭")); ui.tabWidget->setCurrentIndex(State->Index); }
    materializeTab(State->Index);
    auto* View = static_cast<CGridView*>(State->View);
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (Navigate) {
        if (!Previous.tabs_.isEmpty()) {
            auto Saved = Previous.tabs_.value(Previous.active_); Saved.id_ = State->workspace_.id_;
            Saved.name_.clear(); Saved.color_ = 0; Saved.lock_ = {};
            if (Saved.view_.value("system").toObject().value("kind") != "git")
                Saved.view_ = View->CaptureWorkspaceView();
            State->workspace_ = Saved; State->restoreSelection_ = true;
            // A new tab inherits its panel's display defaults, while navigation
            // and selection follow the current location.
            restoreTab(vecTabStates.size() - 1);
        } else if (const auto Fs = ui.cbxVolume->currentData().value<nsHC::TySpFileSystem>()) {
            Model->SetRoot(Fs);
            Model->SetCurrentPath("\\"); Model->Refresh();
        }
    }
    if (Navigate && State->workspace_.view_.value("system").toObject().value("kind") == "git")
        restoreSystemView(State->Index);
    if (Navigate) {
        const int Last = int(vecTabStates.size()) - 1;
        if (const int Target = std::min(NewTabIndex(PreviousIndex), Last); Target >= 0 && Target < Last) {
            // QTabBar::moveTab keeps the page, signals and stable tab IDs intact.
            moveTab(Last, Target);
            QSignalBlocker Blocker(ui.tabWidget);
            ui.tabWidget->setCurrentIndex(Target);
        }
    }
    on_tabWidget_currentChanged(ui.tabWidget->currentIndex());
    View->AdjustSizeToContents();
    return true;
}

void CmpPanel::materializeTab(int Index)
{
    if (Index < 0 || Index >= vecTabStates.size() || vecTabStates[Index]->View) return;
    hc::startup::Span Trace("tab.materialize");
    auto* View = new CGridView(ui.tabWidget->widget(Index)->parentWidget());
    View->layout()->setContentsMargins(0, 0, 0, 0);
    View->SetPanelActive(activePanel_);
    auto* Model = new CFSModel; auto* Proxy = new CFSProxyModel;
    const auto State = vecTabStates[Index];
    const auto Workspace = State->pending_ ? hc::workspace::MergeView(workspaceDefaults_, State->workspace_.view_) : QJsonObject{};
    const bool BoundDefinition = View->SetWorkspaceModel(Model, Proxy, Workspace);
    State->View = View; State->Model = Model; State->ProxyModel = Proxy;
    Model->setProperty("hc.tabId", State->workspace_.id_);
    connect(Model, &CFSModel::MetadataChanged, Proxy, [Proxy] { Proxy->SetSearch(Proxy->Search(), Proxy->SearchMatch()); });
    bindTabViews(State);
    {
        QSignalBlocker Blocker(ui.tabWidget);
        const int Current = ui.tabWidget->currentIndex();
        auto* Placeholder = ui.tabWidget->widget(Index);
        const auto Title = ui.tabWidget->tabText(Index);
        const auto Tip = ui.tabWidget->tabToolTip(Index);
        ui.tabWidget->removeTab(Index); ui.tabWidget->insertTab(Index, View, Title);
        ui.tabWidget->setTabToolTip(Index, Tip); ui.tabWidget->setCurrentIndex(Current);
        delete Placeholder;
    }
    View->RestoreWorkspaceView(Workspace, BoundDefinition);
    const auto Color = TyStColorSchemeMgr::GetInstance();
    View->ApplyColorScheme(Color->Current());
    View->SetPanelActive(activePanel_);
    hc::startup::Record("tab.materialized", {{"tab", State->workspace_.id_}});
}

void CmpPanel::bindTabViews(const TySpTabState& State)
{
    auto* View = static_cast<CGridView*>(State->View);
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (git_) git_->Adopt(Model);
    connect(View, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    connect(View, &CGridView::sigViewSettingsChanged, this, &CmpPanel::sigViewSettingsChanged);
    connect(View, &CGridView::sigViewSettingsChanged, this, [this, View] {
        if (retrieveFocusState() && retrieveFocusState()->View == View) processPanelStatusText();
    });
    connect(View, &CGridView::sigAutomaticColumnsChanged, this, [this, View](bool ProfileChanged) {
        if (retrieveFocusState() && retrieveFocusState()->View == View) processPanelStatusText();
        if (ProfileChanged) emit sigDeferredWorkspaceSave();
    });
    connect(View, &CGridView::sigListPresentationChanged, this, [this, View] {
        // 상태 줄의 열 세트 이름은 배치(1줄 · 2줄 · 넓은 목록)에 따라 바뀐다.
        if (retrieveFocusState() && retrieveFocusState()->View == View) { syncPanelChrome(); processPanelStatusText(); }
    });
    connect(View, &CGridView::sigFlatExitRequested, this, [this, View] {
        if (retrieveFocusState() && retrieveFocusState()->View == View) StopFlatView(true);
    });
    const auto UpdateSelectionSizes = [this, State] {
        State->SelectedSize = 0; State->SelectedFileCount = State->SelectedDirectoryCount = 0;
        for (const auto& Index : static_cast<CGridView*>(State->View)->SelectedSourceIndexes()) {
            const auto Item = State->Model->GetFileInfo(Index);
            if (!Item || !Item->storageEntry_ || Item->Name_ == "..") continue;
            if (Item->storageEntry_->directory_) { ++State->SelectedDirectoryCount; State->SelectedSize += Item->directorySize_.value_or(0); }
            else { ++State->SelectedFileCount; State->SelectedSize += Item->storageEntry_->size_; }
        }
        updateWorkspaceStatus();
    };
    connect(View, &CGridView::sigThumbnailSelectionChanged, this, UpdateSelectionSizes);
    connect(View, &CGridView::sigPreviewSelectionChanged, this, [this, View] {
        if (retrieveFocusState() && retrieveFocusState()->View == View) syncRecycle();
    });
    connect(Model, &CFSModel::DirectorySizesChanged, this, UpdateSelectionSizes);
    connect(Model, &QAbstractItemModel::dataChanged, this, [this, Model] {
        if (const auto Current = retrieveFocusState(); Current && Current->Model == Model) updateNavigationProgress();
    });
    connect(Model, &CFSModel::SearchResultsChanged, this, [this, Model] {
        if (retrieveFocusState() && retrieveFocusState()->Model == Model) {
            processPanelStatusText();
            if (Model->ResultSourceKind() == CFSModel::ResultSource::Everything) path_->setFullPath(tr("색인 검색 · %1").arg(Model->EverythingQuery()));
            syncFlatChrome();
        }
    });
    connect(Model, &CFSModel::SearchRefreshRequested, this, [this, Model] {
        if (Model->IsFlatListing()) {
            // 새로 고침(F5)은 같은 옵션으로 다시 열거한다. 보관한 원래 상태는 그대로 둔다.
            auto Options = Model->FlatOptions(); Model->StartFlatListing(std::move(Options));
            if (retrieveFocusState() && retrieveFocusState()->Model == Model) processPanelStatusText();
            return;
        }
        if (retrieveFocusState() && retrieveFocusState()->Model == Model) {
            const auto Config = hc::quickfind::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["quickFind"].toObject());
            StartEverythingSearch(Model->EverythingQuery(), Config.everythingKorean_ ? "korean:" + Config.match_ : Config.match_, Config.everythingDisplayIntervalMs_);
        }
    });
    connect(Model, &CFSModel::sigChangedDirectory, this, &CmpPanel::OnChangedDirectory);
    connect(View, &CGridView::sigPreviewSelectionChanged, this, [this] { if (git_) git_->FollowSelection(); });
    connect(Model, &CFSModel::DirectoryReadStarted, this, [this, State](const QString& Path, bool Archive) {
        State->navigationStatus_ = Archive ? tr("압축 파일 여는 중…") : tr("목록 조회 중…");
        State->navigationTarget_ = Path;
        State->navigationArchive_ = Archive;
        if (State->lockSettling_) {
            // 다시 여는 동안 다른 폴더를 읽기 시작했으면 사용자가 옮긴 것이다.
            if (State->lockTarget_.isEmpty()) State->lockTarget_ = Path;
            else if (State->lockTarget_ != Path) State->lockSettling_ = false;
        }
        keepLocked(State);
        if (vecTabStates.value(ui.tabWidget->currentIndex()) == State) { updateNavigationProgress(); processPanelStatusText(); }
    });
    connect(Model, &CFSModel::RetryRequested, this, [this, Model] {
        if (RemotePanel::IsRemote(Model->WorkspaceLocation()) && retrieveFocusState() && retrieveFocusState()->Model == Model) {
            ChangeCurrentPath(RemotePanel::Path(Model->WorkspaceLocation()), {});
            return;
        }
        for (int Index = 0; Index < vecTabStates.size(); ++Index)
            if (vecTabStates[Index]->Model == Model) { restoreTab(Index); break; }
    });
    connect(Model, &CFSModel::DirectoryReadFailed, this, [this, Model, Owner = std::weak_ptr<TyTabState>(State)](const QString& Path, bool Local) {
        if (Model->property("hc.git.columns").toBool() && !Model->HasPlaceholder() &&
            (!Owner.lock() || !Owner.lock()->navigationArchive_)) { git_->ReadFailed(Model); return; }
        const bool RemotePath = RemotePanel::IsRemote(Path);
        if (const auto Failure = Model->LastNavigationError(); RemotePath && Failure && RemotePanel::Dropped(QString::fromStdString(Failure->code_)))
            return remoteFailure(Model, Path, QString::fromStdString(Failure->code_));
        // 오류 화면 · 패널 상태 줄이 쓰는 마지막 실패. 파일(압축 · 컨테이너)로 열다 실패했으면 이 폴더에 머문다(알림 띠).
        if (const auto Tab = Owner.lock(); Tab && Tab->Model == Model) {
            Tab->failedPath_ = Path; Tab->failedAt_ = QDateTime::currentDateTime();
            const auto Failure = Model->LastNavigationError();
            Tab->failedFile_ = Tab->navigationArchive_ || (Failure && Failure->code_ == "file-container-not-supported");
            // 폴더 고정 탭에서 열려다 실패한 위치도 새 탭이 맡는다. 잠근 폴더의 목록은 그대로 남는다.
            if (Tab->workspace_.lock_.kind_ == hc::workspace::TabLockKind::Closed && !Tab->tool_ && Model->HasNavigationFallback() && awayFromLock(Tab)) {
                splitLockedTab(Tab); syncPanelChrome();
            }
            // 새 실패는 세부 정보를 접은 채로 보인다(앞 오류에서 펼친 상태를 잇지 않는다).
            if (workspaceError_ && retrieveFocusState() == Tab) workspaceError_->setDetailsExpanded(false);
        }
        const auto State = retrieveFocusState();
        const auto Error = Model->LastNavigationError();
        if (!State || State->Model != Model || !Error || !isVisible()) return;
        // The file model remains alive behind a system tool. Its delayed
        // navigation failure must not steal focus from the registry editor.
        if (State->tool_ || (State->SystemView && !TagEditor()) || (qobject_cast<CRegistryDetailView*>(State->QuickView) || qobject_cast<CEnvironmentDetailView*>(State->QuickView))) return;
        const auto Generation = Model->DirectoryGeneration();
        const bool Denied = Error->category_ == hc::storage::ErrorCategory::AccessDenied;
        if (RemotePath) { updateWorkspaceStatus(); syncPanelChrome(); return; }
        const auto Presentation = hc::ui::DescribeNavigationError(*Error, Path);
        const auto Screen = hc::ui::DescribeNavigationScreen(*Error, Path, State->failedFile_ && State->failedPath_ == Path);
        auto* Dialog = new hc::ui::MessageDialog(QMessageBox::Warning, tr("폴더를 열 수 없습니다"),
            tr("%1\n\n%2").arg(Presentation.summary_, QDir::toNativeSeparators(Path)),
            QMessageBox::Retry | QMessageBox::Cancel, this);
        Dialog->setObjectName("hc.navigationError");
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        Dialog->setTextFormat(Qt::PlainText);
        Dialog->setInformativeText(Presentation.recovery_);
        // 본문은 오류 화면(무엇이 · 왜 · 영향 · 접힌 세부 정보). 코드 · 경로는 세부 정보에만.
        const auto ParentFolder = QDir::toNativeSeparators(QFileInfo(QDir::fromNativeSeparators(Path)).path());
        auto* ErrorBody = Dialog->SetErrorScreen(Screen, ParentFolder.isEmpty() || ParentFolder == "." || ParentFolder == QDir::toNativeSeparators(Path)
            ? tr("폴더를 열 수 없습니다") : tr("폴더를 열 수 없습니다 · %1").arg(ParentFolder));
        Dialog->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        Dialog->button(QMessageBox::Retry)->setText(tr("다시 시도"));
        Dialog->button(QMessageBox::Cancel)->setText(tr("취소"));
        Dialog->setDefaultButton(QMessageBox::Retry);
        QPushButton* Elevate = nullptr;
        if (Denied && Local && !hc::permissions::Elevated()
            && hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["allowElevation"].toBool(hc::defaults::DefaultValue("options/allowElevation").toBool())) {
            Elevate = Dialog->addButton(tr("관리자 권한으로 재시도(&E)"), QMessageBox::ActionRole);
            Elevate->setObjectName("hc.navigationElevate");
            hc::ui::SetElevationButtonIcon(Elevate);
            Dialog->setInformativeText(Dialog->informativeText() + tr("\nUAC 승인 후 이 탭에서 현재 폴더와 하위 폴더의 목록을 관리자 권한으로 조회합니다. 해당 범위를 벗어나거나 탭을 닫으면 조회 권한을 종료합니다."));
            ErrorBody->setHint(Screen.hint_ + ' ' + tr("관리자 권한으로 재시도하면 UAC 승인 후 이 탭에서 이 폴더와 하위 폴더의 목록만 관리자 권한으로 조회합니다."));
        }
        // QMessageBox recalculates its fixed size on show. Keep a readable
        // content width in its layout rather than setting a transient minimum.
        if (auto* Layout = qobject_cast<QGridLayout*>(Dialog->layout()))
            Layout->addItem(new QSpacerItem(520, 0, QSizePolicy::Minimum, QSizePolicy::Minimum),
                Layout->rowCount(), 0, 1, Layout->columnCount());
        const QPointer<CFSModel> Guard(Model);
        connect(Model, &QObject::destroyed, Dialog, &QDialog::reject);
        connect(Dialog, &QDialog::finished, this, [this, Dialog, Elevate, Guard, Generation, Path](int) {
            if (!Guard || Guard->DirectoryGeneration() != Generation) return;
            const bool Retry = Dialog->clickedButton() == Dialog->button(QMessageBox::Retry);
            const bool ElevateListing = Elevate && Dialog->clickedButton() == Elevate;
            if (Retry || ElevateListing) Guard->RetryFailedNavigation(ElevateListing);
            else Guard->DismissNavigationError();
            // Restore focus after the modal window has finished hiding. Never
            // focus a different tab if navigation or tab closure superseded it.
            QTimer::singleShot(0, this, [this, Guard] {
                const auto Current = retrieveFocusState();
                if (Guard && Current && Current->Model == Guard) {
                    emit sig_NotifyPanelActivated();
                    SetFocusView(CurrentTabIndex());
                    // 목록 자리를 오류 화면이 덮고 있으면 키보드로 바로 회복하도록 주 단추에.
                    if (workspaceError_ && workspaceError_->isVisible() && workspaceError_->parentWidget() == ui.tabWidget)
                        workspaceError_->focusPrimaryAction(Qt::OtherFocusReason);
                }
            });
        });
        Dialog->open();
    });
    connect(Model, &CFSModel::sigRefreshCompleted, this, [this, Model] {
        const auto Where = Model->WorkspaceLocation();
        if (RemotePanel::IsRemote(Where) && !Model->HasPlaceholder()) {
            if (!Model->LastNavigationError()) {
                Model->setProperty("hc.remoteFailed", {});
                Model->setProperty("hc.remoteError", {});
                Model->setProperty("hc.remoteReceived", QTime::currentTime().toString("HH:mm"));
                Model->setProperty("hc.remoteReceivedAt", QTime::currentTime().toString("HH:mm:ss"));
                RemotePanel::Sessions::Shared().Set(RemotePanel::Id(Where), RemotePanel::State::Ready);
            }
        }
        for (const auto& Tab : vecTabStates) {
            if (Tab->Model != Model) continue;
            Tab->automaticSnapshot_ = Model->IsAutomaticRefresh();
            // 다시 읽었거나 이동하지 못해 잠근 폴더에 남았다. 다음에 떠날 때 새로 기억한다.
            if (Tab->lockKept_ && !Model->HasPlaceholder() && !awayFromLock(Tab)) Tab->lockKept_.reset();
            if (Tab->restoreSelection_ && !Model->LastNavigationError()) {
                if (Tab->restoreSearchGroups_) {
                    static_cast<CGridView*>(Tab->View)->RestoreGroupExpansion(Tab->searchGroups_);
                    Tab->searchGroups_ = {}; Tab->restoreSearchGroups_ = false;
                }
                static_cast<CGridView*>(Tab->View)->RestoreSelection(Tab->workspace_.selection_, Tab->workspace_.focus_);
                if (!Tab->searchScroll_.isEmpty()) {
                    static_cast<CGridView*>(Tab->View)->RestoreScrollState(Tab->searchScroll_); Tab->searchScroll_ = {};
                }
                Tab->restoreSelection_ = false;
            }
            // 원격 폴더를 여는 동안에는 새 탭이 이어받은 이전 폴더의 취소 신호가 먼저 올 수 있다.
            if (!Tab->revealName_.isEmpty() && !Model->IsLoading() && !Model->HasPlaceholder() && !Model->property("hc.restorePending").toBool()) {
                // 탭 전환 또는 재탐색 중 이전 목록에 있는 동명 항목에 커서를 두지 않는다.
                if (Model->LastNavigationError()) { Tab->revealName_.clear(); Tab->revealFolder_.clear(); }
                else finishReveal(Tab);
            }
            Tab->SelectedSize = 0; Tab->SelectedFileCount = Tab->SelectedDirectoryCount = 0;
            for (const auto& Index : static_cast<CGridView*>(Tab->View)->SelectedSourceIndexes()) {
                const auto Item = Model->GetFileInfo(Index);
                if (!Item || !Item->storageEntry_ || Item->Name_ == "..") continue;
                if (Item->storageEntry_->directory_) { ++Tab->SelectedDirectoryCount; Tab->SelectedSize += Item->directorySize_.value_or(0); }
                else { ++Tab->SelectedFileCount; Tab->SelectedSize += Item->storageEntry_->size_; }
            }
            break;
        }
        // SetPlaceholder emits completion before connecting the requested root.
        // Keep the history target until a successful directory publication;
        // failed requests leave the committed cursor unchanged and can retry.
        if (const auto Current = retrieveFocusState(); Current && Current->Model == Model) {
            refreshChromeTimer_.start(0);
            processVolumeStatusText(Model->GetRoot());
            // 목록은 이 신호를 받은 뒤에 커서를 되돌린다. 커서로 정하는 '복원' 단추는 그다음에 맞춘다.
            if (RecycleView()) QTimer::singleShot(0, this, &CmpPanel::syncRecycle);
        }
    });
}

void CmpPanel::bindSystemView(CViewT* Page)
{
    if (GitPanel::Page(Page)) git_->Bind(Page);
    if (auto* Book = BookPanel::Page(Page)) Book->Bind(this);
    connect(Page, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    if (auto* View = qobject_cast<CEnvironmentView*>(Page)) {
        const auto Refresh = [this, View] {
            if (retrieveFocusView() != View) return;
            processPanelStatusText(); ui.lblVolumeStatus->setText(View->SummaryText());
            emit sigNavigationStateChanged();
        };
        connect(View, &CEnvironmentView::sigSummaryChanged, this, Refresh);
        connect(View, &CEnvironmentView::sigCursorChanged, this, Refresh);
        connect(View, &CEnvironmentView::sigCommandRequested, this, &CmpPanel::sigEnvironmentCommandRequested);
    }
    if (auto* View = qobject_cast<CRegistryView*>(Page)) {
        const auto Refresh = [this, View] {
            if (retrieveFocusView() != View) return;
            processPanelStatusText(); ui.lblVolumeStatus->setText(View->SummaryText());
            emit sigNavigationStateChanged();
        };
        connect(View, &CRegistryView::sigSummaryChanged, this, Refresh);
        connect(View, &CRegistryView::sigCursorChanged, this, Refresh);
        connect(View, &CRegistryView::sigCommandRequested, this, &CmpPanel::sigRegistryCommandRequested);
    }
    if (auto* View = qobject_cast<CSystemView*>(Page)) {
        const auto Refresh = [this, View] {
            if( retrieveFocusView() != View )
                return;
            processPanelStatusText();
            ui.lblVolumeStatus->setText( View->SummaryText() );
        };
        connect( View, &CSystemView::sigSummaryChanged, this, Refresh );
        connect( View, &CSystemView::sigCursorChanged, this, Refresh );
    }
}

void CmpPanel::bindTagView(const TySpTabState& State)
{
    auto* View = static_cast<hc::tag::TagView*>(State->SystemView);
    auto* Native = static_cast<CFSModel*>(State->Model);
    auto* Grid = static_cast<CGridView*>(State->View);
    connect(View,&hc::tag::TagView::folderRequested,this,[this,View](const QString& Path) {
        if (TagEditor()==View) ChangeCurrentPath(Path,{});
    });
    connect(View,&hc::tag::TagView::selectionChanged,this,&CmpPanel::sigNavigationStateChanged);
    // 상세 화면의 '왼쪽 패널의 선택'에 쓴다. 자리가 바뀌면 메인 창이 고쳐 적는다.
    if (const auto* Set=CPanelSet::Owner(this)) {
        View->setProperty("fromLeft",Set->IndexOf(this)==0);
        View->setProperty("hc.place",Set->DisplayName(this));
    }
    const auto Locate=[Native](const QString& Path) {
        for (int I=0;I<Native->rowCount();++I) {
            const auto At=Native->index(I,0);
            const auto Item=Native->GetFileInfo(At);
            if (Item && Item->Name_!=".." && QDir::cleanPath(Native->GetFileFullPath(At))==Path) return At;
        }
        return QModelIndex{};
    };
    connect(View,&hc::tag::TagView::renameRequested,this,[View,Locate](const QString& Path,const QString& Name) {
        auto* Bridge=TyStCommandMgr::GetInstance()->Bridge();
        const auto At=Locate(Path);
        if (!Bridge || !At.isValid() || !Bridge->RunFrom(View, [&](CommandWindow*) { Bridge->RenameTagFile(View,At,Name); }))
            View->FinishRename(hc::ui::InlineRenameResult::Failed);
    });
    connect(View,&hc::tag::TagView::fileRequested,this,[this,View,Grid,Locate,Native](const QString& Action,const QStringList& Files,const QPoint& Point) {
        if (Files.isEmpty() || TagEditor()!=View) return;
        auto* Bridge=TyStCommandMgr::GetInstance()->Bridge();
        auto* Window = Bridge ? Bridge->For(View) : nullptr;
        if (!Window) return;
        CommandScope Scope(*Bridge, {Window});
        if (Action=="shell") Grid->OpenShellMenuAt(Files,Point);
        else if (Action=="properties") Bridge->ShowProperties(Files);
        else if (Action=="hc.file.batchRename") Bridge->PromptFileTools(true,Native->index(0,0),{},View);
        else if (Action=="reveal") {
            const auto At=Locate(Files.first());
            const auto Entry=At.isValid() ? Native->GetFileInfo(At) : nullptr;
            if (!Entry || !Entry->storageEntry_) return;
            const auto Focus=hc::workspace::SelectionKey(*Entry->storageEntry_);
            if (HideSystemView()) Grid->RestoreSelection({},Focus);
        }
    });
    View->ApplyColorScheme(TyStColorSchemeMgr::GetInstance()->Current());
    connect(View,&CViewT::sig_NotifyViewActivated,this,&CmpPanel::sig_NotifyPanelActivated);
    connect(View,&hc::tag::TagView::detailRequested,this,[this,View](bool On) {
        emit sigTagDetailRequested(View,On);
    });
    connect(View,&hc::tag::TagView::summaryChanged,this,[this,View] {
        if (retrieveFocusView()==View) processPanelStatusText();
    });
}

void CmpPanel::NotifyDriveRemoved(const QString& Root)
{
    if (Root.isEmpty()) return;
    const auto Saved = captureTabs(-1, true);
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        const auto Location = Saved.tabs_[Index].location_;
        if (Location.kind_ != hc::storage::LocatorKind::Local && Location.kind_ != hc::storage::LocatorKind::Archive) continue;
        if (!QDir::toNativeSeparators(QString::fromStdString(Location.root_)).startsWith(QDir::toNativeSeparators(Root), Qt::CaseInsensitive)) continue;
        const auto State = vecTabStates[Index]; State->workspace_ = Saved.tabs_[Index];
        if (!State->Model) continue;
        State->Model->setProperty("hc.restoreTicket", QUuid::createUuid().toString());
        State->Model->setProperty("hc.restorePending", false);
        static_cast<CFSModel*>(State->Model)->SetPlaceholder(Location, tr("드라이브가 제거되었습니다."));
    }
    ++capacityGeneration_;
    RefreshVolumeList(); updateWorkspaceStatus(); syncPanelChrome();
}

// 화면만 보이는 탭은 저장하지 않는다. 한 탭만 요청하면 그 탭 아래의 파일 위치를 돌려준다.
hc::workspace::PaneState CmpPanel::CaptureWorkspace(int OnlyTab) const
{
    auto Result = captureTabs(OnlyTab, OnlyTab >= 0);
    if (OnlyTab >= 0 || Result.tabs_.size() == vecTabStates.size()) return Result;
    const int Current = std::max(0, ui.tabWidget->currentIndex());
    // 앞에 있던 탭이 빠졌으면 그 탭을 연 파일 탭으로 돌아간다.
    const auto State = vecTabStates.value(Current);
    const bool Temporary = State && State->QuickView && State->QuickView->property("hc.book.preview").toBool();
    const auto Id = State && IsToolTab(Current) && (Temporary || (!Terminal(Current) && !Document(Current) && State->workspace_.provider_ != "hc.document"))
        ? State->toolFrom_ : State ? State->workspace_.id_ : QString{};
    Result.active_ = 0;
    for (int Index = 0; Index < Result.tabs_.size(); ++Index) if (Result.tabs_[Index].id_ == Id) Result.active_ = Index;
    return Result;
}

hc::workspace::PaneState CmpPanel::captureTabs(int OnlyTab, bool Tools) const
{
    hc::workspace::PaneState Result; Result.active_ = OnlyTab >= 0 ? 0 : std::max(0, ui.tabWidget->currentIndex());
    if (OnlyTab >= vecTabStates.size()) return Result;
    const int End = OnlyTab >= 0 ? OnlyTab + 1 : int(vecTabStates.size());
    for (int Index = qMax(0, OnlyTab); Index < End; ++Index) {
        const auto& State = vecTabStates[Index];
        if (OnlyTab < 0 && !Tools && State->QuickView && State->QuickView->property("hc.book.preview").toBool()) {
            continue;
        }
        if( const auto* Page = Document( Index ) )
        {
            auto Saved = State->workspace_;
            Page->Capture( Saved );
            const auto Kind = Saved.location_.kind_;
            // 원본 공급자를 다음 실행에도 찾을 수 있는 탭만 세션에 남긴다.
            if( Tools || OnlyTab >= 0 || ( Saved.location_.nesting_.empty()
                && ( Kind == hc::storage::LocatorKind::Local || Kind == hc::storage::LocatorKind::Smb ) ) )
                Result.tabs_.append( std::move( Saved ) );
            continue;
        }
        if (State->tool_ && !Tools) {
            // 화면만 보이는 탭 가운데 셸은 저장한다. 연결과 폴더, 붙인 이름만 적고 출력은 적지 않는다.
            if (State->pending_) Result.tabs_.append(State->workspace_);
            else if (const auto* Page = Terminal(Index)) {
                auto Shell = State->workspace_;
                Page->Capture(Shell, Shell.name_);
                Result.tabs_.append(std::move(Shell));
            }
            continue;
        }
        auto Tab = State->workspace_;
        if (!State->View || State->pending_) { Result.tabs_.append(std::move(Tab)); continue; }
        const auto Model = static_cast<CFSModel*>(State->Model);
        const auto View = static_cast<CGridView*>(State->View);
        if (State->searchOrigin_) {
            // 평면 상태는 저장하지 않는다. 평면 탭은 기준 폴더의 원래 상태(목록 모드 포함)로 저장한다.
            const auto Marks = Tab;
            Tab = *State->searchOrigin_;
            Tab.name_ = Marks.name_; Tab.color_ = Marks.color_; Tab.lock_ = Marks.lock_;
            if (!Model->IsFlatListing()) Tab.view_["listPresentation"] = View->CaptureWorkspaceView()["listPresentation"];
            Result.tabs_.append(std::move(Tab)); continue;
        }
        if (!State->pending_) {
            Tab.location_ = Model->WorkspaceLocation();
            if (Model->GetRoot() && Model->GetRoot()->property("hc.git.mount").isValid())
                Tab.location_ = {hc::storage::LocatorKind::Plugin, Model->GetRoot()->property("hc.git.mount").toString().toStdString()};
            if (!Model->GetRoot() && !Model->HasPlaceholder() && Tab.location_.root_.empty())
                Tab.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
            if (hc::git::IsGit(Tab.location_) || RemotePanel::IsRemote(Tab.location_)) {
                Tab.provider_.clear(); Tab.nativeRoot_.clear();
            } else if (Tab.location_.kind_ == hc::storage::LocatorKind::Plugin || Tab.location_.kind_ == hc::storage::LocatorKind::Archive) {
                Tab.provider_ = Model->property("hc.workspaceProvider").toString();
                Tab.nativeRoot_ = Model->property("hc.workspaceNativeRoot").toString();
                if (const auto Pack = dynamic_cast<nsHC::CFSPack*>(Model->GetRoot().get()); Pack && Pack->GetWCX())
                    for (const auto& Choice : TyStPlugInMgr::GetInstance()->RetrieveWCXByExts(QFileInfo(Pack->GetRoot()).suffix(), Pack->GetRoot()))
                        if (Choice.FileFullPath.compare(Pack->GetWCX()->PluginPath(), Qt::CaseInsensitive) == 0) { Tab.provider_ = Choice.hostManifest_; break; }
            } else { Tab.provider_.clear(); Tab.nativeRoot_.clear(); }
            if (!State->restoreSelection_) { Tab.selection_ = View->CaptureSelection(); Tab.focus_ = View->CaptureFocus(); }
        }
        if (Tab.location_.kind_ == hc::storage::LocatorKind::Plugin) {
            const auto Path = hc::workspace::PluginPath(Tab.location_);
            if (!Path.isEmpty()) Tab.location_.root_ = Path.toStdString();
        }
        git_->SaveColumns(Model, View);
        Tab.view_ = Model->property("hc.git.columns").toBool() ? Model->property("hc.git.originView").toJsonObject() : View->CaptureWorkspaceView();
        // 되살리는 중이라 아직 열지 못한 상세와 문서는 잃지 않는다.
        if (const auto Waiting = hc::workspace::DetailOf(State->workspace_); !Waiting.isEmpty()) hc::workspace::SetDetail(Tab, Waiting);
        hc::workspace::SetViewerSession(Tab, hc::workspace::ViewerSessionOf(State->workspace_));
        if (hc::git::IsGit(Tab.location_)) Tab.view_["gitDisplay"] = Model->property("hc.git.display").toJsonObject();
        else Tab.view_.remove("gitDisplay");
        // 시스템 보기는 파일 보기 설정 옆에 따로 둔다. 파일 위치·선택은 덮기 전 그대로 저장된다.
        if (const auto* System = qobject_cast<const CSystemView*>(State->SystemView)) Tab.view_["system"] = System->CaptureState();
        if (const auto* Book = BookPanel::Page(State->SystemView)) Tab.view_["system"] = Book->Capture();
        else if (const auto Page = GitPanel::Page(State->SystemView)) Tab.view_["system"] = git_->Capture(Page);
        else if (const auto* Tags=TagEditor(Index)) Tab.view_["system"]=Tags->CaptureView();
        else if (const auto* Environment = qobject_cast<const CEnvironmentView*>(State->SystemView)) Tab.view_["system"] = Environment->CaptureState();
        else if (const auto* Registry = qobject_cast<const CRegistryView*>(State->SystemView)) Tab.view_["system"] = Registry->CaptureState();
        Result.tabs_.append(std::move(Tab));
    }
    return Result;
}

void CmpPanel::RestoreWorkspace(const hc::workspace::PaneState& Pane, const QJsonObject& Defaults)
{
    if (Pane.tabs_.isEmpty() || Pane.tabs_.size() > TabLimit() || Pane.active_ < 0 || Pane.active_ >= Pane.tabs_.size()) return;
    // A preview temporarily replaces its grid in QTabWidget. Restore that grid
    // first so replacing a workspace also destroys its hidden model/watchers.
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        if (vecTabStates[Index]->QuickView && !CloseQuickView(Index)) return;
        if (vecTabStates[Index]->SystemView && !HideSystemView(Index)) return;
    }
    const QScopedValueRollback<bool> Restoring(restoringTabs_, true);
    workspaceRestored_ = true; workspaceDefaults_ = Defaults;
    { QSignalBlocker Blocker(ui.tabWidget);
      // Removing a focused tab synchronously emits application focus events.
      // Retire all old state pointers before deleting any grid: the main window
      // updates both panels' appearance from that event filter.
      vecTabStates.clear();
      while (ui.tabWidget->count()) { auto* Widget = ui.tabWidget->widget(0); ui.tabWidget->removeTab(0); delete Widget; } }
    {
        QSignalBlocker Blocker(ui.tabWidget);
        for (const auto& Tab : Pane.tabs_) {
            auto State = std::make_shared<TyTabState>(); State->Index = vecTabStates.size();
            State->workspace_ = Tab; State->pending_ = true; State->restoreSelection_ = true;
            prepareTerminal(State);
            prepareDocument( State );
            vecTabStates.append(State);
            ui.tabWidget->addTab(new QWidget(this), RemotePanel::StoredPath(Tab.location_));
            applyPendingTitle(State->Index);
        }
    }
    { QSignalBlocker Blocker(ui.tabWidget); ui.tabWidget->setCurrentIndex(Pane.active_); }
    on_tabWidget_currentChanged(Pane.active_);
}

void CmpPanel::restoreTab(int Index)
{
    if (Index < 0 || Index >= vecTabStates.size()) return;
    materializeTab(Index);
    if( vecTabStates[Index]->workspace_.provider_ == "hc.document" ) { restoreDocument( Index ); return; }
    if (vecTabStates[Index]->tool_) { restoreTerminal(Index); return; }
    const auto State = vecTabStates[Index]; State->pending_ = false;
    State->lockTarget_.clear();
    State->lockSettling_ = State->workspace_.lock_.kind_ != hc::workspace::TabLockKind::None && hc::workspace::SamePlace(State->workspace_.location_, State->workspace_.lock_.location_);
    if (State->lockSettling_) State->lockKept_.reset();
    const bool WasFlat = static_cast<CFSModel*>(State->Model)->IsFlatListing();
    static_cast<CFSModel*>(State->Model)->StopEverythingSearch(true); static_cast<CFSModel*>(State->Model)->StopFlatListing(true);
    if (WasFlat) static_cast<CFSModel*>(State->Model)->DiscardResultRows();
    State->searchOrigin_.reset();
    static_cast<CGridView*>(State->View)->SetEverythingPresentation(false); static_cast<CGridView*>(State->View)->SetFlatPresentation(false);
    static_cast<CGridView*>(State->View)->ClearFlatProfile();
    if (hc::git::IsGit(State->workspace_.location_)) {
        git_->Navigate(Index, QString::fromStdString(State->workspace_.location_.root_));
        return;
    }
    // Reuse discovered volumes, retaining their cached labels and capabilities
    // without another filesystem-information query during workspace restore.
    nsHC::TySpFileSystem Native;
    const auto Path = RemotePanel::HistoryText(State->workspace_.location_);
    for (int Volume = 0; Volume < ui.cbxVolume->count(); ++Volume) {
        const auto Fs = ui.cbxVolume->itemData(Volume).value<nsHC::TySpFileSystem>();
        if (Fs && !Fs->GetRoot().isEmpty() && Path.startsWith(Fs->GetRoot(), Qt::CaseInsensitive)) { Native = Fs; break; }
    }
    // Do not accept edits on the old rows after the navigation prompt has
    // succeeded. A placeholder and the final listing can arrive separately.
    if (auto* Tags=TagEditor(Index)) emit Tags->navigating(true);
    RestoreWorkspaceLocation(static_cast<CFSModel*>(State->Model), State->workspace_, Native);
    if (auto* Tags=TagEditor(Index)) emit Tags->reloadRequested();
}

void CmpPanel::updateWorkspaceStatus()
{
    updateNavigationProgress();
    if (workspaceError_) workspaceError_->setProperty("hc.invalidAddress", {});
    if (remoteError_ && showRemoteStatus()) {
        workspaceError_->setVisible(false);
        processPanelStatusText();
        applyFailureChrome();
        return;
    }
    if (!workspaceError_ || ui.tabWidget->currentIndex() < 0 || ui.tabWidget->currentIndex() >= vecTabStates.size()) return;
    if (IsToolTab() || (vecTabStates[ui.tabWidget->currentIndex()]->SystemView && !TagEditor()) || (qobject_cast<CRegistryDetailView*>(vecTabStates[ui.tabWidget->currentIndex()]->QuickView) || qobject_cast<CEnvironmentDetailView*>(vecTabStates[ui.tabWidget->currentIndex()]->QuickView))) {
        // 숨은 파일 목록의 탐색 오류는 시스템 보기 위에 띄우지 않는다.
        workspaceError_->setVisible(false);
        processPanelStatusText(); applyFailureChrome(); return;
    }
    const auto Model = static_cast<CFSModel*>(vecTabStates[ui.tabWidget->currentIndex()]->Model);
    if (!Model) return;
    const auto Location = Model->WorkspaceLocation();
    int Volume = -1;
    if (Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb || Location.kind_ == hc::storage::LocatorKind::Archive) {
        const auto Path = QDir::toNativeSeparators(QString::fromStdString(Location.root_));
        for (int Index = 0; Index < ui.cbxVolume->count(); ++Index) {
            const auto Fs = ui.cbxVolume->itemData(Index).value<nsHC::TySpFileSystem>();
            if (Fs && !Fs->GetRoot().isEmpty() && Path.startsWith(Fs->GetRoot(), Qt::CaseInsensitive)) { Volume = Index; break; }
        }
    }
    if (ui.cbxVolume->currentIndex() != Volume) {
        QSignalBlocker Blocker(ui.cbxVolume); ui.cbxVolume->setCurrentIndex(Volume);
        ui.lblVolumeStatus->setText(Model->GetRoot() ? QDir::toNativeSeparators(Model->GetRoot()->GetRoot()) : QString{});
    }
    const auto Error = Model->LastNavigationError();
    if (!Error) { workspaceError_->setVisible(false); processPanelStatusText(); applyFailureChrome(); return; }
    // 오류 화면(Carbon 시안 er-01..04): 폴더 오류는 목록 자리를 덮는 빈 상태, 파일(압축 · 컨테이너)로 열다 실패해
    // 이 폴더에 머물면 목록 위 알림 띠. 대체 목록('..' 한 줄)이 있으면 실패한 위치에 있는 것이다.
    auto& Tab = *vecTabStates[ui.tabWidget->currentIndex()];
    const bool Fallback = Model->HasNavigationFallback() || Model->HasPlaceholder();
    const auto Here = RemotePanel::StoredPath(Location);
    const auto Failed = Fallback || Tab.failedPath_.isEmpty() ? Here : Tab.failedPath_;
    const bool File = !Fallback && Tab.failedFile_;
    auto Screen = RemotePanel::IsRemote(Failed) ? RemotePanel::FolderScreen(*Error, Failed, File, ConnectionProfiles())
        : hc::ui::DescribeNavigationScreen(*Error, Failed, File);
    // 영향 줄(시안 er-01): 로컬 고정 드라이브에서 상위 폴더가 실제로 있으면 그 이름을 알린다. 네트워크 · 이동식 · 원격 경로는
    // 확인하지 않는다(응답 없는 장치에서 UI 가 멈추지 않게). 같은 실패는 한 번만 확인한다.
    if (Screen.kind_ == hc::ui::ErrorKind::NotFound && !File && !Screen.network_) {
        if (Tab.parentCheckedFor_ != Failed) {
            Tab.parentCheckedFor_ = Failed; Tab.parentOpenName_.clear();
            const auto NativeFailed = QDir::toNativeSeparators(Failed);
            const auto ParentFolder = QFileInfo(QDir::fromNativeSeparators(Failed)).path();
            if (NativeFailed.size() >= 3 && NativeFailed[0].isLetter() && NativeFailed[1] == u':' && !ParentFolder.isEmpty() && ParentFolder != ".") {
                const auto Root = NativeFailed.left(3);
                const auto Type = GetDriveTypeW(reinterpret_cast<LPCWSTR>(Root.utf16()));
                if ((Type == DRIVE_FIXED || Type == DRIVE_RAMDISK) && QDir::toNativeSeparators(ParentFolder) != NativeFailed && QFileInfo(ParentFolder).isDir()) {
                    const auto Name = QFileInfo(ParentFolder).fileName();
                    Tab.parentOpenName_ = Name.isEmpty() ? QDir::toNativeSeparators(ParentFolder) : Name;
                }
            }
        }
        if (!Tab.parentOpenName_.isEmpty()) Screen.impact_ = hc::ui::ParentOpenImpact(Tab.parentOpenName_);
    }
    hc::ui::ApplyErrorScreen(workspaceError_, Screen);
    const auto Native = QDir::toNativeSeparators(Failed);
    const bool Remote = Native.startsWith(QLatin1String("\\\\")) || RemotePanel::IsRemote(Failed);
    const bool Elevate = Error->category_ == hc::storage::ErrorCategory::AccessDenied && !Remote && !File && !hc::permissions::Elevated()
        && hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["allowElevation"].toBool(hc::defaults::DefaultValue("options/allowElevation").toBool());
    const auto ParentPath = QFileInfo(QDir::fromNativeSeparators(Failed)).path();
    const bool HasParent = !File && !Screen.network_ && (Fallback || (!ParentPath.isEmpty() && ParentPath != "." && QDir::toNativeSeparators(ParentPath) != Native));
    auto* Parent = workspaceError_->action("parent"); auto* Back = workspaceError_->action("back"); auto* Elevated = workspaceError_->action("elevate");
    Parent->setVisible(HasParent); Back->setVisible(!Fallback && !File); Elevated->setVisible(Elevate);
    retry_->setVisible(true);
    retry_->setEnabled(!Model->property("hc.restorePending").toBool());
    // 주 단추 = 가장 가능성 높은 회복: 네트워크 · 취소 · 파일 오류는 다시 시도, 없음 · 권한은 상위 폴더로.
    const bool RetryFirst = Screen.network_ || File || Screen.kind_ == hc::ui::ErrorKind::Cancelled || !HasParent;
    Parent->setRole(RetryFirst ? fm::ui::Button::Normal : fm::ui::Button::Primary);
    static_cast<fm::ui::Button*>(retry_)->setRole(RetryFirst && !File ? fm::ui::Button::Primary : fm::ui::Button::Subtle);
    workspaceError_->setActionOrder(RetryFirst ? QStringList{"retry", "parent", "elevate", "back"} : QStringList{"parent", "elevate", "back", "retry"});
    placeError(workspaceError_, !File);
    processPanelStatusText();
    applyFailureChrome();
}

CmpPanel::NavigationFailureView CmpPanel::navigationFailure(int Index)
{
    NavigationFailureView View;
    if (Index < 0 || Index >= vecTabStates.size()) return View;
    const auto& Tab = *vecTabStates[Index];
    if (Tab.tool_ || (Tab.SystemView && !TagEditor(Index)) || qobject_cast<CRegistryDetailView*>(Tab.QuickView) || qobject_cast<CEnvironmentDetailView*>(Tab.QuickView)) return View;
    auto* Model = static_cast<CFSModel*>(Tab.Model);
    if (!Model || !Model->LastNavigationError()) return View;
    View.fallback_ = Model->HasNavigationFallback() || Model->HasPlaceholder();
    View.inline_ = !View.fallback_ && Tab.failedFile_;
    View.page_ = !View.inline_;
    const auto Here = RemotePanel::StoredPath(Model->WorkspaceLocation());
    // 연결 문제는 경로가 틀린 것이 아니므로 경로 줄과 탭 제목을 바꾸지 않는다. 상태는 점과 글자가 알린다.
    const bool Remote = RemotePanel::IsRemote(Model->WorkspaceLocation());
    if (Remote && (Model->HasPlaceholder() || RemotePanel::Dropped(QString::fromStdString(Model->LastNavigationError()->code_)))) return {};
    if (Remote || RemotePanel::IsRemote(Tab.failedPath_)) {
        View.path_ = View.fallback_ || Tab.failedPath_.isEmpty() ? Here : Tab.failedPath_;
        const auto At = RemotePanel::ParsePath(View.path_);
        View.title_ = At ? RemotePanel::TabText(*At, ConnectionProfiles()) : View.path_;
        if (!View.fallback_) View.previous_ = RemotePanel::Label(Model->WorkspaceLocation(), ConnectionProfiles());
        return View;
    }
    View.path_ = QDir::toNativeSeparators(View.fallback_ || Tab.failedPath_.isEmpty() ? Here : Tab.failedPath_);
    const auto Name = QFileInfo(QDir::fromNativeSeparators(View.path_)).fileName();
    View.title_ = Name.isEmpty() ? View.path_ : Name;
    if (!View.fallback_) View.previous_ = QDir::toNativeSeparators(Here);
    return View;
}

void CmpPanel::applyFailureChrome()
{
    // 시안 er-01..03: 모델은 이전 위치에 둔 채(명령줄 프롬프트 = 이전 위치) 경로 막대 · 탭 제목만 실패한 대상으로 보인다.
    // 오류가 닫히거나 다른 탭 · 다른 이동이면 평소 표시(syncPanelChrome)로 돌아간다.
    if (!path_ || !tabs_) return;
    auto* Bar = tabs_->tabBar();
    for (int Index = 0; Index < vecTabStates.size() && Index < Bar->count(); ++Index) {
        const auto Failure = navigationFailure(Index);
        if (qobject_cast<const CQuickView*>(vecTabStates[Index]->QuickView)) continue;
        const auto Text = Failure.page_ && !Failure.fallback_ && vecTabStates[Index]->workspace_.name_.isEmpty() ? Failure.title_ : tabCaption(Index);
        if (Bar->tabText(Index) != Text) { QSignalBlocker Blocker(Bar); Bar->setTabText(Index, Text); }
    }
    const auto Failure = navigationFailure(ui.tabWidget->currentIndex());
    const bool Shown = Failure.page_ && !Failure.fallback_;
    if (Failure.page_) {
        if (Shown) path_->setFullPath(Failure.path_);
        path_->setTailError(true, tr("열지 못한 위치"));
    } else path_->setTailError(false);
    // 실패한 경로를 보이다가 그만 보이게 되면 평소 경로(보관 · 평면 · 검색 표시 포함)로 되돌린다.
    if (failureChromeShown_ && !Shown) { failureChromeShown_ = false; syncPanelChrome(); return; }
    failureChromeShown_ = Shown;
}

void CmpPanel::placeError(fm::ui::ErrorPanel* Panel, bool Page)
{
    // 빈 상태는 목록(탭 페이지) 위를 덮는다 — 목록은 그대로 두어 키보드 · 자동화가 '..' 행을 계속 쓸 수 있다.
    if (Page) {
        if (Panel->parentWidget() != ui.tabWidget) {
            ui.verticalLayout->removeWidget(Panel);
            Panel->setParent(ui.tabWidget);
        }
        Panel->setPlacement(fm::ui::ErrorPanel::Page);
        Panel->setGeometry(ui.tabWidget->rect());
        Panel->raise();
    } else {
        if (Panel->parentWidget() == ui.tabWidget) Panel->setParent(this);
        if (ui.verticalLayout->indexOf(Panel) < 0) {
            const int At = ui.verticalLayout->indexOf(ui.tabWidget);
            ui.verticalLayout->insertWidget(At >= 0 ? At : 3, Panel);
        }
        Panel->setPlacement(fm::ui::ErrorPanel::Inline);
    }
    Panel->setVisible(true);
}

void CmpPanel::workspaceErrorAction(const QString& Id)
{
    if (workspaceError_->property("hc.invalidAddress").toBool()) {
        updateWorkspaceStatus();
        return;
    }
    const int Index = ui.tabWidget->currentIndex();
    if (Index < 0 || Index >= vecTabStates.size() || !vecTabStates[Index]->Model) return;
    const auto State = vecTabStates[Index];
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (Id == "retry") {
        // 실패한 이동을 다시(대화상자의 다시 시도와 같다). 자리 표시(드라이브 분리 · 복원 대기)는 원본을 다시 읽는다.
        if (Model->HasPlaceholder() || !Model->RetryFailedNavigation()) RefreshSource(Index);
    } else if (Id == "elevate") {
        Model->RetryFailedNavigation(true);
    } else if (Id == "back") {
        // 이전 위치(남아 있는 목록)로 — 대화상자의 취소와 같다.
        Model->DismissNavigationError();
    } else if (Id == "parent") {
        // 실패한 위치에 있으면(대체 목록) '..' 행 · 상위 폴더 명령과 같고, 이전 폴더에 머물렀으면 실패한 폴더의 상위로.
        const auto Failed = State->failedPath_;
        if (Model->HasNavigationFallback() || Model->HasPlaceholder() || Failed.isEmpty()) Model->ChangeDirectory("..");
        else if (RemotePanel::IsRemote(Failed)) {
            const auto At = RemotePanel::ParsePath(Failed);
            if (const auto Up = At ? RemotePanel::Up(*At) : std::nullopt) ChangeCurrentPath(RemotePanel::Path(*Up), {});
        }
        else ChangeCurrentPath(QDir::toNativeSeparators(QFileInfo(QDir::fromNativeSeparators(Failed)).path()), {});
    }
}


void CmpPanel::PrevTab() { stepTab(-1); }
void CmpPanel::NextTab() { stepTab(1); }

void CmpPanel::CloseTab()
{
    const int Current = CurrentTabIndex();
    if (IsToolTab(Current)) { RequestCloseTab(Current); return; }
    if (const auto* View = GetFocusView(Current); View && View->GetViewMode() == CViewT::VM_DETAIL) {
        if (CloseQuickView(Current)) {
            syncPanelChrome();
            processPanelStatusText();
            processVolumeStatusText({});
            SetFocusView(Current);
        }
        return;
    }
    // 하나뿐인 탭은 닫지 않는다. 그 탭을 덮은 프로세스·서비스 보기만 걷어 파일 목록으로 돌아간다.
    if( ui.tabWidget->count() == 1 && HasSystemToolView() ) { HideSystemView(); return; }
    RequestCloseTab( ui.tabWidget->currentIndex() );
}

bool CmpPanel::closeTabAt(int Current, const hc::ui::UnsavedItems* Confirmed)
{
    // 마지막 탭은 닫지 않는다. 화면만 보이는 탭이 옆에 있어도 마지막 파일 탭은 남긴다.
    if (!CanCloseTab(Current)) return false;
    const bool Doc = isDocument( Current );
    if( Doc && !Confirmed && !closeDocument( Current ) ) return false;
    // 셸만 되살린 패널이다. 셸을 닫으면 그 폴더의 탭이 남는다.
    if (vecTabStates.size() == 1) addFolderTab(false);
    const bool Tool = vecTabStates[Current]->tool_;
    const bool Front = Current == ui.tabWidget->currentIndex();
    const bool Temporary = Doc && Document(Current) && Document(Current)->property("hc.book.preview").toBool();
    auto Kept = CaptureWorkspace(Current).tabs_.value(0);
    if( Doc ) ForgetDocument( Kept );
    if( Doc && Confirmed ) retireDocument( Current, *Confirmed );
    auto ActiveId = vecTabStates[ui.tabWidget->currentIndex()]->workspace_.id_;
    if (Tool) {
        // 먼저 묻는다. 취소하면 보이던 탭 그대로다.
        if ((!Doc || vecTabStates[Current]->QuickView) && !CloseQuickView(Current)) { ui.tabWidget->setCurrentIndex(Current); syncPanelChrome(); return false; }
        if (ActiveId == vecTabStates[Current]->workspace_.id_) ActiveId = vecTabStates[Current]->toolFrom_;
    }
    { QSignalBlocker Blocker(ui.tabWidget); ui.tabWidget->setCurrentIndex(Current); }
    // Restore the original grid before deleting a preview tab so neither its
    // hidden model nor an active viewer session survives tab closure.
    if (!Doc && vecTabStates[Current]->QuickView && !CloseQuickView(Current)) return false;
    if (vecTabStates[Current]->SystemView && !HideSystemView(Current)) {
        for (int I=0;I<vecTabStates.size();++I) if (vecTabStates[I]->workspace_.id_==ActiveId) ui.tabWidget->setCurrentIndex(I);
        return false;
    }
    const auto Closing = ui.tabWidget->widget(Current);
    {
        QSignalBlocker Blocker(ui.tabWidget);
        ui.tabWidget->removeTab(Current);
        vecTabStates.removeAt(Current);
        renumberTabs();
        // 도구 탭은 그 도구를 연 탭으로 돌아간다. 폴더 탭은 설정을 따른다.
        int Active = FindTab(ActiveId);
        if (Active < 0) Active = Front && !Tool ? tabAfterClose(Current) : std::min(Current, ui.tabWidget->count() - 1);
        ui.tabWidget->setCurrentIndex(Active);
    }
    delete Closing;
    on_tabWidget_currentChanged(ui.tabWidget->currentIndex());
    SetFocusView(ui.tabWidget->currentIndex());
    if (!Temporary && (!Tool || Doc)) emit sigTabClosed(Kept, Current);
    return true;
}

int CmpPanel::CurrentTabIndex() const
{
    return retrieveCurrentIndex();
}

void CmpPanel::SetFocusView( int TabIndex )
{
    auto View = retrieveFocusView();

    if( View == nullptr )
        return;

    // 목록 자리를 덮은 오류 화면(빈 상태)이면 그 아래 목록 대신 주 단추가 키보드를 받는다 — 패널 전환(Tab)으로
    // 들어와도 보이는 곳에 포커스가 있다. 보이지 않는 목록에 두지 않는다.
    if (View->GetViewMode() == CViewT::VM_GRID && TabIndex == ui.tabWidget->currentIndex() && workspaceError_
        && workspaceError_->isVisible() && workspaceError_->parentWidget() == ui.tabWidget
        && workspaceError_->focusPrimaryAction(Qt::TabFocusReason)) return;
    if( View->GetViewMode() == CViewT::VM_GRID || View->GetViewMode() == CViewT::VM_SYSTEM || View->GetViewMode() == CViewT::VM_QUICK
        || View->GetViewMode() == CViewT::VM_DETAIL || View->GetViewMode() == CViewT::VM_TERMINAL
        // 책을 읽는 탭은 패널 이동 키를 본체로 돌려주므로 키보드를 넘겨도 돌아올 수 있다.
        || ( Document() && Document() == View && Document()->book_ ) )
        View->EnsureKeyboardFocusOnView();
}

int CmpPanel::fileTabCount() const
{
    return int(std::ranges::count_if(vecTabStates, [](const auto& State) { return !State->tool_; }));
}

bool CmpPanel::IsToolTab(int TabIndex) const
{
    if (TabIndex < 0) TabIndex = CurrentTabIndex();
    return TabIndex >= 0 && TabIndex < vecTabStates.size() && vecTabStates[TabIndex]->tool_;
}

int CmpPanel::ToolTab(const CViewT* Page) const
{
    for (int Index = 0; Page && Index < vecTabStates.size(); ++Index)
        if (vecTabStates[Index]->tool_ && vecTabStates[Index]->QuickView == Page) return Index;
    return -1;
}

int CmpPanel::OpenToolTab(CViewT* Page, const QString& Title)
{
    const auto From = retrieveFocusState();
    const int Before = TabCount();
    // 같은 폴더의 파일 탭을 만들고 그 위를 덮는다. 이 패널을 대상으로 하는 복사·이동은 지금 폴더를 그대로 쓴다.
    if (Page) AddTab();
    if (TabCount() == Before) return -1;
    const int Index = CurrentTabIndex();
    const auto State = vecTabStates[Index];
    State->tool_ = true;
    State->toolFrom_ = !From ? QString{} : From->tool_ ? From->toolFrom_ : From->workspace_.id_;
    State->QuickView = Page;
    Page->ApplyColorScheme(TyStColorSchemeMgr::GetInstance()->Current());
    connect(Page, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    replacePage(Index, Page);
    ui.tabWidget->setTabText(Index, Title); ui.tabWidget->setTabToolTip(Index, Title);
    updateWorkspaceStatus(); syncPanelChrome(); processPanelStatusText(); processVolumeStatusText({});
    return Index;
}

bool CmpPanel::CloseToolTab(const CViewT* Page)
{
    const int Index = ToolTab(Page);
    if (Index < 0) return true;
    const int Before = TabCount();
    closeTabAt(Index);
    return TabCount() < Before;
}

int CmpPanel::UseFileTab()
{
    const int Current = CurrentTabIndex();
    if (!IsToolTab(Current)) return Current;
    int Next = -1;
    for (int Index = 0; Index < vecTabStates.size(); ++Index)
        if (!vecTabStates[Index]->tool_ && (Next < 0 || vecTabStates[Index]->workspace_.id_ == vecTabStates[Current]->toolFrom_)) Next = Index;
    if (Next >= 0) ui.tabWidget->setCurrentIndex(Next);
    else addFolderTab(true);
    return CurrentTabIndex();
}

CFSModel* CmpPanel::FolderModel() const
{
    CFSModel* Covered = nullptr;
    for (const auto& Id : RecentTabs()) {
        const auto State = vecTabStates.value(FindTab(Id));
        if (!State || State->tool_ || State->pending_ || !State->Model) continue;
        auto* Model = static_cast<CFSModel*>(State->Model);
        if (!State->SystemView) return Model;
        if (!Covered) Covered = Model;
    }
    return Covered;
}

void CmpPanel::SetBottomPane(QWidget* Pane)
{
    if (bottomPane_ == Pane) return;
    if (bottomPane_) { ui.verticalLayout->removeWidget(bottomPane_); bottomPane_->hide(); bottomPane_->setParent(nullptr); }
    bottomPane_ = Pane;
    if (Pane) { ui.verticalLayout->insertWidget(ui.verticalLayout->indexOf(ui.tabWidget) + 1, Pane); Pane->show(); }
    else SetPaneStatus({});
}

void CmpPanel::SetPaneStatus(const QString& Text)
{
    if (std::exchange(paneStatus_, Text) != Text) processPanelStatusText();
}

CViewT* CmpPanel::GetFocusView( int TabIndex ) const
{
    if( TabIndex < 0 || TabIndex >= vecTabStates.size() )
        return {};

    const auto& State = vecTabStates.value( TabIndex );
    if( State->QuickView != nullptr )
        return State->QuickView;
    if( State->SystemView != nullptr )
        return State->SystemView;

    return State->View;
}

void CmpPanel::replacePage( int Index, QWidget* Page )
{
    if( Index < 0 || Index >= ui.tabWidget->count() || ui.tabWidget->widget( Index ) == Page )
        return;
    QSignalBlocker Blocker( ui.tabWidget );
    const int Current = ui.tabWidget->currentIndex();
    const auto Title = ui.tabWidget->tabText( Index );
    const auto Tip = ui.tabWidget->tabToolTip( Index );
    ui.tabWidget->removeTab( Index );
    ui.tabWidget->insertTab( Index, Page, Title );
    ui.tabWidget->setTabToolTip( Index, Tip );
    ui.tabWidget->setCurrentIndex( Current );
    emit sigContentChanged();
}

CSystemView* CmpPanel::SystemView( int TabIndex ) const
{
    if( TabIndex < 0 ) TabIndex = ui.tabWidget->currentIndex();
    if( TabIndex < 0 || TabIndex >= vecTabStates.size() )
        return nullptr;
    return qobject_cast<CSystemView*>( vecTabStates[TabIndex]->SystemView );
}

int CmpPanel::FindSystemTab( int Kind ) const
{
    for( int Index = 0; Index < vecTabStates.size(); ++Index )
        if( const auto* View = qobject_cast<const CSystemView*>( vecTabStates[Index]->SystemView ); View && int( View->ViewKind() ) == Kind )
            return Index;
    return -1;
}

CEnvironmentView* CmpPanel::EnvironmentView(int TabIndex) const
{
    if (TabIndex < 0) TabIndex = ui.tabWidget->currentIndex();
    return TabIndex >= 0 && TabIndex < vecTabStates.size() ? qobject_cast<CEnvironmentView*>(vecTabStates[TabIndex]->SystemView) : nullptr;
}
CRegistryView* CmpPanel::RegistryView(int TabIndex) const
{
    if (TabIndex < 0) TabIndex = ui.tabWidget->currentIndex();
    return TabIndex >= 0 && TabIndex < vecTabStates.size() ? qobject_cast<CRegistryView*>(vecTabStates[TabIndex]->SystemView) : nullptr;
}
bool CmpPanel::HasSystemToolView(int TabIndex) const
{
    if (TabIndex < 0) TabIndex = ui.tabWidget->currentIndex();
    return TabIndex >= 0 && TabIndex < vecTabStates.size() && vecTabStates[TabIndex]->SystemView;
}
CEnvironmentView* CmpPanel::ShowEnvironmentView()
{
    const int Index = UseFileTab();
    if (Index < 0 || Index >= vecTabStates.size()) return nullptr;
    materializeTab(Index); const auto State = vecTabStates[Index];
    if (State->QuickView && !CloseQuickView(Index)) return nullptr;
    if (auto* Existing = EnvironmentView(Index)) {
        if (!restoringSystem_) { emit sig_NotifyPanelActivated(); SetFocusView(Index); }
        return Existing;
    }
    if (State->SystemView && !HideSystemView(Index)) return nullptr;
    StopEverythingSearch(false);
    auto* View = new CEnvironmentView; View->SetPanelActive(activePanel_);
    bindSystemView(View);
    State->SystemView = View; replacePage(Index, View); applySystemTitle(Index);
    syncPanelChrome(); processPanelStatusText(); processVolumeStatusText({});
    if (!restoringSystem_) { emit sig_NotifyPanelActivated(); SetFocusView(Index); emit sigViewSettingsChanged(); }
    return View;
}

CRegistryView* CmpPanel::ShowRegistryView()
{
    const int Index = UseFileTab();
    if (Index < 0 || Index >= vecTabStates.size()) return nullptr;
    materializeTab(Index); const auto State = vecTabStates[Index];
    if (State->QuickView && !CloseQuickView(Index)) return nullptr;
    if (auto* Existing = RegistryView(Index)) {
        if (!restoringSystem_) { emit sig_NotifyPanelActivated(); SetFocusView(Index); }
        return Existing;
    }
    if (State->SystemView && !HideSystemView(Index)) return nullptr;
    StopEverythingSearch(false);
    auto* View = new CRegistryView; View->SetPanelActive(activePanel_);
    bindSystemView(View);
    State->SystemView = View; replacePage(Index, View); applySystemTitle(Index);
    syncPanelChrome(); processPanelStatusText(); processVolumeStatusText({});
    if (!restoringSystem_) { emit sig_NotifyPanelActivated(); SetFocusView(Index); emit sigViewSettingsChanged(); }
    return View;
}

void CmpPanel::applySystemTitle( int Index )
{
    const auto Notify = qScopeGuard( [ this ] { emit sigTitleChanged(); } );
    if (git_ && git_->ApplyTitle(Index)) return;
    if (const auto* Book = BookPanel::Page(vecTabStates[Index]->SystemView)) {
        const auto Title = BookPanel::Label(Book->Kind());
        if (ui.tabWidget->tabText(Index) != Title) ui.tabWidget->setTabText(Index,Title);
        ui.tabWidget->setTabToolTip(Index,Title);
        return;
    }
    // 고치는 동안에는 그 값의 이름을 보인다. 저장하지 않았다는 표시는 tabCaption 이 붙인다.
    const auto Edited = draftTitle(Index).value_or(QString{});
    if (const auto* Detail = qobject_cast<const CRegistryDetailView*>(GetFocusView(Index))) {
        const auto Title = Edited.isEmpty() ? tr("레지스트리 상세") : Edited;
        const auto Tip = Detail->Location() ? Detail->Location()->Path() : tr("레지스트리 상세");
        if (ui.tabWidget->tabText(Index) != Title) ui.tabWidget->setTabText(Index, Title);
        if (ui.tabWidget->tabToolTip(Index) != Tip) ui.tabWidget->setTabToolTip(Index, Tip);
        return;
    }
    if (qobject_cast<const CEnvironmentDetailView*>(GetFocusView(Index))) {
        const auto Tip = tr("환경 변수 상세");
        const auto Title = Edited.isEmpty() ? Tip : Edited;
        if (ui.tabWidget->tabText(Index) != Title) ui.tabWidget->setTabText(Index, Title);
        if (ui.tabWidget->tabToolTip(Index) != Tip) ui.tabWidget->setTabToolTip(Index, Tip);
        return;
    }
    if (const auto* Environment = EnvironmentView(Index)) {
        if (ui.tabWidget->tabText(Index) != tr("환경 변수")) ui.tabWidget->setTabText(Index, tr("환경 변수"));
        if (ui.tabWidget->tabToolTip(Index) != Environment->PathText()) ui.tabWidget->setTabToolTip(Index, Environment->PathText());
        return;
    }
    if (const auto* Registry = RegistryView(Index)) {
        // 탭은 지금 키의 이름이다. 뿌리에서는 도구 이름을 쓴다.
        const auto Key = Registry->KeyName();
        const auto Title = Key.isEmpty() ? tr("레지스트리") : Key;
        if (ui.tabWidget->tabText(Index) != Title) ui.tabWidget->setTabText(Index, Title);
        if (ui.tabWidget->tabToolTip(Index) != Registry->PathText()) ui.tabWidget->setTabToolTip(Index, Registry->PathText());
        return;
    }
    const auto* View = SystemView( Index );
    if( !View )
        return;
    // 표본마다 불리므로 바뀔 때만 넣는다(탭 글자를 넣으면 탭 막대를 다시 배치한다).
    const auto Title = View->ViewKind() == CSystemView::Kind::Processes ? tr( "프로세스" ) : tr( "서비스" );
    if( ui.tabWidget->tabText( Index ) != Title ) ui.tabWidget->setTabText( Index, Title );
    const auto Tip = View->PathText();
    if( ui.tabWidget->tabToolTip( Index ) != Tip ) ui.tabWidget->setTabToolTip( Index, Tip );
}

// 되살렸지만 아직 열지 않은 탭이 열 도구의 종류. 도구가 아니거나 이미 연 탭이면 비어 있다.
QString CmpPanel::pendingSystemKind(int Index) const
{
    const auto State = vecTabStates.value(Index);
    if (!State || !State->pending_) return {};
    // []로 읽으면 없는 키가 생겨 저장할 상태가 바뀐다.
    const auto Kind = State->workspace_.view_.value("system").toObject().value("kind").toString();
    if (Kind == "tag") return hc::tag::TagView::Enabled() ? Kind : QString{};
    if (BookPanel::IsBook(Kind)) return Kind;
    return QStringList{"processes", "services", "environment", "registry", "git"}.contains(Kind) ? Kind : QString{};
}

// 뷰와 모델은 탭을 고를 때 만든다. 그전에도 열었을 때와 같은 이름을 보인다.
// 저장된 글자만 보고 정한다. 끊긴 네트워크 위치에 묻지 않는다.
void CmpPanel::applyPendingTitle(int Index)
{
    const auto Kind = pendingSystemKind(Index);
    const auto Tool = BookPanel::IsBook(Kind) ? BookPanel::Label(Kind) : Kind == "git" ? vecTabStates[Index]->workspace_.view_.value("system").toObject()["title"].toString(tr("Git 이력"))
        : Kind == "processes" ? tr("프로세스") : Kind == "services" ? tr("서비스")
        : Kind == "environment" ? tr("환경 변수") : Kind == "registry" ? tr("레지스트리")
        : vecTabStates[Index]->tool_ ? ToolTitle(vecTabStates[Index]->workspace_) : QString{};
    if (Tool.isEmpty()) { restoreFileTitle(Index); return; }
    ui.tabWidget->setTabText(Index, Tool);
    ui.tabWidget->setTabToolTip(Index, Tool);
}

void CmpPanel::restoreFileTitle( int Index )
{
    if( Index < 0 || Index >= vecTabStates.size() )
        return;
    const auto State = vecTabStates[Index];
    const auto* Model = static_cast<CFSModel*>( State->Model );
    const auto Where = !Model || State->pending_ ? State->workspace_.location_ : Model->WorkspaceLocation();
    if (hc::git::IsGit(Where)) { git_->Title(Index, Where); return; }
    if (RemotePanel::IsRemote(Where)) {
        ui.tabWidget->setTabText(Index, RemotePanel::TabText(Where, ConnectionProfiles()));
        ui.tabWidget->setTabToolTip(Index, RemotePanel::Readable(RemotePanel::Path(Where)));
        return;
    }
    const bool Stored = !Model || State->pending_ || Model->HasPlaceholder();
    const auto Path = !Stored ? Model->GetCurrentPathWithRoot() : State->workspace_.location_.kind_ == hc::storage::LocatorKind::Shell
        ? QStringLiteral("\\") : QString::fromStdString( State->workspace_.location_.root_ );
    if (setPluginTabText(Index, Path)) return;
    auto Label = QDir::cleanPath( QDir::fromNativeSeparators( Path ) ).section( '/', -1 );
    if( Stored )
    {
        hc::workspace::TabState Place;
        Place.location_ = State->workspace_.location_;
        Label = PlaceTitle( Place );
    }
    ui.tabWidget->setTabText( Index, Label.isEmpty() ? QDir::toNativeSeparators( Path ) : Label );
    ui.tabWidget->setTabToolTip( Index, QDir::toNativeSeparators( Path ) );
}

CSystemView* CmpPanel::ShowSystemView( int Kind )
{
    const int Index = UseFileTab();
    if( Index < 0 || Index >= vecTabStates.size() )
        return nullptr;
    materializeTab( Index );
    const auto State = vecTabStates[Index];
    if( State->QuickView && !CloseQuickView(Index) ) return nullptr;
    if( auto* Existing = SystemView( Index ) )
    {
        if( int( Existing->ViewKind() ) == Kind )
        {
            if( !restoringSystem_ )
            {
                emit sig_NotifyPanelActivated();
                SetFocusView( Index );
            }
            return Existing;
        }
        HideSystemView( Index );
    }
    if (State->SystemView && !HideSystemView(Index)) return nullptr;
    StopEverythingSearch( false );
    auto* View = new CSystemView( Kind == 1 ? CSystemView::Kind::Services : CSystemView::Kind::Processes, nullptr, restoringSystem_ );
    View->SetPanelActive( activePanel_ );
    bindSystemView(View);
    State->SystemView = View;
    replacePage( Index, View );
    applySystemTitle( Index );
    syncPanelChrome();
    processPanelStatusText();
    processVolumeStatusText( {} );
    if( !restoringSystem_ )
    {
        emit sig_NotifyPanelActivated();
        SetFocusView( Index );
        emit sigViewSettingsChanged();
    }
    return View;
}

hc::tag::TagView* CmpPanel::TagEditor(int TabIndex) const
{
    if (TabIndex<0) TabIndex=ui.tabWidget->currentIndex();
    return TabIndex>=0 && TabIndex<vecTabStates.size() ? qobject_cast<hc::tag::TagView*>(vecTabStates[TabIndex]->SystemView) : nullptr;
}

bool CmpPanel::OwnsTagModel(const CFSModel* Model) const
{
    const int Index=CurrentTabIndex();
    const auto* Tags=TagEditor(Index);
    return Tags && GetFocusView(Index)==Tags && vecTabStates[Index]->Model==Model;
}

// An overlay never contributes model indexes, selection or drag sources.
void CmpPanel::ShowRuleTargets(QStringList Targets)
{
    auto* Current=qobject_cast<CGridView*>(GetFocusView(CurrentTabIndex()));
    for (auto* Grid : findChildren<CGridView*>())
        if (Grid!=Current && Grid->HasRuleTargets()) Grid->SetRuleTargets({},{});
    if (Current) Current->SetRuleTargets(CurrentPath(),Targets);
    processPanelStatusText();
}

CFSModel* CmpPanel::TagSource() const
{
    return TagEditor() ? qobject_cast<CFSModel*>(vecTabStates[CurrentTabIndex()]->Model) : nullptr;
}

static QList<hc::tag::TagRow> tagRows(CFSModel* Model,bool ShowHidden)
{
    using namespace hc::tag;
    QList<TagRow> Folders,Files;
    const auto Folder=QDir::cleanPath(Model->GetCurrentPathWithRoot());
    for (int Row=0;Row<Model->rowCount();++Row) {
        const auto At=Model->index(Row,0);
        const auto Entry=Model->GetFileInfo(At);
        if (!Entry) continue;
        if (!ShowHidden && (Entry->Attributes_ & (FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM))) continue;
        if (Entry->Name_=="..") {
            const auto Parent=QDir::cleanPath(QDir(Folder).absoluteFilePath(".."));
            if (Folder.size()>3 && Parent!=Folder) Folders.prepend(TagRow{Parent,"..",{},Kind::Parent});
            continue;
        }
        const auto Path=QDir::cleanPath(Model->GetFileFullPath(At));
        if (Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) Folders.append(TagRow{Path,Entry->Name_,{},Kind::Folder});
        else Files.append(TagRow{Path,Entry->Name_,QFileInfo(Path).suffix().toLower(),MediaKind(Path)});
    }
    Folders.append(std::move(Files));
    return Folders;
}

hc::tag::TagView* CmpPanel::ShowTagView()
{
    if (!hc::tag::TagView::Enabled()) return nullptr;
    const int Index=UseFileTab();
    if (Index<0 || Index>=vecTabStates.size()) return nullptr;
    materializeTab(Index);
    const auto State=vecTabStates[Index];
    if (State->QuickView && !CloseQuickView(Index)) return nullptr;
    if (auto* Existing=TagEditor(Index)) return Existing;
    auto* Native=qobject_cast<CFSModel*>(State->Model);
    auto* Grid=qobject_cast<CGridView*>(State->View);
    if (!Native || !Grid || !Native->CanUseSnapshot()) return nullptr;
    if (State->SystemView && !HideSystemView(Index)) return nullptr;
    const auto Selected=Grid->ShellMenuPaths();
    auto* View=new hc::tag::TagView({},Selected,nullptr,false,tagRows(Native,State->ProxyModel->GetHiddenSystem()));
    View->SetFolder(QDir::cleanPath(Native->GetCurrentPathWithRoot()));
    // materializeTab creates one model per tab. restoreTab changes its location
    // in place. Do not consume the placeholder published before the new listing.
    auto* Sync=new QTimer(View);
    Sync->setSingleShot(true);
    connect(View,&hc::tag::TagView::navigating,View,[View](bool Active) {
        if (Active && View->isEnabled()) View->setProperty("tagReturnFocus",View->isAncestorOf(QApplication::focusWidget()));
        View->setDisabled(Active);
        if (!Active && View->isVisible() && View->property("tagReturnFocus").toBool()) View->EnsureKeyboardFocusOnView();
    });
    connect(Sync,&QTimer::timeout,View,[State,View,Native,Grid,Sync] {
        if (State->SystemView!=View) return;
        if (Native->IsLoading()) {
            if (!View->isEnabled()) Sync->start(80);
            return;
        }
        if (View->Busy()) { Sync->start(80); return; }
        if (!View->isEnabled()) emit View->navigating(false);
        if (Native->HasPlaceholder() || Native->LastNavigationError()) return;
        const auto Focus=View->property("tagReveal").toString();
        View->setProperty("tagReveal",{});
        View->Publish(QDir::cleanPath(Native->GetCurrentPathWithRoot()),tagRows(Native,State->ProxyModel->GetHiddenSystem()),Grid,Focus);
    });
    const auto Schedule=[Sync]{Sync->start(0);};
    connect(Native,&CFSModel::sigRefreshCompleted,View,Schedule);
    connect(State->ProxyModel,&QAbstractItemModel::rowsRemoved,View,Schedule);
    connect(State->ProxyModel,&QAbstractItemModel::rowsInserted,View,Schedule);
    connect(View,&hc::tag::TagView::lyricsSaved,Native,[Native]{Native->Refresh();},Qt::QueuedConnection);
    connect(View,&hc::tag::TagView::reloadRequested,Sync,[Native,Sync](bool ReadFolder) {
        if (!ReadFolder) { Sync->start(0); return; }
        // A listing queued before the transform can still contain the old names.
        // Replace it before publishing or the new selection will be lost.
        Sync->stop();
        Native->Refresh();
    });
    State->SystemView=View;
    bindTagView(State);
    const auto Key=View->Model()->Keys().join("|");
    const auto Columns=State->View->property("tagColumnSets").toJsonObject()[Key].toObject();
    View->RestoreState(Columns.contains("columnSet") ? Columns : QJsonObject{{"columns",Columns}});
    if (!restoringSystem_ && hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["tags"].toObject()["edit"].toObject()["layout"].toInt()==1)
        View->RestoreState({{"layout","two"}});
    replacePage(Index,View);
    viewMode_->show();
    syncPanelChrome();
    processPanelStatusText();
    if (!restoringSystem_) { emit sig_NotifyPanelActivated(); SetFocusView(Index); emit sigViewSettingsChanged(); }
    return View;
}

bool CmpPanel::HideSystemView( int TabIndex, bool Ask )
{
    if (TabIndex<0) TabIndex=CurrentTabIndex();
    if (TabIndex<0 || TabIndex>=vecTabStates.size()) return false;
    const auto State=vecTabStates[TabIndex];
    auto* View=State->SystemView;
    if (!View) return true;
    if (auto* Tags=TagEditor(TabIndex)) {
        if (Ask && !Tags->RequestClose()) return false;
        auto Sets=State->View->property("tagColumnSets").toJsonObject();
        const auto Saved=Tags->CaptureState();
        auto Columns=Saved;
        Columns.remove("layout");
        Sets[Saved["columnSet"].toString()]=Columns;
        State->View->setProperty("tagColumnSets",Sets);
    }
    View->CloseView();
    State->workspace_.view_.remove("system");
    State->SystemView = nullptr;
    if (BookPanel::Page(View)) BookPanel::Sync(this);
    // 상세 보기가 덮고 있으면 그것을 닫을 때 파일 보기가 돌아온다.
    if( !State->QuickView ) replacePage( TabIndex, State->View );
    View->deleteLater();
    restoreFileTitle( TabIndex );
    if( TabIndex == ui.tabWidget->currentIndex() )
    {
        viewMode_->setVisible( true );
        syncPanelChrome();
        updateWorkspaceStatus();
        if( State->Model ) processVolumeStatusText( State->Model->GetRoot() );
        SetFocusView( TabIndex );
    }
    emit sigViewSettingsChanged();
    return true;
}

void CmpPanel::restoreSystemView( int Index )
{
    if( Index != ui.tabWidget->currentIndex() || Index < 0 || Index >= vecTabStates.size() || vecTabStates[Index]->SystemView )
        return;
    // 문서와 셸의 탭에 적힌 것은 그 아래 있던 목록의 것이다. 여기서 열면 다른 파일 탭으로 옮겨 그 목록을 덮는다.
    if( vecTabStates[Index]->tool_ ) return;
    const auto Saved = vecTabStates[Index]->workspace_.view_.value( "system" ).toObject();
    const auto Kind = Saved.value( "kind" ).toString();
    if (BookPanel::IsBook(Kind)) { BookPanel::Restore(this,Saved); return; }
    if (Kind == "git") {
        const QScopedValueRollback<bool> Restoring(restoringSystem_, true);
        git_->Restore(Saved);
        return;
    }
    if (Kind=="tag") {
        const QScopedValueRollback<bool> Restoring(restoringSystem_,true);
        auto* Model=static_cast<CFSModel*>(vecTabStates[Index]->Model);
        if (Model && Model->IsLoading()) {
            connect(Model,&CFSModel::sigRefreshCompleted,this,[this,Model] {
                const auto Current=CurrentTabIndex();
                if (Current>=0 && Current<vecTabStates.size() && vecTabStates[Current]->Model==Model)
                    restoreSystemView(Current);
            },Qt::ConnectionType(Qt::SingleShotConnection|Qt::QueuedConnection));
            return;
        }
        if (auto* View=ShowTagView()) View->RestoreView(Saved);
        return;
    }
    if (Kind == "environment") {
        const QScopedValueRollback<bool> Restoring(restoringSystem_, true);
        if (auto* View = ShowEnvironmentView()) View->RestoreState(Saved);
        return;
    }
    if (Kind == "registry") {
        const QScopedValueRollback<bool> Restoring(restoringSystem_, true);
        if (auto* View = ShowRegistryView()) View->RestoreState(Saved);
        return;
    }
    if( Kind != "processes" && Kind != "services" )
        return;
    const QScopedValueRollback<bool> Restoring( restoringSystem_, true );
    if( auto* View = ShowSystemView( Kind == "services" ? 1 : 0 ) )
        View->RestoreState( Saved );
}

hc::tag::TagDetailView* CmpPanel::TagDetail(int Index) const
{
    if (Index<0) Index=CurrentTabIndex();
    return Index>=0 && Index<vecTabStates.size() ? qobject_cast<hc::tag::TagDetailView*>(vecTabStates[Index]->QuickView) : nullptr;
}

void CmpPanel::ToggleTagDetail(hc::tag::TagView* Source,bool On)
{
    if (!Source) return;
    for (int I=0;I<vecTabStates.size();++I) {
        const auto* Detail=TagDetail(I);
        if (!Detail || Detail->Source()!=Source) continue;
        if (On) ui.tabWidget->setCurrentIndex(I);
        else CloseQuickView(I);
        return;
    }
    if (!On || !OpenTagDetailView(UseFileTab(),Source)) Source->SetDetail(false);
}

// 상세 보기의 원본과 연결은 탭을 옮겨도 유지되므로 이벤트 시점의 패널을 찾는다.
static CmpPanel* detailPanel(QWidget* Detail)
{
    for (auto* Parent = Detail->parentWidget(); Parent; Parent = Parent->parentWidget())
        if (auto* Panel = qobject_cast<CmpPanel*>(Parent)) return Panel;
    return nullptr;
}

template <class T> void CmpPanel::followDraft( T* Detail )
{
    connect( Detail, &T::draftChanged, Detail, [Detail] {
        auto* Panel = detailPanel( Detail );
        const int Index = Panel ? Panel->ui.tabWidget->indexOf( Detail ) : -1;
        if( Index < 0 ) return;
        // 글자를 칠 때마다 온다. 이름이 달라졌을 때만 탭 막대를 다시 맞춘다.
        Panel->applySystemTitle( Index );
        if( const auto* Bar = Panel->tabs_ ? Panel->tabs_->tabBar() : nullptr; Bar && Bar->tabText( Index ) != Panel->tabCaption( Index ) ) Panel->syncPanelChrome();
        if( Index == Panel->CurrentTabIndex() ) Panel->processPanelStatusText();
    } );
}

hc::tag::TagDetailView* CmpPanel::OpenTagDetailView(int Index,hc::tag::TagView* Source)
{
    if (!Source || Index<0 || Index>=vecTabStates.size()) return nullptr;
    materializeTab(Index);
    const auto State=vecTabStates[Index];
    if (auto* Existing=TagDetail(Index); Existing && Existing->Source()==Source) return Existing;
    if (auto* Tags=TagEditor(Index); Tags && !Tags->RequestClose()) return nullptr;
    if (State->QuickView && !CloseQuickView(Index)) return nullptr;
    auto* Detail=new hc::tag::TagDetailView(Source);
    Detail->ApplyColorScheme(TyStColorSchemeMgr::GetInstance()->Current());
    State->QuickView=Detail;
    connect(Detail,&CViewT::sig_NotifyViewActivated,this,&CmpPanel::sig_NotifyPanelActivated);
    connect(Detail, &hc::tag::TagDetailView::closeRequested, Detail, [Detail] {
        if (auto* Panel = detailPanel(Detail))
            for (int I = 0; I < Panel->TabCount(); ++I)
                if (Panel->TagDetail(I) == Detail) { Panel->CloseQuickView(I); break; }
    });
    const auto Refresh = [Detail] {
        if (auto* Panel = detailPanel(Detail); Panel && Panel->TagDetail() == Detail) Panel->processPanelStatusText();
    };
    connect(Detail, &hc::tag::TagDetailView::statusChanged, Detail, Refresh);
    connect(Source, &hc::tag::TagView::navigating, Detail, &QWidget::setDisabled);
    connect(Source, &hc::tag::TagView::selectionChanged, Detail, Refresh);
    connect(Source, &hc::tag::TagView::summaryChanged, Detail, Refresh);
    replacePage(Index,Detail);
    updateWorkspaceStatus();
    syncPanelChrome();
    return Detail;
}

void CmpPanel::OpenDetailView( int TabIndex, CSystemView* Source )
{
    if( TabIndex < 0 || TabIndex >= vecTabStates.size() )
        return;
    materializeTab( TabIndex );
    if (auto* Tags=TagEditor(TabIndex); Tags && !Tags->RequestClose()) return;
    if (vecTabStates[TabIndex]->QuickView && !CloseQuickView(TabIndex)) return;
    const auto State = vecTabStates[TabIndex];
    auto* Detail = new CSystemDetailView;
    State->QuickView = Detail;
    replacePage( TabIndex, Detail );
    Detail->SetSource( Source );
    emit sigContentChanged();
}

CEnvironmentDetailView* CmpPanel::OpenEnvironmentDetailView(int TabIndex, CEnvironmentView* Source)
{
    if (TabIndex < 0 || TabIndex >= vecTabStates.size()) return nullptr;
    materializeTab(TabIndex); const auto State = vecTabStates[TabIndex];
    if (auto* Existing = qobject_cast<CEnvironmentDetailView*>(State->QuickView); Existing && Existing->Source() == Source) return Existing;
    if (auto* Tags=TagEditor(TabIndex); Tags && !Tags->RequestClose()) return nullptr;
    if (State->QuickView && !CloseQuickView(TabIndex)) return nullptr;
    auto* Detail = new CEnvironmentDetailView; State->QuickView = Detail; followDraft(Detail);
    connect(Detail, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    replacePage(TabIndex, Detail); Detail->SetSource(Source);
    emit sigContentChanged();
    connect(Source, &CEnvironmentView::sigCursorChanged, Detail, [Detail] {
        if (auto* Panel = detailPanel(Detail); Panel && Panel->retrieveFocusView() == Detail) {
            Panel->syncPanelChrome();
            Panel->processPanelStatusText();
        }
    });
    updateWorkspaceStatus(); syncPanelChrome(); return Detail;
}
CRegistryDetailView* CmpPanel::OpenRegistryDetailView(int TabIndex, CRegistryView* Source)
{
    if (TabIndex < 0 || TabIndex >= vecTabStates.size()) return nullptr;
    materializeTab(TabIndex); const auto State = vecTabStates[TabIndex];
    if (auto* Existing = qobject_cast<CRegistryDetailView*>(State->QuickView); Existing && Existing->Source() == Source) return Existing;
    if (auto* Tags=TagEditor(TabIndex); Tags && !Tags->RequestClose()) return nullptr;
    if (State->QuickView && !CloseQuickView(TabIndex)) return nullptr;
    auto* Detail = new CRegistryDetailView; State->QuickView = Detail; followDraft(Detail);
    connect(Detail, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    replacePage(TabIndex, Detail); Detail->SetSource(Source);
    emit sigContentChanged();
    connect(Source, &CRegistryView::sigCursorChanged, Detail, [Detail] {
        if (auto* Panel = detailPanel(Detail); Panel && Panel->retrieveFocusView() == Detail) {
            Panel->syncPanelChrome();
            Panel->processPanelStatusText();
        }
    });
    updateWorkspaceStatus(); syncPanelChrome(); return Detail;
}
void CmpPanel::ShowLocationMenu()
{
    emit sig_NotifyPanelActivated();
    if( !drive_ || !drive_->menu() ) return;
    // 레지스트리와 환경 변수에는 드라이브 단추가 없다. 탭 줄 아래에서 연다.
    if( drive_->isVisible() ) drive_->showMenu();
    else drive_->menu()->popup( tabs_->mapToGlobal( QPoint( tabs_->layout()->contentsMargins().left(), tabs_->height() ) ) );
}

// 다른 PC의 이름은 Windows처럼 대소문자를 가리지 않고, SSH 서버의 이름은 가린다.
static bool SameFolder(const QString& First, const QString& Second)
{
    // 커밋 안의 경로는 대소문자를 가린다.
    if (hc::git::IsGit(First) || hc::git::IsGit(Second)) return First == Second;
    if (!RemotePanel::IsRemote(First) && !RemotePanel::IsRemote(Second)) return QDir(First) == QDir(Second);
    return First.compare(Second, RemotePanel::IsPeer(First) ? Qt::CaseInsensitive : Qt::CaseSensitive) == 0;
}

void CmpPanel::RevealFile( const QString& Path )
{
    const auto Remote = RemotePanel::IsRemote(Path) ? RemotePanel::ParsePath(Path) : std::nullopt;
    const auto Above = Remote ? RemotePanel::Up(*Remote) : std::nullopt;
    if (RemotePanel::IsRemote(Path) && !Above) return;
    const auto Native = QDir::toNativeSeparators( Path.trimmed() );
    if( Native.isEmpty() )
        return;
    // 원격 항목은 이름이 아니라 위치로 찾는다. 이름은 연결마다 다른 문자 집합으로 보인다.
    const auto Folder = Above ? RemotePanel::Path(*Above) : QFileInfo( Native ).absolutePath();
    const auto Name = Remote ? RemotePanel::Path(*Remote) : QFileInfo( Native ).fileName();
    const int Index = UseFileTab();
    if( Index < 0 || Index >= vecTabStates.size() )
        return;
    materializeTab( Index );
    const auto State = vecTabStates[Index];
    if( State->QuickView && !CloseQuickView(Index) ) return;
    // 단독 모드에서 이 패널이 숨어 있으면 결과가 보이게 먼저 바꾼다.
    emit sigFileRevealed();
    if (auto* Tags=TagEditor(Index)) {
        if (Remote) { ChangeCurrentPath(Folder,{}); return; }
        Tags->setProperty("tagReveal",QDir::cleanPath(Path));
        if (QDir::cleanPath(Folder)==QDir::cleanPath(CurrentPath())) emit Tags->reloadRequested();
        else ChangeCurrentPath(Folder,{});
        return;
    }
    if (State->SystemView && !HideSystemView(Index)) return;
    const auto* Model = static_cast<CFSModel*>( State->Model );
    if (!Model) return;
    // 복제한 새 탭의 이전 탐색을 취소할 때도 완료 신호가 온다. 대상 탐색을 시작한 뒤 예약한다.
    if (State->pending_ || Model->IsSearchResults() || Model->IsLoading() || !SameFolder(Folder, CurrentPath()))
        ChangeCurrentPath(Folder, {});
    State->revealName_ = Name;
    State->revealFolder_ = Folder;
    finishReveal(State);
}

void CmpPanel::finishReveal( const TySpTabState& State )
{
    // 숨은 탭의 그리드에는 아직 표시 행이 없다. 다시 활성화될 때까지 해당 탭에만 남긴다.
    if (State != retrieveFocusState() || State->revealName_.isEmpty()) return;
    auto* Model = static_cast<CFSModel*>( State->Model );
    auto* View = qobject_cast<CGridView*>( State->View );
    if (!Model || !View || Model->IsLoading() || Model->HasPlaceholder() || State->pending_ || Model->property("hc.restorePending").toBool()) return;
    const auto Name = std::exchange(State->revealName_, QString{});
    const auto Folder = std::exchange(State->revealFolder_, QString{});
    const bool Remote = RemotePanel::IsRemote(Folder);
    const auto Now = Remote ? RemotePanel::Path(Model->WorkspaceLocation()) : hc::git::IsGit(Folder) ? QString::fromStdString(Model->WorkspaceLocation().root_) : Model->GetCurrentPathWithRoot();
    if (Model->LastNavigationError() || !SameFolder(Now, Folder)) return;
    for( int Row = 0; Row < Model->rowCount(); ++Row )
    {
        const auto Entry = Model->GetFileInfo( Model->index( Row, 0 ) );
        if( !Entry || !Entry->storageEntry_ ) continue;
        if( Remote ? !SameFolder( RemotePanel::Path( Entry->storageEntry_->locator_ ), Name ) : Entry->Name_.compare( Name, Qt::CaseInsensitive ) != 0 )
            continue;
        const auto Key = hc::workspace::SelectionKey( *Entry->storageEntry_ );
        View->RestoreSelection( {}, Key );
        return;
    }
}

void CmpPanel::OpenQuickView( int TabIndex, const QString& FilePath )
{
    if( TabIndex < 0 || TabIndex >= vecTabStates.size() )
        return;

    materializeTab(TabIndex);
    if (auto* Tags=TagEditor(TabIndex); Tags && !Tags->RequestClose()) return;
    if (vecTabStates[TabIndex]->QuickView && !CloseQuickView(TabIndex)) return;

    {
        QSignalBlocker Blocker( ui.tabWidget );
        const auto& State = vecTabStates.value( TabIndex );
        const auto& TabTitle = ui.tabWidget->tabText( TabIndex );

        ui.tabWidget->removeTab( TabIndex );
        auto* Quick = new CQuickView;
        State->QuickView = Quick;
        Quick->SetFilePath( FilePath );
        connect( Quick, &CQuickView::Changed, this, &CmpPanel::syncPanelChrome );
        ui.tabWidget->insertTab( TabIndex, State->QuickView, TabTitle );
        ui.tabWidget->setCurrentIndex( TabIndex );
    }
    syncPanelChrome();
    emit sigContentChanged();
}

bool CmpPanel::CloseCover( int TabIndex )
{
    const QPointer<CQuickView> Quick = qobject_cast<CQuickView*>( GetFocusView( TabIndex ) );
    if( !Quick ) return CloseQuickView( TabIndex );
    // 화면에는 고친 것이 없어도 그 사이에 고쳤을 수 있다. 그때는 뷰어의 창에서 저장할지 묻는다.
    const bool Ask = !Quick->IsClean() || !SettleQuick( Quick, {} ).isEmpty();
    // 기다리는 동안 탭의 자리가 바뀌었을 수 있다.
    for( int Index = 0; Quick && Index < TabCount(); ++Index ) if( GetFocusView( Index ) == Quick ) return CloseQuickView( Index, Ask );
    return true;
}

bool CmpPanel::CloseQuickView( int TabIndex, bool Ask )
{
    const bool RegistryDetail = (vecTabStates.value(TabIndex) && vecTabStates[TabIndex]->QuickView && vecTabStates[TabIndex]->QuickView->objectName() == "hc.git.preview") || IsToolTab(TabIndex) || TagDetail(TabIndex) || TabIndex >= 0 && TabIndex < vecTabStates.size() && (qobject_cast<CRegistryDetailView*>(vecTabStates[TabIndex]->QuickView) || qobject_cast<CEnvironmentDetailView*>(vecTabStates[TabIndex]->QuickView));
    Q_ASSERT( TabIndex >= 0 && TabIndex < ui.tabWidget->count() );
    if( TabIndex < 0 || TabIndex >= ui.tabWidget->count() )
        return false;

    {
        QSignalBlocker Blocker( ui.tabWidget );
        const auto& State = vecTabStates[ TabIndex ];
        const auto& TabTitle = ui.tabWidget->tabText( TabIndex );

        const auto* Page = Document( TabIndex );
        if( Ask && isDocument( TabIndex ) && ( !Page || Page->Document()->parentWidget() == Page ) && !closeDocument( TabIndex ) ) return false;
        if( State->QuickView == nullptr )
            return true;

        auto* Quick = qobject_cast<CQuickView*>(State->QuickView);
        if (Ask && Quick && !Quick->RequestClose()) return false;
        if (auto* Environment = qobject_cast<CEnvironmentDetailView*>(State->QuickView); Ask && Environment && !Environment->RequestClose()) return false;
        if (auto* Registry = qobject_cast<CRegistryDetailView*>(State->QuickView); Ask && Registry && !Registry->RequestClose()) return false;
        if (auto* Comic = qobject_cast<hc::comic::ComicDetailView*>(State->QuickView); Ask && Comic && !Comic->RequestClose()) return false;

        State->tool_ = false;
        State->QuickView->CloseView();
        ui.tabWidget->removeTab( TabIndex );
        State->QuickView->deleteLater();
        State->QuickView = nullptr;
        ui.tabWidget->insertTab( TabIndex, State->SystemView ? State->SystemView : State->View, TabTitle );
        ui.tabWidget->setCurrentIndex( TabIndex );
    }
    if (RegistryDetail) {
        if (vecTabStates[TabIndex]->SystemView) applySystemTitle(TabIndex); else restoreFileTitle(TabIndex);
        updateWorkspaceStatus();
    }
    syncPanelChrome();
    emit sigContentChanged();
    return true;
}

void CmpPanel::RefreshSource( int TabIndex )
{
    if( TabIndex < 0 || TabIndex >= vecTabStates.size() )
        return;

    if (vecTabStates[TabIndex]->tool_) return;
    if (auto* Detail = qobject_cast<CRegistryDetailView*>(vecTabStates[TabIndex]->QuickView)) { if (Detail->Source()) Detail->Source()->Refresh(); return; }
    if (auto* Page = GitPanel::Page(vecTabStates[TabIndex]->SystemView)) { Page->Refresh(); return; }
    if (auto* System = SystemView(TabIndex)) { System->Refresh(); return; }
    if (auto* Environment = EnvironmentView(TabIndex)) { Environment->Refresh(); return; }
    if (auto* Detail = qobject_cast<CEnvironmentDetailView*>(vecTabStates[TabIndex]->QuickView)) { if (Detail->Source()) Detail->Source()->Refresh(); return; }
    if (auto* Registry = RegistryView(TabIndex)) { Registry->Refresh(); return; }
    if (vecTabStates[TabIndex]->pending_ || !vecTabStates[TabIndex]->Model) { restoreTab(TabIndex); return; }
    auto* Model = static_cast<CFSModel*>(vecTabStates[TabIndex]->Model);
    const auto At = Model->WorkspaceLocation();
    if (TabIndex == CurrentTabIndex()) git_->Refresh();
    if (TabIndex == ui.tabWidget->currentIndex() && Model->HasPlaceholder() && RemotePanel::IsRemote(At))
        ChangeCurrentPath(RemotePanel::Path(At), {});
    else if (Model->HasPlaceholder()) restoreTab(TabIndex);
    else if (!static_cast<CFSModel*>(vecTabStates[TabIndex]->Model)->RetryFailedNavigation()) vecTabStates[TabIndex]->Model->Refresh();
}

void CmpPanel::SelectRowOnCurrentTab( const QModelIndex& SrcIndex, bool IsMoveDown )
{
    const auto State = retrieveFocusState();
    const auto View = retrieveFocusView();
    Q_ASSERT( View != nullptr );
    if( View == nullptr )
        return;

    if( View->GetViewMode() != CViewT::VM_GRID )
        return;

    bool IsSelected = false;

    const auto& Info = ( ( CGridView* )View )->SelectRowOnCurrentTab( SrcIndex, IsMoveDown, IsSelected );

    if( Info == nullptr )
        return;

    if( Info->Name_ == ".." )
        return;

    if( IsSelected == true )
    {
        if( FlagOn( Info->Attributes_, FILE_ATTRIBUTE_DIRECTORY ) )
            State->SelectedDirectoryCount += 1;
        else
            State->SelectedFileCount += 1;

        State->SelectedSize += (Info->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) ? Info->directorySize_.value_or(0) : Info->Size_;
    }
    else
    {
        if( FlagOn( Info->Attributes_, FILE_ATTRIBUTE_DIRECTORY ) )
            State->SelectedDirectoryCount -= 1;
        else
            State->SelectedFileCount -= 1;

        State->SelectedSize -= (Info->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) ? Info->directorySize_.value_or(0) : Info->Size_;
    }

    QMetaObject::invokeMethod( this, "processPanelStatusText", Qt::QueuedConnection );
}

void CmpPanel::ReturnOnCurrentTab( const QModelIndex& SrcIndex )
{
    auto State = retrieveFocusState();
    if( State == nullptr )
        return;

    const auto ModelIndex = State->ConvertToSrcIndex( SrcIndex );
    const auto EntryInfo = State->Model->GetFileInfo( ModelIndex );
    if (!EntryInfo) return;
    // 휴지통의 파일은 연결 프로그램으로 열지 않는다. 지운 파일을 고쳐 저장하면 어디에 남는지 알기 어렵다.
    if (hc::git::IsGit(static_cast<CFSModel*>(State->Model)->WorkspaceLocation())) {
        if (EntryInfo->Name_ == ".." || (EntryInfo->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) State->Model->ChangeDirectory(ModelIndex);
        else git_->Execute("hc.viewer.open", SrcIndex);
        return;
    }
    if (EntryInfo->Name_ != ".." && !(EntryInfo->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
        const auto Bin = hc::recycle::ViewOf(static_cast<CFSModel*>(State->Model));
        if (Bin && Bin.kind_ != hc::recycle::PanelView::Kind::Raw) {
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->ExecuteFrom(this, "hc.viewer.open", SrcIndex);
            return;
        }
    }
    if (!(EntryInfo->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) && QFileInfo(EntryInfo->Name_).suffix().compare("reg", Qt::CaseInsensitive) == 0) {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->RunFrom(this, [&](CommandWindow*) { Bridge->OpenRegistryImport(static_cast<CFSModel*>(State->Model), ModelIndex); });
        return; // Even a failed preview must never fall through to regedit/ShellExecute.
    }

    if( EntryInfo->Attributes_ & FILE_ATTRIBUTE_DIRECTORY )
    {
        if (static_cast<CFSModel*>(State->Model)->IsSearchResults()) {
            ChangeCurrentPath(State->Model->GetFileFullPath(ModelIndex), {}); return;
        }
        State->Model->ChangeDirectory( ModelIndex );
    }
    else
    {
        if (openRemoteFile(ModelIndex)) return;
        // 해당 확장자를 처리할 수 있다고 주장하는 플러그인이 있다면 처리를 맡긴다. 
        const auto StPlugInMgr = TyStPlugInMgr::GetInstance();
        const auto FilePath = State->Model->GetFileFullPath( ModelIndex );
        const auto Src = FilePath.toStdWString();
        const auto VecWCXs = StPlugInMgr->RetrieveWCXByExts( EntryInfo->Ext_, EntryInfo->Name_ );

        if( VecWCXs.count() > 0 )
        {
            if (static_cast<CFSModel*>(State->Model)->IsSearchResults()) StopEverythingSearch(false);
            // Nested archives need the same bounded provider chain as the explicit Enter File command.
            if (EntryInfo->storageEntry_ && EntryInfo->storageEntry_->locator_.kind_ == hc::storage::LocatorKind::Archive) {
                auto* Model = static_cast<CFSModel*>(State->Model);
                const auto Started = Model->EnterFile(ModelIndex);
                if (!Started.HasValue()) emit Model->sigNavigationFailed(QString::fromStdString(Started.Failure().code_));
                return;
            }
            State->Model->ChangeDirectory( ModelIndex );
            return;
        }

        // 오디오는 옵션이 켜져 있으면 제목표시줄에서 재생한다. 엔진을 쓸 수 없으면 아래 실행으로 넘어간다.
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Audio() && Bridge->Audio()->OpenInternally()
            && Bridge->StartAudioPreview(this, ModelIndex))
            return;

        if (openPluginEntry(static_cast<CFSModel*>(State->Model), ModelIndex)) return;
        // TODO: 해당 항목이 내부 진입이 가능한 파일인지 확인한 후 아닐 때 실행한다.
        // NOTE: 토탈 커맨더의 경우 .DLL 등 명시적인 실행파일이 아닌 경우 레지스트리를 뒤져 실행가능하지 않다면 ShellExecuteExW 를 호출하지 않고, 오류창을 표시한다. 
        CoInitializeEx( NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE );

        do
        {
            SHELLEXECUTEINFOW shinfo = { 0, };
            shinfo.cbSize = sizeof( shinfo );
            shinfo.nShow = SW_NORMAL;
            shinfo.lpVerb = L"open";
            shinfo.lpFile = Src.c_str();
            // BIOSRenamer 같은 도구는 작업 폴더에서 함께 배포된 파일을 찾는다.
            const auto Folder = hc::filecontext::IsRunnableName( EntryInfo->Name_ )
                ? QDir::toNativeSeparators( QFileInfo( FilePath ).absolutePath() ).toStdWString()
                : std::wstring{};
            shinfo.lpDirectory = Folder.empty() ? nullptr : Folder.c_str();

            ShellExecuteExW( &shinfo );

        } while( false );

        CoUninitialize();
    }
}

void CmpPanel::ExternalEditorMenu( const QModelIndex& SrcIndex )
{
    /*!
        View 가 QuickView 인지 아닌지 확인한다. 
        해당 모델의 최상위 Fs 를 획득한다.
        Fs 가 직접적으로 파일을 획득할 수 있는지 확인한다. ( PACKER 여부 )
            PACKER 라면 임시 디렉토리에 파일을 해제할 수 있는지 확인한다. 
        선택한 것이 있는가? 없다면 현재 커서가 위치한 항목 사용
        선택항목이 하나 인가? 하나라면 해당 항목 사용
        선택항목이 여러 개라면 설정에 따라 목록을 전송하거나 첫째 항목 전송
     */

    const auto StExternalMgr = TyStExternalEditorMgr::GetInstance();
    const auto ColorScheme = TyStColorSchemeMgr::GetInstance()->Current();
    const auto State = retrieveFocusState();
    const auto View = State->View;
    const auto Fs = State->Model->GetRoot();

    if( View->GetViewMode() != CViewT::VM_GRID )
        return;

    const auto& VecSrcModel = makeSrcModel( State );

    if( VecSrcModel.isEmpty() == true )
    {
        // 선택된 항목이 없음
        return;
    }

    if( FlagOn( Fs->GetFeatures(), nsHC::FS_FEA_PACK ) )
    {
        // TODO: 선택된 항목들의 압축을 해제한 후, 임시 파일에 대한 목록을 가져온다. 

        Q_ASSERT( false );
    }

    QMenu Menu;
    Menu.setFocus( Qt::ActiveWindowFocusReason );
    Menu.setFocusPolicy( Qt::StrongFocus );
    Menu.setFont( ColorScheme.Menu_Font );

    const auto FileFullPath = State->Model->GetFileFullPath( VecSrcModel[0] );
    StExternalMgr->ConstructExternalMenu( &Menu, FileFullPath );

    // TODO: 글로벌 위치를 획득한 후, 해당 위치가 항목(SrcIndex) 영역 내에 위치하는 지 확인한다. 
    // 영역내에 위치한다면 해당 위치에 표시하고, 커서가 전혀 다른 곳에 위치한다면, 항목의 영역을 구하고 해당 위치내에서 표시한다. 
    POINT Pos = {};
    GetCursorPos( &Pos );

    qDebug() << QCursor::pos() << QPoint( Pos.x, Pos.y );

    QMetaObject::invokeMethod( &Menu, "setFocus", Qt::QueuedConnection );
    auto ArrowDownEvent = new QKeyEvent( QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier );
    qApp->postEvent( &Menu, ArrowDownEvent );   // 이벤트의 소유권은 Qt 에게로 이전되며, 자동으로 삭제된다. 
    const auto ac = Menu.exec( retrieveMenuPoint( QCursor::pos(), SrcIndex ) );

    // 취소하거나 등등
    if( ac == nullptr )
        return;
    
    const auto Editor = ac->data().value< TyExternalEditor >();
    if( Editor.FilePath.isEmpty() == true )
        return;

    // TODO: CMDLine 을 이용하여 FileFullPath 를 프로세스에 전달할 명령행으로 변환한다. 
    Editor.CMDLine;

    nsCmn::nsProcess::CreateProcessAsNormal( QDir::toNativeSeparators( Editor.FilePath ), FileFullPath, false, false );
}

void CmpPanel::ChangeVolume( const QString& Drive )
{
    if (TagEditor()) { ChangeCurrentPath(Drive,{}); return; }
    StopEverythingSearch(false);
    int FsIndex = -1;

    for( int idx = 0; idx < ui.cbxVolume->count(); ++idx )
    {
        const auto& Fs = ui.cbxVolume->itemData(idx).value< nsHC::TySpFileSystem >();
        if( Fs == nullptr )
            continue;

        // TODO: Drive 가 UNC 인 경우에도 추가처리가 필요하다. 
        const auto Root = Fs->GetRoot();
        if( Root.compare( Drive, Qt::CaseInsensitive ) != 0 )
            continue;

        FsIndex = idx;
        break;
    }

    if (FsIndex >= 0) {
        ui.cbxVolume->setCurrentIndex(FsIndex);
        changeVolumeIndex(FsIndex);
    }
}

void CmpPanel::ChangeCurrentPath( const QString& Path, const QString& Parameter )
{
    Q_UNUSED(Parameter);
    UseFileTab();
    const auto State = retrieveFocusState(); if (!State || !State->Model || Path.trimmed().isEmpty()) return;
    State->revealName_.clear();
    State->revealFolder_.clear();
    const int Index = CurrentTabIndex();
    // 덮고 있는 시스템 보기를 걷기 전에 기억한다. 옮기지 않고 끝나면 지운다.
    keepLocked(State);
    const auto Forget = qScopeGuard([this, State] {
        const auto* Now = static_cast<CFSModel*>(State->Model);
        if (State->lockKept_ && !Now->IsLoading() && !Now->HasPlaceholder() && !Now->property("hc.restorePending").toBool() && !awayFromLock(State)) State->lockKept_.reset();
    });
    const bool DetailShown = State->QuickView && State->QuickView->GetViewMode() == CViewT::VM_DETAIL;
    if (DetailShown && !CloseQuickView(Index)) return;
    if (auto* Tags=TagEditor(Index)) {
        const auto Target=QDir::cleanPath(QDir(CurrentPath()).absoluteFilePath(QDir::fromNativeSeparators(Path.trimmed())));
        if (Target.compare(QDir::cleanPath(CurrentPath()),Qt::CaseInsensitive)==0 || !Tags->RequestClose()) {
            Tags->setProperty("tagReveal",{});
            syncPanelChrome();
            return;
        }
    } else if (State->SystemView && !HideSystemView(Index)) return;
    if (DetailShown) SetFocusView(Index);
    auto* Model = static_cast<CFSModel*>(State->Model);
    const bool WasSearch = Model->IsSearchResults();
    if (WasSearch) StopEverythingSearch(false);
    if (Model->IsLoading()) Model->CancelNavigation(true);
    const auto Location = Model->WorkspaceLocation();
    emit sig_NotifyPanelActivated();
    Model->setProperty("hc.historyTarget", {});
    Model->setProperty("hc.remoteFailed", {});
    const auto Ticket = QUuid::createUuid().toString();
    Model->setProperty("hc.restoreTicket", Ticket);
    Model->setProperty("hc.restorePending", false);
    if (!WasSearch && Path.trimmed() == CurrentPath() && !Model->HasPlaceholder()
        && !RemotePanel::IsRemote(Location)) return;
    auto Input = Path.trimmed();
    if (hc::git::IsGit(Input)) {
        git_->Navigate(Index, Input);
        return;
    }
    // 화면에 보인 'FTPS:\배포 서버' 같은 위치를 입력해도 이 연결 안에서 이동한다.
    if (const auto Mounted = hc::wfx::Mounts::Shared().Find(Location))
        if (const auto Inner = hc::wfx::ParseDisplay(*Mounted, Input); !Inner.isEmpty()) Input = Inner;
    if (const auto Matches = RemotePanel::Aliases(Input, ConnectionProfiles()); !Matches.isEmpty()) {
        const int Colon = Input.indexOf(":/");
        auto Id = Matches.firstKey();
        if (Matches.size() > 1) {
            QMenu Menu(this);
            for (auto It = Matches.cbegin(); It != Matches.cend(); ++It)
                Menu.addAction(It.value() + " · " + It.key())->setData(It.key());
            auto* Choice = Menu.exec(path_->mapToGlobal(path_->rect().bottomLeft()));
            if (!Choice) return;
            Id = Choice->data().toString();
        }
        Input = "sftp://" + Id + Input.mid(Colon + 1);
    }
    if (const auto Pc = RemotePanel::PcPath(Input, RemotePanel::IsPeer(Location) ? RemotePanel::Id(Location) : QString()))
        Input = RemotePanel::Path(*Pc);
    if (RemotePanel::IsRemote(Input)) {
        const auto Profile = RemotePanel::Profile(ConnectionProfiles(), Input.section('/', 2, 2));
        const auto Next = RemotePanel::ParsePath(Input, RemotePanel::Charset(Profile));
        if (!Next) {
            hc::ui::ErrorScreen Screen;
            Screen.title_ = tr("원격 주소 형식이 올바르지 않습니다.");
            Screen.description_ = tr("서버는 '이름:/폴더', 다른 PC는 '이름 D:\\폴더' 형식으로 입력하세요.");
            hc::ui::ApplyErrorScreen(workspaceError_, Screen);
            for (auto Id : {"parent", "retry", "back", "elevate"}) workspaceError_->action(Id)->hide();
            remoteError_->hide();
            workspaceError_->setProperty("hc.invalidAddress", true);
            placeError(workspaceError_, false);
            return;
        }
        if (Profile.isEmpty() && !Input.startsWith("hc://")) {
            remoteFailure(Model, Input, "name.invalid");
            return;
        }
        if (Model->HasPlaceholder() && Location != *Next) {
            // 보여 줄 목록이 없는 탭은 먼저 새 위치로 옮긴다. 연결하지 못해도 그 위치에서 다시 시도할 수 있다.
            Model->SetPlaceholder(*Next, tr("연결 안 됨"));
            emit Model->sigChangedDirectory(RemotePanel::Path(*Next));
            Model->setProperty("hc.restoreTicket", Ticket);
        }
        Model->setProperty("hc.restorePending", true);
        RemotePanel::Sessions::Shared().Open(this, Model, hc::settings::Paths().directory_, ConnectionProfiles(), *Next,
            [this, Model, Ticket, Target = *Next, Input](const hc::remote::Frame &Reply) {
                if (Model->property("hc.restoreTicket") != Ticket) return;
                Model->setProperty("hc.restorePending", false);
                Model->setProperty("hc.remoteFailed", {});
                updateWorkspaceStatus();
                if (Reply.kind_ != hc::remote::Kind::Response) {
                    remoteFailure(Model, Input, Reply.Fields().value(2).toString());
                    return;
                }
                auto Outer = Target;
                Outer.kind_ = hc::storage::LocatorKind::Plugin;
                Outer.nesting_.clear();
                auto Result = RemotePanel::Sessions::Shared().Route(Outer, ConnectionProfiles());
                const auto Root = Input.section('/', 0, 2) + '/';
                const auto Base = RemotePanel::ParsePath(Root);
                if (!Result.HasValue() || !Base) {
                    remoteFailure(Model, Input, "permission.unsupported");
                    return;
                }
                // 다른 PC의 압축 파일은 그 PC가 연다. 압축 속 압축만 받아서 연다.
                if (Target.kind_ == hc::storage::LocatorKind::Archive && !(RemotePanel::IsPeer(Target) && Target.nesting_.size() == 1)) {
                    RestoreRemoteArchive(Model, Target, Result.Value(), [this, Model, Target, Input](const hc::storage::Error& Failure) {
                        const auto Code = QString::fromStdString(Failure.code_);
                        Model->SetPlaceholder(Target, Code);
                        emit Model->sigChangedDirectory(Input);
                        remoteFailure(Model, Input, RemotePanel::Dropped(Code) ? Code : "archive.failed");
                    });
                    updateWorkspaceStatus();
                    return;
                }
                Model->setProperty("hc.workspaceProvider", {});
                Model->setProperty("hc.workspaceNativeRoot", {});
                Model->ClearPlaceholder();
                Model->SetRoot(nsHC::TySpFileSystem(new nsHC::CFSPlugin(*Base, Result.Value().reader_, Result.Value().writer_)));
                Model->SetCurrentPath(RemotePanel::Path(Target).mid(Root.size()-1).replace('/', '\\'));
                Model->Refresh();
            }, [this, Model, Ticket, Input] {
                if (Model->property("hc.restoreTicket") == Ticket) {
                    Model->setProperty("hc.remoteFailed", Input);
                    Model->setProperty("hc.remoteError", {});
                }
            });
        return;
    }
    // Shell parsing names must bypass filesystem cleanup and archive-relative navigation.
    auto ShellPath = Path.trimmed();
    if (ShellPath.startsWith("shell:", Qt::CaseInsensitive)) ShellPath.remove(0, 6);
    if (ShellPath.startsWith('{')) ShellPath.prepend("::");
    if (ShellPath.startsWith("::{") && ShellPath.size() >= 40 && !QUuid(ShellPath.mid(2, 38)).isNull()
        && (ShellPath.size() == 40 || ShellPath[40] == '/' || ShellPath[40] == '\\')) {
        auto Saved = CaptureWorkspace(ui.tabWidget->currentIndex()).tabs_.front();
        Saved.location_ = {hc::storage::LocatorKind::Shell, QDir::toNativeSeparators(ShellPath).toStdString()};
        Saved.provider_.clear(); Saved.nativeRoot_.clear(); Saved.selection_.clear(); Saved.focus_.clear();
        State->workspace_ = Saved; restoreTab(ui.tabWidget->currentIndex());
        updateWorkspaceStatus(); syncPanelChrome();
        return;
    }
    if (!RemotePanel::IsRemote(Location) && Location.kind_ == hc::storage::LocatorKind::Archive && Model->GetRoot()) {
        auto Container = Location; Container.nesting_.back().entry_ = "/";
        auto Root = ArchiveDisplayPath(Container); Root.chop(1);
        const auto Target = QDir::toNativeSeparators(Path);
        if (Target.startsWith(Root, Qt::CaseInsensitive) && Target.size() > Root.size() && Target[Root.size()] == '\\') {
            if (Target != ArchiveDisplayPath(Location)) Model->ChangeDirectory(Target.mid(Root.size()));
            return;
        }
    }
    if ((Location.kind_ == hc::storage::LocatorKind::Plugin || Location.kind_ == hc::storage::LocatorKind::Archive)
        && !(Input.size() >= 3 && Input[1] == ':') && !Input.startsWith("\\\\")) {
        auto VirtualPath = Input;
        if (Location.kind_ == hc::storage::LocatorKind::Plugin && (Input.contains("://") || Input.startsWith("wfx:") || Input.startsWith("dopus:"))) {
            auto Target = Location; Target.root_ = Input.toStdString(); VirtualPath = hc::workspace::PluginPath(Target);
            if (VirtualPath.isEmpty()) return;
        }
        Model->ChangeDirectory(VirtualPath); return;
    }
    auto Target = QDir::toNativeSeparators(Path.trimmed());
    if (QDir::isRelativePath(Target)) Target = QDir(CurrentPath()).absoluteFilePath(Target);
    Target = QDir::toNativeSeparators(QDir::cleanPath(Target));
    auto Saved = CaptureWorkspace(ui.tabWidget->currentIndex()).tabs_.front();
    Saved.location_ = {Target.startsWith("\\\\") ? hc::storage::LocatorKind::Smb : hc::storage::LocatorKind::Local, Target.toStdString()};
    Saved.provider_.clear(); Saved.nativeRoot_.clear(); Saved.selection_.clear(); Saved.focus_.clear();
    State->workspace_ = Saved; restoreTab(ui.tabWidget->currentIndex());
    updateWorkspaceStatus(); syncPanelChrome();

}

//////////////////////////////////////////////////////////////////////////////
/// Slot Handler 

void CmpPanel::setActivePanel(bool Active)
{
    if (activePanel_ == Active && property("hc.activePanel").isValid()) return;
    activePanel_ = Active;
    if (!Active) BookPanel::Flush(Document());
    setProperty("hc.activePanel", Active);
    for (const auto& State : vecTabStates) {
        if (auto* Grid = qobject_cast<CGridView*>(State->View)) Grid->SetPanelActive(Active);
        if (auto* Page = GitPanel::Page(State->SystemView)) Page->SetPanelActive(Active);
        if (auto* System = qobject_cast<CSystemView*>(State->SystemView)) System->SetPanelActive(Active);
        if (auto* Environment = qobject_cast<CEnvironmentView*>(State->SystemView)) Environment->SetPanelActive(Active);
        if (auto* Registry = qobject_cast<CRegistryView*>(State->SystemView)) Registry->SetPanelActive(Active);
    }
    updateActiveAppearance();
}

void CmpPanel::updateActiveAppearance()
{
    if (tabs_) tabs_->setPaneActive(activePanel_ || alone_);
    if (path_) path_->SetPaneActive(activePanel_);
    syncRecycle();
}

void CmpPanel::OnColorSchemeChanged( const TyColorScheme& ColorScheme )
{
    darkTheme_ = ColorScheme.IsDarkMode;
    updateActiveAppearance();
    for( const auto& State : vecTabStates )
    {
        if( State->View == nullptr )
            continue;

        State->View->ApplyColorScheme( ColorScheme );
        if( State->SystemView ) State->SystemView->ApplyColorScheme( ColorScheme );
    }

    if (const auto State = vecTabStates.value(ui.tabWidget->currentIndex()); State && State->Model) {
        if (State->Model->GetRoot()) processVolumeStatusText(State->Model->GetRoot());
        if (tabs_) syncPanelChrome();
        processPanelStatusText();
    }
}


void CmpPanel::OnChangedDirectory(const QString& CurrentPath)
{
    int Index = ui.tabWidget->currentIndex();
    if (sender()) for (int Candidate = 0; Candidate < vecTabStates.size(); ++Candidate)
        if (vecTabStates[Candidate]->Model == sender()) { Index = Candidate; break; }
    if (Index < 0 || Index >= vecTabStates.size()) return;
    const auto State = vecTabStates[Index]; const auto Model = static_cast<CFSModel*>(State->Model);
    // 잠근 폴더로 되돌린 탭에 늦게 온 응답이다. 다시 볼 때 새로 읽는다.
    if (State->pending_) return;
    auto Location = Model->WorkspaceLocation();
    if (Location.kind_ == hc::storage::LocatorKind::Plugin) Location.root_ = hc::workspace::PluginPath(Location).toStdString();
    if (auto& Lock = State->workspace_.lock_; Lock.kind_ != hc::workspace::TabLockKind::None && !State->tool_) {
        const bool Settling = Model->HasPlaceholder() ? State->lockSettling_ : std::exchange(State->lockSettling_, false);
        if (hc::workspace::SamePlace(Location, Lock.location_)) State->lockKept_.reset();
        else if (Settling) Lock.location_ = Location;
        else if (Lock.kind_ == hc::workspace::TabLockKind::Closed && vecTabStates.size() < 64) {
            splitLockedTab(State);
            Index = int(vecTabStates.indexOf(State));
        }
    }
    const auto Requested = Model->property("hc.historyTarget");
    if (!Model->GetRoot() || !Model->GetRoot()->property("hc.git.mount").isValid())
        hc::workspace::RecordNavigation(State->workspace_, Location, Requested.isValid() ? Requested.toInt() : -1);
    Model->setProperty("hc.historyTarget", {});
    QJsonObject Connection{{"provider", QString{}}, {"nativeRoot", QString{}}};
    if (RemotePanel::IsRemote(Location)) {
        State->workspace_.location_ = Location;
        State->workspace_.provider_.clear(); State->workspace_.nativeRoot_.clear();
    } else if (Location.kind_ == hc::storage::LocatorKind::Archive || Location.kind_ == hc::storage::LocatorKind::Plugin || State->searchOrigin_) {
        const auto Current = CaptureWorkspace(Index).tabs_.front();
        State->workspace_.location_ = Current.location_;
        Connection = {{"provider", Current.provider_}, {"nativeRoot", Current.nativeRoot_}};
    } else State->workspace_.location_ = Location;
    State->workspace_.historyConnections_.insert(hc::workspace::LocationKey(Location), Connection);
    QSet<QString> Retained;
    for (const auto& Item : State->workspace_.history_) Retained.insert(hc::workspace::LocationKey(Item));
    for (const auto& Key : State->workspace_.historyConnections_.keys())
        if (!Retained.contains(Key)) State->workspace_.historyConnections_.remove(Key);
    // Labels are lexical: no existence/volume probe on the UI thread.
    auto Label = QDir::fromNativeSeparators(CurrentPath).section('/', -1);
    git_->DirectoryChanged(Model, Location);
    if (hc::git::IsGit(Location)) {
        git_->Title(Index, Location);
    } else if (RemotePanel::IsRemote(Location)) {
        ui.tabWidget->setTabText(Index, RemotePanel::TabText(Location, ConnectionProfiles()));
        ui.tabWidget->setTabToolTip(Index, RemotePanel::Readable(RemotePanel::Path(Location)));
    } else if (!State->tool_ && !setPluginTabText(Index, CurrentPath)) { ui.tabWidget->setTabText(Index, Label.isEmpty() ? QDir::toNativeSeparators(CurrentPath) : Label); ui.tabWidget->setTabToolTip(Index, QDir::toNativeSeparators(CurrentPath)); }
    // 덮인 탭의 숨은 파일 목록이 이동해도 제목은 시스템 보기를 따른다.
    if (State->SystemView) applySystemTitle(Index);
    if (Index != ui.tabWidget->currentIndex()) { rewindLocked(Index); syncPanelChrome(); return; }
    if (history_) {
        QSignalBlocker Blocker(history_); history_->clear();
        for (const auto& Item : State->workspace_.history_) history_->addItem(hc::git::IsGit(Item) ? hc::ui::GitDisplay(QString::fromStdString(Item.root_)) : hc::wfx::Shown(RemotePanel::HistoryText(Item)));
        history_->setCurrentIndex(State->workspace_.historyIndex_);
    }
    refreshChromeTimer_.stop();
    updateWorkspaceStatus(); syncPanelChrome(); emit sig_NotifyCurrentDirectory(CurrentPath);
}


void CmpPanel::changeVolumeIndex( int index, const QString& Path )
{
    UseFileTab();
    StopEverythingSearch(false);
    // TODO: 실제 파일시스템 외의 것들은 예외처리 필요함
    const auto State = retrieveFocusState();
    if( State == nullptr )
        return;

    // 해당 탭에서 QuickView 를 표시하고 있었다면 닫고 GridView 로 전환한다.
    if( State->QuickView && !CloseQuickView(retrieveCurrentIndex()) ) return;
    keepLocked(State);
    // 드라이브를 고르면 시스템 보기를 걷고 그 드라이브 루트로 간다.
    if (TagEditor()) {
        const auto Root=ui.cbxVolume->itemData(index).value<nsHC::TySpFileSystem>();
        if (Root) ChangeCurrentPath(QDir(Root->GetRoot()).filePath(Path),{});
        return;
    }
    if (State->SystemView && !HideSystemView(retrieveCurrentIndex())) return;

    const auto ViewMode = State->View->GetViewMode();
    Q_ASSERT( ViewMode == CViewT::VM_GRID );

    const auto Fs = ui.cbxVolume->itemData(index).value<nsHC::TySpFileSystem>();
    if (!Fs) return;
    State->Model->setProperty("hc.historyTarget", {});
    emit sig_NotifyPanelActivated();

    State->Model->SetRoot( Fs );
    State->Model->SetCurrentPath( "\\" );
    if( Path.isEmpty() == true )
        State->Model->ChangeDirectory( QModelIndex() );
    else
        State->Model->ChangeDirectory( Path );

    State->View->AdjustSizeToContents();
    QTimer::singleShot( 0, [State]() {State->View->EnsureKeyboardFocusOnView(); } );

    processVolumeStatusText( Fs );
}


void CmpPanel::on_tabWidget_currentChanged(int Index)
{
    if (Index < 0 || Index >= vecTabStates.size()) return;
    markRecent(vecTabStates[Index]->workspace_.id_);
    ClearLockNotice();
    materializeTab(Index);
    emit sig_NotifyPanelActivated();
    const auto State = vecTabStates[Index];
    const bool WasPending = State->pending_;
    if (State->pending_) restoreTab(Index);
    for (int Candidate = 0; Candidate < vecTabStates.size(); ++Candidate)
    {
        // 보이지 않는 탭의 시스템 보기는 수집을 멈춘다(설정에 따라).
        if (Candidate!=Index) {
            BookPanel::Flush(Document(Candidate));
            if (TagDetail(Candidate)) CloseQuickView(Candidate);
            if (auto* Editor=TagEditor(Candidate); Editor && Editor->Detail()) emit sigTagDetailRequested(Editor,false);
            rewindLocked(Candidate);
        }
        if (auto* System = qobject_cast<CSystemView*>(vecTabStates[Candidate]->SystemView)) System->SetShown(Candidate == Index);
        if (auto* Environment = qobject_cast<CEnvironmentView*>(vecTabStates[Candidate]->SystemView)) Environment->SetShown(Candidate == Index);
        if (auto* Registry = qobject_cast<CRegistryView*>(vecTabStates[Candidate]->SystemView)) Registry->SetShown(Candidate == Index);
        if (!vecTabStates[Candidate]->Model) continue;
        // 보이지 않게 된 탭의 Everything 검색 · 평면 열거는 멈추고 그때까지의 결과를 남긴다.
        if (auto* Other = static_cast<CFSModel*>(vecTabStates[Candidate]->Model); Candidate != Index) {
            Other->StopEverythingSearch();
            if (Other->IsFlatRunning()) Other->StopFlatListing(false);
        }
        auto* CandidateModel = static_cast<CFSModel*>(vecTabStates[Candidate]->Model);
        // Retain the last active local tab alongside the current one. It collects
        // names for a quick return without updating a hidden grid.
        const bool Selected = Candidate == Index;
        CandidateModel->SetWatchEnabled(Selected && !paused_, !(Selected && !paused_) && CandidateModel->UsesDetailedDirectoryWatch());
    }
    if (WasPending || State->workspace_.view_.value("system").toObject()["kind"]=="tag") restoreSystemView(Index);
    if (git_) git_->Switched();
    if (hc::books::BookService::Existing()) BookPanel::Sync(this);
    if (!State->revealName_.isEmpty()) finishReveal(State);
    viewMode_->setVisible(!State->SystemView || TagEditor(Index));
    if (search_) { QSignalBlocker Blocker(search_); search_->setText(Search()); }
    if (history_) {
        QSignalBlocker Blocker(history_); history_->clear();
        for (const auto& Location : State->workspace_.history_) history_->addItem(hc::git::IsGit(Location) ? hc::ui::GitDisplay(QString::fromStdString(Location.root_)) : hc::wfx::Shown(RemotePanel::HistoryText(Location)));
        history_->setCurrentIndex(State->workspace_.historyIndex_);
    }
    activateRemote(Index);
    if (auto* Grid = qobject_cast<CGridView*>(State->View)) Grid->SetWide(wideColumns_);
    updateWorkspaceStatus();
    syncPanelChrome();
    processVolumeStatusText(State->Model->GetRoot());
    emit sig_NotifyCurrentDirectory(CurrentPath());
    emit sigContentChanged();
}



void CmpPanel::resizeEvent( QResizeEvent* event )
{
    QWidget::resizeEvent( event );
}

bool CmpPanel::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == path_ && (Event->type() == QEvent::Resize || Event->type() == QEvent::Show)) updateNavigationProgress();
    if (Object == ui.tabWidget && Event->type() == QEvent::Resize)
        for (auto* Panel : {workspaceError_, remoteError_})
            if (Panel && Panel->parentWidget() == ui.tabWidget) Panel->setGeometry(ui.tabWidget->rect());
    if (Object == ui.tabWidget && Event->type() == QEvent::Resize && recyclePage_) recyclePage_->setGeometry(ui.tabWidget->rect());
    // 오류 단추에 포커스가 있으면 목록의 키 처리기를 거치지 않는다. 뒤에 있는 파일을 대상으로 하는 명령은 넘기지 않는다.
    if ((Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress)
        && workspaceError_ && Object->isWidgetType() && workspaceError_->isAncestorOf(static_cast<QWidget*>(Object))) {
        auto* Key = static_cast<QKeyEvent*>(Event);
        auto* Commands = TyStCommandMgr::GetInstance();
        const auto Id = hc::ui::ShortcutCommand(*Key, Commands->Retrieve());
        if (Id.startsWith("hc.tab.") || Id.startsWith("hc.panel.") || Id == "hc.navigate.parent"
            || (Id.startsWith("hc.navigate.") && hc::ui::IsSystemViewGlobalCommand(Id))) {
            Key->accept();
            if (Event->type() == QEvent::KeyPress) Commands->ProcessKeyPressEvent(this, Key, {});
            return true;
        }
        if (Event->type() == QEvent::ShortcutOverride) return QWidget::eventFilter(Object, Event);
        if ((Key->key() == Qt::Key_Left || Key->key() == Qt::Key_Right) && Key->modifiers() == Qt::NoModifier) {
            QList<QWidget*> Row;
            for (const auto* Id : {"retry", "parent", "elevate", "back"})
                if (auto* Button = workspaceError_->action(Id); Button && Button->isVisible() && Button->isEnabled()) Row.append(Button);
            std::sort(Row.begin(), Row.end(), [](QWidget* A, QWidget* B) { return A->mapToGlobal(QPoint()).x() < B->mapToGlobal(QPoint()).x(); });
            const auto At = Row.indexOf(static_cast<QWidget*>(Object));
            if (At >= 0) {
                const auto Next = At + (Key->key() == Qt::Key_Right ? 1 : -1);
                if (Next >= 0 && Next < Row.size()) Row[Next]->setFocus(Qt::TabFocusReason);
                return true;
            }
        }
    }
    return QWidget::eventFilter(Object, Event);
}

void CmpPanel::FileDragEvent(QEvent* Event, QWidget* At)
{
    // 미리 보기나 상세가 덮고 있어도 받는 곳은 그 탭의 파일 목록이다.
    const auto State = vecTabStates.value(ui.tabWidget->currentIndex());
    if (auto* List = State && !State->tool_ && !State->SystemView ? qobject_cast<CGridView*>(State->View) : nullptr) List->HandleFileDrag(Event, At, true);
    else Event->ignore();
}

void CmpPanel::SetDetailPane(bool On)
{
    if (std::exchange(detailPane_, On) != On) syncPanelChrome();
}
void CmpPanel::SetWideColumns(bool On)
{
    wideColumns_ = On;
    // 뒤에 있는 탭은 앞으로 나올 때 맞춘다.
    const auto State = retrieveFocusState();
    if (auto* Grid = State ? qobject_cast<CGridView*>(State->View) : nullptr) Grid->SetWide(On);
}
void CmpPanel::SetPaused(bool On)
{
    if (std::exchange(paused_, On) == On) return;
    // 뒤에 있는 탭과 같다. 자세한 변경 알림을 받는 폴더는 기록만 모으고, 나머지는 다시 보일 때 확인한다.
    const auto State = retrieveFocusState();
    if (auto* Model = State ? static_cast<CFSModel*>(State->Model) : nullptr)
        Model->SetWatchEnabled(!On, On && Model->UsesDetailedDirectoryWatch());
}
void CmpPanel::SetAlone(bool On)
{
    if (std::exchange(alone_, On) != On) updateActiveAppearance();
}
void CmpPanel::SetBare(bool On)
{
    if (std::exchange(bare_, On) == On) return;
    ui.verticalLayout->setContentsMargins(On ? 0 : SideMargin, 0, On ? 0 : SideMargin, 0);
    syncPanelChrome();
}
// 미리 보기는 제 도구 줄에 파일 정보를 보인다. 목록의 상태 줄은 목록이 보일 때만 쓴다. 단독 모드의 상세 칸도 목록이 아니다.
// 태그 상세가 온라인 자료의 출처를 알려야 할 때만 이 줄을 남긴다. 저장 상태는 상세 칸 아래쪽에 있다.
void CmpPanel::syncStatusRow()
{
    if (!status_) return;
    const auto State = retrieveFocusState();
    const bool Preview = State && qobject_cast<const CQuickView*>(State->QuickView);
    const bool Job = jobRow_ && !jobRowOwner_.isEmpty();
    if (jobRow_) jobRow_->setVisible(Job && !Preview && !bare_);
    auto* Books = BookPanel::Current(this);
    const bool Hide = (Books && !Books->IsShelf()) || (State && State->QuickView && State->QuickView->objectName() == "books.error");
    status_->setVisible(!Hide && !Job && !Preview && !bare_ && (!detailPane_ || TagDetail() && !TagDetail()->StatusHint().isEmpty()));
}

void CmpPanel::updateNavigationProgress()
{
    if (!navigationProgress_ || !path_) return;
    const auto State = vecTabStates.value(ui.tabWidget->currentIndex());
    const auto Model = State && !State->SystemView ? static_cast<CFSModel*>(State->Model) : nullptr;
    const auto View = State && !State->SystemView ? static_cast<CGridView*>(State->View) : nullptr;
    const bool ColorsPending = Model && View && !Model->AreFileColorsReady(View->VisibleSourceRows());
    // Background change notifications keep the accepted listing visible. Do not
    // flash navigation/color progress on every write to a downloading file.
    const bool Busy = Model && !Model->IsAutomaticRefresh()
        && (Model->IsLoading() || Model->property("hc.restorePending").toBool() || (ColorsPending && !State->automaticSnapshot_));
    navigationProgress_->setGeometry(2, qMax(0, path_->height() - 4), qMax(0, path_->width() - 4), 3);
    navigationProgress_->setVisible(Busy);
    if (Busy) {
        navigationProgress_->setAccessibleName(ColorsPending && !Model->IsLoading() ? tr("파일 색상 적용 중…") : State->navigationStatus_);
        navigationProgress_->setToolTip(State->navigationStatus_ + "\n" + QDir::toNativeSeparators(State->navigationTarget_));
        navigationProgress_->raise();
    }
}


void CmpPanel::initializeUIs()
{
    setMinimumWidth(240);
    ui.verticalLayout->setContentsMargins(SideMargin, 0, SideMargin, 0);
    ui.verticalLayout->setSpacing(2);
    ui.lblVolumeStatus->setMinimumWidth(0);
    ui.lblVolumeStatus->setMaximumWidth(QWIDGETSIZE_MAX);
    ui.lblVolumeStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui.lblVolumeStatus->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui.btnGridStyle->hide(); ui.cbxVolume->hide();
    ui.tabWidget->tabBar()->hide();
    ui.frmFooter->hide();
    tabs_ = new fm::ui::PanelTabStrip(this); tabs_->setObjectName("hc.panelTabs");
    tabs_->tabBar()->setElideMode(Qt::ElideRight);
    ui.verticalLayout->insertWidget(0, tabs_);
    drive_ = new fm::ui::DriveButton(ui.frmHDR); drive_->setObjectName("hc.panelDrive");
    auto* Drives = new QMenu(drive_); drive_->setMenu(Drives);
    connect(Drives, &QMenu::aboutToShow, this, [this, Drives] {
        if (!RegistryView()) RefreshVolumeList(); Drives->clear();
        // 위치 메뉴(설계 7.6): 묶음 이름, 드라이브 오른쪽의 여유 / 전체 용량, 시스템 보기, 안내 줄.
        const auto Header = [Drives](const QString& Text) {
            auto* Item = Drives->addAction(Text); Item->setEnabled(false); Item->setObjectName("hc.location.header");
            Item->setProperty("fm.menuCaption", true);
            auto Font = QApplication::font("QMenu");
            Font.setPointSizeF(std::max(7.0, Font.pointSizeF() - 1.5));
            Item->setFont(Font);
        };
        if (RegistryView()) {
            Header(tr("하이브"));
            for (const auto* Hive : {"HKEY_CLASSES_ROOT", "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE", "HKEY_USERS", "HKEY_CURRENT_CONFIG"}) {
                auto* Action = Drives->addAction(QString::fromLatin1(Hive));
                connect(Action, &QAction::triggered, this, [this, Path = QString::fromLatin1(Hive)] { if (auto* View = RegistryView()) View->Navigate(Path); });
            }
            Header(tr("즐겨찾기 · regedit와 공유"));
            auto* Registry = RegistryView();
            const auto Store = hc::registry::RegistryFavorites::SharedLocation();
            const auto* Cached = Registry->Service()->Cached(Store);
            const auto Favorites = Cached && Cached->loaded && Cached->snapshot
                ? hc::registry::RegistryFavorites::Decode(Cached->snapshot.value, hc::registry::View(Registry->CaptureState()["view"].toInt()))
                : QList<hc::registry::RegistryFavorite>();
            int Number = 0;
            for (const auto& Favorite : Favorites) {
                const auto Prefix = Number < 10 ? QString("&%1 ").arg((++Number) % 10) : QString();
                auto* Action = Drives->addAction(Prefix + QString(Favorite.name).replace('&', "&&"));
                Action->setToolTip(Favorite.location.Path()); Action->setProperty("registryPath", Favorite.location.Path());
                connect(Action, &QAction::triggered, this, [this, Path = Favorite.location.Path()] { if (auto* View = RegistryView()) View->Navigate(Path); });
            }
            if (Favorites.isEmpty()) Drives->addAction(Cached && Cached->loaded ? tr("저장된 즐겨찾기 없음") : tr("즐겨찾기 불러오는 중…"))->setEnabled(false);
            Registry->Service()->Request(Store, true);
        } else Header(tr("드라이브"));
        const auto SizeStyle = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true));
        for (int Index = 0; !RegistryView() && Index < ui.cbxVolume->count(); ++Index) {
            const auto Text = ui.cbxVolume->itemText(Index);
            const auto Fs = ui.cbxVolume->itemData(Index).value<nsHC::TySpFileSystem>();
            // 연결 · 시스템 보기와 같은 단색 그림(시안 Location).
            auto* Action = Drives->addAction(fm::style::themedGlyphIcon(Fs && Fs->IsRemote() ? fm::style::Glyph::Network : fm::style::Glyph::Drive, Drives), Text);
            Action->setProperty("fm.labelColumn", 32);
            const auto Root = Fs ? Fs->GetRoot() : QString{};
            connect(Action, &QAction::triggered, this, [this, Root] { ChangeVolume(Root); });
            if (!Fs) continue;
            // 네트워크 드라이브는 메뉴를 열 때 연결을 시도하지 않는다.
            if (Fs->IsRemote()) { Action->setText(Text + '\t' + tr("네트워크")); continue; }
            if (Fs->GetCate() != nsHC::FS_CATE_LOCAL || Root.size() < 2 || Root[1] != ':') continue;
            if (const auto Known = capacityText_.value(Root); !Known.isEmpty()) Action->setText(Text + '\t' + Known);
            auto* Watcher = new QFutureWatcher<QPair<quint64, quint64>>(Action);
            connect(Watcher, &QFutureWatcherBase::finished, Action, [this, Watcher, Action, Text, Root, SizeStyle] {
                const auto Value = Watcher->result(); Watcher->deleteLater();
                const auto Capacity = Value.second ? tr("여유 %1 / %2").arg(GetFormattedSizeText(qint64(Value.first), SizeStyle), GetFormattedSizeText(qint64(Value.second), SizeStyle)) : QString{};
                capacityText_.insert(Root, Capacity);
                Action->setText(Capacity.isEmpty() ? Text : Text + '\t' + Capacity);
            });
            Watcher->setFuture(QtConcurrent::run([Root] {
                ULARGE_INTEGER Available{}, Total{};
                const auto Path = Root.endsWith('\\') ? Root : Root + '\\';
                // 매체가 없는 드라이브는 대화 상자 없이 실패한다.
                const auto Previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
                const bool Ok = GetDiskFreeSpaceExW(reinterpret_cast<LPCWSTR>(Path.utf16()), &Available, &Total, nullptr);
                SetErrorMode(Previous);
                return Ok ? qMakePair(quint64(Available.QuadPart), quint64(Total.QuadPart)) : qMakePair(quint64(0), quint64(0));
            }));
        }
        if (!RegistryView()) { addRecycleLocations(Drives); git_->AddLocations(Drives); }
        addPeerLocations(Drives);
        // 시스템 보기도 위치로 고른다. 드라이브를 고르면 보기를 걷고 그 루트로 간다.
        Drives->addSeparator();
        Header(tr("연결"));
        const auto Profiles = ConnectionProfiles()["items"].toArray();
        const auto &Recent = RemotePanel::Sessions::Shared().recent_;
        QList<QJsonObject> Ordered;
        for (const auto &Value : Profiles) Ordered << Value.toObject();
        const auto Rank = [&](const auto &Item) {
            const auto Index = Recent.indexOf(Item["id"].toString());
            return Index < 0 ? Recent.size() : Index;
        };
        std::stable_sort(Ordered.begin(), Ordered.end(), [&](const auto &A, const auto &B) { return Rank(A) < Rank(B); });
        auto *Group = Drives;
        for (qsizetype Row = 0; Row < Ordered.size(); ++Row) {
            if (Row == 3) Group = Drives->addMenu(tr("다른 연결") + '\t' + tr("%1개").arg(Ordered.size() - Row));
            RemotePanel::ConnectionAction(Group, Ordered[Row], [this](const QString &Uri) { ChangeCurrentPath(Uri, {}); });
        }
        RemotePanel::AddConnection(Drives, window());
        if (const auto At = RemotePanel::ParsePath(CurrentPath()); At && RemotePanel::IsRemote(*At)) {
            const auto Key = RemotePanel::Id(*At);
            auto* Close = Drives->addAction(tr("연결 끊기"));
            Close->setObjectName("hc.location.disconnect");
            connect(Close, &QAction::triggered, this, [this, Key] { disconnectRemote(Key); });
        }
        Drives->addSeparator();
        Header(tr("시스템"));
        const auto* Current = SystemView();
        for (const auto& [Kind, Label, Note, Id] : {std::tuple{0, tr("프로세스"), tr("프로세스 트리"), "hc.system.processes.open"},
                                                    std::tuple{1, tr("서비스"), tr("Win32 서비스 · 드라이버"), "hc.system.services.open"},
                                                    std::tuple{2, tr("레지스트리"), tr("키 · 값 편집"), "hc.system.registry.open"},
                                                    std::tuple{3, tr("환경 변수"), tr("적용 결과 · Path 점검"), "hc.navigate.systemEnvironment"}}) {
            const bool Here = Kind == 3 ? EnvironmentView() != nullptr : Kind == 2 ? RegistryView() != nullptr : Current && int(Current->ViewKind()) == Kind;
            // 시스템 보기는 주 메뉴(도구 › 시스템 도구)와 같은 단색 그림(시안 hc-08). 메뉴 안에서만 쓰는 액션이라 아이콘을 바로 단다.
            auto* Action = Drives->addAction(fm::style::menuIcon(hc::ui::MenuIconKey(QString::fromLatin1(Id)), Drives), Label + '\t' + (Here ? tr("현재 위치") : Note));
            Action->setObjectName(QString("hc.location.") + Id);
            Action->setCheckable(true);
            Action->setChecked(Here);
            connect(Action, &QAction::triggered, this, [this, Kind] { if (Kind == 3) ShowEnvironmentView(); else if (Kind == 2) ShowRegistryView(); else ShowSystemView(Kind); });
        }
        Drives->addSeparator();
        auto* Hint = Drives->addAction(RegistryView() ? tr("하이브를 고르면 현재 레지스트리 탭에서 엽니다 · Alt+F1/Alt+F2") : tr("드라이브를 고르면 이 탭이 그 드라이브로 갑니다. 다른 PC의 드라이브도 같습니다 · Alt+F1/Alt+F2"));
        Hint->setEnabled(false); Hint->setObjectName("hc.location.hint");
        Hint->setProperty("fm.menuCaption", true);
        Hint->setProperty("fm.menuNote", true);
        Hint->setFont(fm::style::pixelFont(Drives->font(), 12));
        syncPanelChrome();
    });
    ui.horizontalLayout->insertWidget(0, drive_);
    ui.horizontalLayout->setSpacing(4);
    // Inset the drive row like the tab strip so the drive button lines up under the first tab
    // instead of jutting out at the panel edge. The strip updates its own inset first on theme changes.
    const auto AlignHeader = [this] {
        const auto Inset = tabs_->layout()->contentsMargins();
        ui.horizontalLayout->setContentsMargins(Inset.left(), 0, Inset.right(), 0);
    };
    AlignHeader();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, AlignHeader);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] {
        if (!tabs_ || !hc::books::BookService::Existing()) return;
        auto* Bar = tabs_->tabBar();
        for (int Index = 0; Index < qMin(Bar->count(),int(vecTabStates.size())); ++Index)
            if (toolIcon(Index) == "book") Bar->setTabIcon(Index,BookPanel::Icon(vecTabStates[Index]->workspace_.view_,this));
    },Qt::QueuedConnection);
    ui.horizontalLayout->setStretch(2, 1);
    viewMode_ = new fm::ui::SegmentedControl({tr("1줄"), tr("2줄"), tr("자동"), tr("썸네일")}, ui.frmHDR);
    viewMode_->setObjectName("hc.panelViewMode"); viewMode_->setSegmentSize(fm::ui::SegmentedControl::Compact);
    viewMode_->setCurrentIndex(0);
    viewMode_->setItemToolTips({tr("한 줄 목록"), tr("이름 우선 두 줄 목록"), tr("설정의 패널 폭과 잘린 이름 비율로 1줄/2줄을 전환합니다."), tr("이미지 타일 보기 · Ctrl+휠로 크기를 변경합니다.")});
    // 남는 폭은 .ui 의 끝 간격(horizontalSpacer)이 받는다 — 세그먼트는 그 뒤, 도구 줄 오른쪽 끝에 붙어 아래 경로 줄의
    // 방문 기록 단추와 오른쪽 끝이 맞는다(Carbon 시안 .ptool · .ppath).
    ui.horizontalLayout->addWidget(viewMode_);
    // 평면: 목록 방식 조각 오른쪽 끝의 켜고 끄는 조각(굵은 구분선 뒤)과 ▾ 조각. 목록 방식과 별개로 켜진다.
    // ▾: 평면 보기 옵션(표시 대상 · 깊이 · 정션)과 평면 폴더 세트. 평면 중이면 바꾸는 즉시 다시 열거한다.
    auto* FlatMenu = new QMenu(viewMode_); FlatMenu->setObjectName("hc.panelFlatMenu");
    viewMode_->setToggleItem(tr("평면"), tr("평면 보기 · 하위 폴더의 파일을 한 목록으로 봅니다 (Ctrl+B)"), FlatMenu);
    if (auto* Toggle = viewMode_->toggleButton()) { Toggle->setObjectName("hc.panelFlat"); Toggle->setAccessibleName(tr("평면 보기")); }
    if (auto* Arrow = viewMode_->toggleMenuButton()) {
        Arrow->setObjectName("hc.panelFlatMenuButton"); Arrow->setAccessibleName(tr("평면 보기 옵션"));
        Arrow->setToolTip(tr("평면 보기 옵션 · 표시 대상 · 깊이 · 평면 폴더 세트 (Alt+↓)"));
    }
    connect(viewMode_, &fm::ui::SegmentedControl::toggleClicked, this, [this] {
        emit sig_NotifyPanelActivated(); ToggleFlatView();
        // 시작하지 못했으면 조각이 눌린 상태로 남지 않게 실제 상태로 되돌린다.
        syncFlatChrome(); SetFocusView(CurrentTabIndex());
    });
    connect(FlatMenu, &QMenu::aboutToShow, this, [this, FlatMenu] { populateFlatMenu(FlatMenu); });
    connect(viewMode_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) {
        if (Index<0 || Index>4) return;
        if (Index==4) { if (!ShowTagView()) syncPanelChrome(); return; }
        if (TagEditor() && !HideSystemView()) { syncPanelChrome(); return; }
        emit sig_NotifyPanelActivated();
        if (const auto State = retrieveFocusState()) {
            auto* View = static_cast<CGridView*>(State->View);
            if (!View->SetListMode(QStringList{"one-line", "two-line", "auto", "thumbnails"}.value(Index))) syncPanelChrome();
        }
    });
    auto* Controls = pathRow_ = new QWidget(this); Controls->setObjectName("hc.panelPathRow"); auto* Layout = new QHBoxLayout(Controls);
    Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(2);
    path_ = new hc::ui::PanelPathBar(Controls); path_->setObjectName("hc.panelPath");
    connect(path_, &hc::ui::PanelPathBar::activated, this, &CmpPanel::sig_NotifyPanelActivated);
    history_ = new QComboBox(this); history_->setObjectName("hc.workspaceHistory"); history_->hide();
    // 방문 기록: 경로 칸 옆 아이콘 단추. 바로 위 평면 ▾ 조각과 크기 · 꺾쇠가 같다(테마가 바뀌면 다시 맞춘다).
    // 메뉴는 누를 때 직접 띄운다 — setMenu 를 쓰면 스타일이 메뉴 표시 꺾쇠를 하나 더 그린다.
    // 눌러도 목록의 포커스를 가져가지 않는다(Tab 으로만).
    auto* History = new fm::ui::Button(Controls); historyButton_ = History;
    History->setCompact(true); History->setAutoDefault(false);
    historyButton_->setObjectName("hc.panelHistory"); historyButton_->setToolTip(tr("방문 기록"));
    historyButton_->setFocusPolicy(Qt::TabFocus);
    historyButton_->setAccessibleName(tr("방문 기록"));
    const auto MatchFlatArrow = [this] {
        auto* Arrow = viewMode_ ? viewMode_->toggleMenuButton() : nullptr;
        if (!Arrow || !historyButton_) return;
        historyButton_->setFixedSize(Arrow->maximumWidth(), Arrow->sizeHint().height());
        historyButton_->setIcon(Arrow->icon()); historyButton_->setIconSize(Arrow->iconSize());
    };
    MatchFlatArrow();
    // 조각 아이콘은 같은 신호에서 다시 만들어진다 — 그 뒤에 옮긴다.
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, MatchFlatArrow, Qt::QueuedConnection);
    auto* HistoryMenu = new QMenu(historyButton_); HistoryMenu->setObjectName("hc.panelHistoryMenu");
    connect(historyButton_, &QPushButton::clicked, this, [this, HistoryMenu] {
        HistoryMenu->popup(historyButton_->mapToGlobal(QPoint(0, historyButton_->height())));
    });
    connect(history_, &QComboBox::activated, this, &CmpPanel::navigateHistoryIndex);
    connect(HistoryMenu, &QMenu::aboutToShow, this, [this, HistoryMenu] {
        HistoryMenu->clear(); const auto State = retrieveFocusState();
        // 최대 10개. 보통은 최근 10개, 뒤로 많이 간 상태면 현재 위치를 품은 10개를 보인다.
        const int Last = int(State->workspace_.history_.size()) - 1;
        const int Newest = std::min(Last, std::max(State->workspace_.historyIndex_ + 4, HistoryMenuItems - 1));
        const int Oldest = std::max(0, Newest - (HistoryMenuItems - 1));
        for (int Index = Newest; Index >= Oldest; --Index) {
            const auto& Location = State->workspace_.history_[Index];
            auto* Action = HistoryMenu->addAction(hc::git::IsGit(Location)
                ? hc::ui::GitDisplay(QString::fromStdString(Location.root_)).replace("&", "&&")
                : RemotePanel::Readable(RemotePanel::StoredPath(Location)));
            Action->setCheckable(true); Action->setChecked(Index == State->workspace_.historyIndex_);
            connect(Action, &QAction::triggered, this, [this, Index] { navigateHistoryIndex(Index); });
        }
    });
    flatChip_ = new QToolButton(Controls); flatChip_->setObjectName("hc.panelFlatChip");
    flatChip_->setAutoRaise(true); flatChip_->setCursor(Qt::PointingHandCursor); flatChip_->hide();
    flatChip_->setFixedHeight(24);  // 방문 기록 단추와 같은 높이: 경로 줄 높이를 바꾸지 않는다.
    connect(flatChip_, &QToolButton::clicked, this, [this] { emit sig_NotifyPanelActivated(); StopFlatView(true); SetFocusView(CurrentTabIndex()); });
    Layout->addWidget(path_, 1); Layout->addWidget(flatChip_); Layout->addWidget(historyButton_);
    navigationProgress_ = new fm::ui::ProgressBar(path_);
    navigationProgress_->setObjectName("hc.navigation.progress");
    navigationProgress_->setThickness(fm::ui::ProgressBar::ThinBar); navigationProgress_->setCompact(true);
    navigationProgress_->setRange(0, 0); navigationProgress_->setTextVisible(false); navigationProgress_->setFixedHeight(3);
    navigationProgress_->setFocusPolicy(Qt::NoFocus); navigationProgress_->setAttribute(Qt::WA_TransparentForMouseEvents);
    navigationProgress_->hide(); path_->installEventFilter(this);
    ui.verticalLayout->insertWidget(2, Controls);
    search_ = new QLineEdit(this); search_->setObjectName("hc.workspaceSearch"); search_->hide();
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& Text) { SetSearch(Text); });
    connect(path_, &fm::ui::BreadcrumbBar::pathEntered, this, [this](const QString& Path) {
        emit sig_NotifyPanelActivated();
        if (path_->HasNamedPath() && hc::git::IsGit(CurrentPath()) &&
            Path == QString(path_->accessibleDescription()).replace(" › ", "\\")) return;
        // 다른 사용자의 휴지통도 실제 경로는 같다. 앞 조각을 누르면 내 휴지통으로 돌아간다.
        if (const auto View = RecycleView(); path_->HasNamedPath() && View.kind_ == hc::recycle::PanelView::Kind::Others && Path == CurrentPath())
            emit sigRecycleCommandRequested("hc.recycle.open");
        else if (auto* Registry = RegistryView()) Registry->Navigate(Path); else ChangeCurrentPath(Path, {});
        SetFocusView(CurrentTabIndex());
    });
    connect(tabs_, &fm::ui::PanelTabStrip::newTabRequested, this, [this] { emit sig_NotifyPanelActivated(); AddTab(); SetFocusView(CurrentTabIndex()); });
    connect(tabs_->tabBar(), &QTabBar::currentChanged, this, [this](int Index) {
        const auto Id = tabs_->tabBar()->tabData(Index).toString();
        for (int Candidate = 0; Candidate < vecTabStates.size(); ++Candidate)
            if (vecTabStates[Candidate]->workspace_.id_ == Id) { ActivateTab(Candidate); break; }
    });
    connect(tabs_->tabBar(), &QTabBar::tabMoved, this, [this](int From, int To) {
        { QSignalBlocker Blocker(ui.tabWidget);
          ui.tabWidget->tabBar()->moveTab(From, To); vecTabStates.move(From, To); }
        on_tabWidget_currentChanged(ui.tabWidget->currentIndex()); emit sigViewSettingsChanged();
    });
    workspaceError_ = new fm::ui::ErrorPanel(fm::ui::ErrorPanel::Inline, this); workspaceError_->setObjectName("hc.workspaceError");
    workspaceError_->setClosable(true);
    workspaceError_->addAction("parent", tr("상위 폴더로"), fm::ui::ErrorPanel::Primary)->setObjectName("hc.workspaceParent");
    workspaceError_->addAction("back", tr("이전 위치로"))->setObjectName("hc.workspaceBack");
    workspaceError_->addAction("elevate", tr("관리자 권한으로 재시도"))->setObjectName("hc.workspaceElevate");
    hc::ui::SetElevationButtonIcon(workspaceError_->action("elevate"));
    retry_ = workspaceError_->addAction("retry", tr("다시 시도"), fm::ui::ErrorPanel::Ghost); retry_->setObjectName("hc.workspaceRetry");
    ui.verticalLayout->insertWidget(3, workspaceError_);
    workspaceError_->hide();
    connect(workspaceError_, &fm::ui::ErrorPanel::actionTriggered, this, &CmpPanel::workspaceErrorAction);
    for (auto* Button : workspaceError_->findChildren<QAbstractButton*>()) Button->installEventFilter(this);
    // 알림 띠의 닫기 = 이 폴더에 머물며 오류를 접는다(대화상자 취소와 같다).
    connect(workspaceError_, &fm::ui::ErrorPanel::closeRequested, this, [this] { workspaceErrorAction("back"); });
    ui.tabWidget->installEventFilter(this);
    initializeRemote();
    initializeTerminal();
    initializePlugin();
    git_ = new GitPanel(this);
    initializeRecycle();
    status_ = new fm::ui::PanelStatusBar(this); status_->setObjectName("hc.panelStatus"); ui.verticalLayout->addWidget(status_);
    applyChromeMetrics();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &CmpPanel::applyChromeMetrics);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &CmpPanel::applyChromeMetrics);
    auto State = std::make_shared<TyTabState>(); State->Index = 0;
    State->workspace_.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    State->workspace_.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
    State->pending_ = true; vecTabStates.append(State);
    QSignalBlocker Blocker(ui.tabWidget); ui.tabWidget->addTab(new QWidget(this), tr("새 탭"));
}

void CmpPanel::ShowJobProgress(const QString& Owner, const hc::jobs::JobProgressLine* Line, std::function<void()> Stop)
{
    if (!Line) {
        if (jobRowOwner_ != Owner || !jobRow_) return;
        jobRowOwner_.clear(); jobRowStop_ = {}; syncStatusRow();
        return;
    }
    if (!jobRow_) {
        jobRow_ = new QWidget(this); jobRow_->setObjectName("hc.panelJob");
        auto* Layout = new QHBoxLayout(jobRow_); Layout->setSpacing(0);
        auto* Row = new hc::ui::JobProgressRow(jobRow_, 0.58, 520, [this] { if (jobRowStop_) jobRowStop_(); });
        Row->setObjectName("hc.panelJob.row"); Row->setFont(status_->font());
        Row->StopButton()->setToolTip(tr("압축 파일 변경을 중지합니다. 원본은 그대로 남습니다."));
        Layout->addWidget(Row);
        ui.verticalLayout->insertWidget(ui.verticalLayout->indexOf(status_), jobRow_); jobRow_->hide();
    }
    static_cast<hc::ui::JobProgressRow*>(jobRow_->findChild<QWidget*>("hc.panelJob.row"))->SetLine(*Line);
    jobRowOwner_ = Owner; jobRowStop_ = std::move(Stop);
    if (jobRow_->isHidden()) {
        // The line takes the place of the status text without moving the list.
        const int Inset = tabs_->layout()->contentsMargins().left();
        jobRow_->layout()->setContentsMargins(std::max(8, Inset), 0, std::max(8, tabs_->layout()->contentsMargins().right()), 0);
        jobRow_->setFixedHeight(status_->isVisible() ? status_->height() : status_->sizeHint().height());
        syncStatusRow();
    }
}

void CmpPanel::applyChromeMetrics()
{
    // 종이색 패널 띠(Carbon 시안 SPEC 8 · bases/main.html .pnl): 탭 32 · 도구 줄 32(드라이브 · 세그먼트 xs 24 가운데, 사이 8,
    // 여유 공간 12 px 보조 글자) · 경로 줄 32(xs 칸 24) + 아래 8 · 목록 · 상태 24. 띠 사이 간격은 없다.
    // 다른 디자인은 예전 값(간격 2 · 줄은 내용 높이).
    const auto& Colors = fm::style::themeColorsFor(this);
    const bool Paper = Colors.isPaperFluent();
    ui.verticalLayout->setSpacing(Paper ? 0 : 2);
    ui.horizontalLayout->setSpacing(Paper ? 8 : 4);
    const auto Band = [Paper](QWidget* Widget, int Height) {
        if (!Widget) return;
        if (Paper) Widget->setFixedHeight(Height);
        else { Widget->setMinimumHeight(0); Widget->setMaximumHeight(QWIDGETSIZE_MAX); }
    };
    if (git_) git_->ApplyChrome();
    Band(ui.frmHDR, 32);
    Band(pathRow_, 32 + 8);
    // 경로 줄의 좌우는 도구 줄(탭 줄 안쪽 여백)과 같게 — 경로 칸 왼쪽이 드라이브 단추와, 방문 기록 단추 오른쪽이
    // 세그먼트 오른쪽과 맞는다. 경로 칸과 단추 사이는 도구 줄과 같은 8.
    if (pathRow_) {
        const auto Inset = tabs_->layout()->contentsMargins();
        pathRow_->layout()->setContentsMargins(Inset.left(), 0, Inset.right(), Paper ? 8 : 0);
        pathRow_->layout()->setSpacing(Paper ? 8 : 2);
        if (recycleBar_) recycleBar_->SetInset(Inset.left(), Inset.right());
    }
    if (Paper) {
        ui.lblVolumeStatus->setFont(fm::style::pixelFont(font(), 12));
        auto Palette = ui.lblVolumeStatus->palette(); Palette.setColor(QPalette::WindowText, Colors[fm::style::Token::Fg2]);
        ui.lblVolumeStatus->setPalette(Palette);
    } else if (ui.lblVolumeStatus->testAttribute(Qt::WA_SetFont)) {
        ui.lblVolumeStatus->setFont(QFont()); ui.lblVolumeStatus->setAttribute(Qt::WA_SetFont, false);
        ui.lblVolumeStatus->setPalette(QPalette()); ui.lblVolumeStatus->setAttribute(Qt::WA_SetPalette, false);
    }
}

QString CmpPanel::SearchScopePath() const
{
    const int Index = ui.tabWidget->currentIndex();
    if (Index < 0 || Index >= vecTabStates.size()) return {};
    const auto State = vecTabStates[Index];
    if (!State || !State->Model || HasSystemToolView()) return {};
    const auto* Model = static_cast<CFSModel*>(State->Model);
    const auto Location = State->pending_ ? State->workspace_.location_ : Model->WorkspaceLocation();
    // HyperSearch는 등록한 PC의 폴더도 범위로 받는다. SSH 서버에는 색인이 없다.
    if (RemotePanel::IsRemote(Location)) return RemotePanel::IsPeer(Location) ? RemotePanel::Path(RemotePanel::Outside(Location)) : QString{};
    // 압축 안의 경로는 가장 안쪽 컨테이너 기준이다. 실제 파일은 바깥 컨테이너 하나뿐이다.
    if (Location.kind_ == hc::storage::LocatorKind::Archive)
        return QString::fromStdString(Location.root_);
    if (Location.kind_ != hc::storage::LocatorKind::Local && Location.kind_ != hc::storage::LocatorKind::Smb)
        return {};
    return CurrentPath();
}

QString CmpPanel::CurrentPath() const
{
    const int Index = ui.tabWidget->currentIndex();
    if (Index < 0 || Index >= vecTabStates.size()) return {};
    const auto State = vecTabStates[Index];
    const auto* Model = static_cast<CFSModel*>(State->Model);
    // Tab activation can reenter through focus events before materialization.
    if (!Model) return hc::git::IsGit(State->workspace_.location_) ? QString::fromStdString(State->workspace_.location_.root_)
        : RemotePanel::StoredPath(State->workspace_.location_);
    const auto Location = State->pending_ ? State->workspace_.location_ : Model->WorkspaceLocation();
    if (hc::git::IsGit(Location)) return QString::fromStdString(Location.root_);
    if (RemotePanel::IsRemote(Location)) return RemotePanel::Path(Location);
    return State->pending_ || Model->HasPlaceholder() ? QString::fromStdString(Location.root_) : Model->GetCurrentPathWithRoot();
}
QString CmpPanel::Search() const
{
    const int Index = ui.tabWidget->currentIndex();
    if (const auto* Book = BookPanel::Current(this)) return Book->Search();
    if (const auto* System = SystemView(Index)) return System->Search();
    if (const auto* Environment = EnvironmentView(Index)) return Environment->FilterText();
    if (const auto* Registry = RegistryView(Index)) return Registry->FilterText();
    return Index >= 0 && Index < vecTabStates.size() && vecTabStates[Index]->ProxyModel ? vecTabStates[Index]->ProxyModel->Search() : QString{};
}
QString CmpPanel::SearchMatch() const
{
    const int Index = ui.tabWidget->currentIndex();
    if (HasSystemToolView(Index)) return {};
    return Index >= 0 && Index < vecTabStates.size() && vecTabStates[Index]->ProxyModel ? vecTabStates[Index]->ProxyModel->SearchMatch() : QString{};
}
void CmpPanel::SetSearch(const QString& Query, const QString& Match)
{
    const int Index = ui.tabWidget->currentIndex(); if (Index < 0 || Index >= vecTabStates.size()) return;
    if (auto* Book = BookPanel::Current(this)) { Book->SetSearch(Query); return; }
    // 시스템 보기에서는 같은 찾기 상자가 프로세스·서비스를 거른다.
    if (auto* Environment = EnvironmentView(Index)) { Environment->SetFilter(Query); { QSignalBlocker Blocker(search_); search_->setText(Query); } processPanelStatusText(); return; }
    if (auto* Registry = RegistryView(Index)) {
        Registry->SetFilter(Query);
        { QSignalBlocker Blocker(search_); search_->setText(Query); }
        syncPanelChrome(); processPanelStatusText(); emit sigNavigationStateChanged(); return;
    }
    if (auto* System = SystemView(Index)) {
        System->SetSearch(Query);
        { QSignalBlocker Blocker(search_); search_->setText(Query); }
        syncPanelChrome(); processPanelStatusText(); emit sigNavigationStateChanged(); return;
    }
    materializeTab(Index);
    vecTabStates[Index]->ProxyModel->SetSearch(Query, Match);
    { QSignalBlocker Blocker(search_); search_->setText(Query); }
    processPanelStatusText(); emit sigNavigationStateChanged();
}
void CmpPanel::StartEverythingSearch(const QString& Query, const QString& Match, int Interval)
{
    UseFileTab();
    const auto State = retrieveFocusState(); if (!State || !State->Model || Query.isEmpty()) return;
    // Everything 검색은 파일 목록에 결과를 낸다. 시스템 보기를 걷고 시작한다.
    if (State->SystemView && !HideSystemView(ui.tabWidget->currentIndex())) return;
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (!State->searchOrigin_) {
        State->searchOrigin_ = CaptureWorkspace(CurrentTabIndex()).tabs_.front();
        auto* View = static_cast<CGridView*>(State->View);
        State->searchScroll_ = View->CaptureScrollState();
        State->searchGroups_ = View->CaptureGroupExpansion();
        View->SetEverythingPresentation(true);
        auto Profile = View->ColumnProfile();
        auto Found = std::find_if(Profile.columns_.begin(), Profile.columns_.end(), [](const auto& C) { return C.fieldId_ == "file.parentPath"; });
        hc::columns::ColumnDefinition Location;
        if (Found != Profile.columns_.end()) { Location = *Found; Profile.columns_.erase(Found); }
        Location.fieldId_ = "file.parentPath"; Location.title_ = tr("경로");
        for (auto& Width : Location.widths_) { Width.hidden_ = false; Width.unit_ = hc::view::WidthUnit::Percent; Width.value_ = 60; Width.minimum_ = 20; Width.maximum_ = 100; }
        Profile.columns_.insert(1, Location); Profile.mode_ = hc::columns::LayoutMode::NameLast;
        View->ApplyColumnProfile(Profile);
    }
    State->ProxyModel->SetSearch({});
    { const QSignalBlocker Block(search_); search_->clear(); }
    Model->StartEverythingSearch(Query, Match, Interval);
    processPanelStatusText();
}

void CmpPanel::StopEverythingSearch(bool Restore)
{
    stopEverythingSearch(CurrentTabIndex(), Restore);
}
void CmpPanel::StopEverythingSearchForModel(CFsModelT* Model)
{
    for (int Index = 0; Index < vecTabStates.size(); ++Index)
        if (vecTabStates[Index] && vecTabStates[Index]->Model == Model) { stopEverythingSearch(Index, false); return; }
}
void CmpPanel::stopEverythingSearch(int Index, bool Restore)
{
    if (Index < 0 || Index >= vecTabStates.size()) return;
    const auto State = vecTabStates[Index]; if (!State || !State->searchOrigin_) return;
    const auto Origin = *State->searchOrigin_; State->searchOrigin_.reset();
    State->flatChosen_ = {};
    // Everything 검색과 평면 보기는 같은 원래 상태를 쓴다. 어느 쪽이든 여기서 끝낸다.
    // 평면 세트는 목록 모드까지 바꾸므로 평면을 끝낼 때는 원래 목록 모드로 돌린다. Everything은 지금 모드를 이어 쓴다.
    const bool WasFlat = static_cast<CFSModel*>(State->Model)->IsFlatListing();
    static_cast<CFSModel*>(State->Model)->StopEverythingSearch(true); static_cast<CFSModel*>(State->Model)->StopFlatListing(true);
    // 아래 열 세트 복원이 남은 평면 결과를 다시 정렬하지 않도록 먼저 비운다. 원래 위치는 restoreTab · 다음 열거가 채운다.
    if (WasFlat) static_cast<CFSModel*>(State->Model)->DiscardResultRows();
    auto* View = static_cast<CGridView*>(State->View);
    View->SetEverythingPresentation(false); View->SetFlatPresentation(false); View->ClearFlatProfile();
    const auto Presentation = View->CaptureWorkspaceView().value("listPresentation");
    const auto Marks = State->workspace_;
    State->workspace_ = Origin;
    State->workspace_.name_ = Marks.name_; State->workspace_.color_ = Marks.color_; State->workspace_.lock_ = Marks.lock_;
    auto Settings = Origin.view_; if (!WasFlat) Settings["listPresentation"] = Presentation;
    View->RestoreWorkspaceView(Settings);
    if (Restore) { State->restoreSearchGroups_ = true; State->restoreSelection_ = true; restoreTab(Index); }
    else { State->searchScroll_ = {}; State->searchGroups_ = {}; State->restoreSearchGroups_ = false; }
    if (Index == CurrentTabIndex()) syncPanelChrome();
}

namespace {
// 평면 보기를 시작할 수 있는 위치: 로컬 · SMB(네트워크 드라이브)의 실제 폴더. 압축 파일 · 셸 · 플러그인,
// 드라이브 목록과 서버(공유 목록)는 제외한다.
bool FlatLocationAllowed(const hc::storage::Locator& Location)
{
    using hc::storage::LocatorKind;
    if ((Location.kind_ != LocatorKind::Local && Location.kind_ != LocatorKind::Smb) || !Location.nesting_.empty() || Location.root_.empty()) return false;
    if (hc::ui::IsDriveList(Location)) return false;
    const auto Root = QDir::toNativeSeparators(QString::fromStdString(Location.root_));
    if (Root.startsWith("\\\\") && !Root.startsWith("\\\\?\\") && Root.count('\\') < 3) return false;
    return QDir::isAbsolutePath(Root);
}
}

bool CmpPanel::CanStartFlatView()
{
    const auto State = retrieveFocusState();
    if (!State || !State->Model || !State->View || State->pending_ || State->QuickView) return false;
    const auto* Model = static_cast<const CFSModel*>(State->Model);
    if (Model->ResultSourceKind() != CFSModel::ResultSource::Everything && Model->IsLoading()) return false;
    return FlatLocationAllowed(State->searchOrigin_ ? State->searchOrigin_->location_ : Model->WorkspaceLocation());
}

bool CmpPanel::IsFlatView()
{
    const auto State = retrieveFocusState();
    return State && State->Model && static_cast<const CFSModel*>(State->Model)->IsFlatListing();
}

void CmpPanel::StartFlatView(const QStringList& Folders)
{
    const auto State = retrieveFocusState(); const int Index = CurrentTabIndex();
    if (!CanStartFlatView() || Index < 0) return;
    if (State->SystemView && !HideSystemView(Index)) return;
    auto* Model = static_cast<CFSModel*>(State->Model);
    auto* View = static_cast<CGridView*>(State->View);
    if (Model->ResultSourceKind() == CFSModel::ResultSource::Everything && State->searchOrigin_) {
        // Everything 결과에서 시작하면 검색 전 상태를 그대로 원래 상태로 삼는다. 검색용 열 배치는 걷어 낸다.
        const auto Origin = State->searchOrigin_; const auto Scroll = State->searchScroll_, Groups = State->searchGroups_;
        stopEverythingSearch(Index, false);
        State->searchOrigin_ = Origin; State->searchScroll_ = Scroll; State->searchGroups_ = Groups;
    }
    if (!State->searchOrigin_) {
        State->searchOrigin_ = CaptureWorkspace(Index).tabs_.front();
        State->searchScroll_ = View->CaptureScrollState();
        State->searchGroups_ = View->CaptureGroupExpansion();
    }
    const auto Location = State->searchOrigin_->location_;
    hc::flat::ListingOptions Options;
    Options.base_ = QString::fromStdString(Location.root_);
    Options.items_ = flatItems_; Options.maxDepth_ = flatMaxDepth_; Options.followReparse_ = flatFollowReparse_;
    if (Folders.isEmpty()) Options.roots_ = {Location};
    else for (const auto& Folder : Folders) Options.roots_.push_back({Location.kind_, QDir::toNativeSeparators(Folder).toStdString()});
    View->SetFlatPresentation(true);
    State->ProxyModel->SetSearch({});
    { const QSignalBlocker Block(search_); search_->clear(); }
    // 평면 폴더 세트는 기준 폴더로 판정한다(파일 I/O 없음). 이미 평면이면 고른 세트를 유지한다.
    if (!View->ActiveFlatProfile()) applyFlatProfile(State, Options.base_);
    // 트리는 폴더 행이 있어야 계층을 그린다.
    if (View->FlatTreeVisible()) Options.items_ = hc::flat::Items::FilesAndFolders;
    Model->StartFlatListing(std::move(Options));
    syncPanelChrome(); processPanelStatusText(); emit sigNavigationStateChanged();
}

void CmpPanel::applyFlatProfile(const TySpTabState& State, const QString& Base, const QUuid& Chosen)
{
    auto* View = static_cast<CGridView*>(State->View);
    const auto Columns = hc::settings::AppSettings().CommittedObject()["columns"].toObject();
    const auto Library = hc::columns::WithBuiltInFlatProfiles(Columns[hc::columns::FlatProfilesKey].toObject());
    const auto Selection = Columns[hc::columns::FlatSelectionKey].isObject() ? Columns[hc::columns::FlatSelectionKey].toObject() : hc::columns::DefaultFlatSelection();
    std::optional<hc::columns::FlatProfile> Profile;
    QString Source;
    if (!Chosen.isNull()) {
        Profile = hc::columns::DecodeFlatProfile(Library[hc::columns::IdText(Chosen)].toObject());
        Source = tr("수동");
    }
    if (!Profile) {
        QHash<QString, QString> Resolved;
        for (const auto& Value : Selection["rules"].toArray()) {
            const auto Token = hc::shell::ParseFolderToken(Value.toObject()["path"].toString());
            if (!Resolved.contains(Token.token_) && Token.kind_ != hc::shell::FolderToken::Kind::None && Token.kind_ != hc::shell::FolderToken::Kind::Invalid)
                Resolved[Token.token_] = hc::shell::ResolveFolderToken(Token).path_;
        }
        int Matched = -1;
        Profile = hc::columns::SelectFlatProfile(Selection, Library, QDir::fromNativeSeparators(Base),
            [&](const QString& Pattern, const QString& Path) { return hc::columns::MatchFolderCondition(QDir::fromNativeSeparators(Pattern), Path, Resolved); }, &Matched);
        Source = Matched >= 0 ? tr("자동 · %1번 조건").arg(Matched + 1) : tr("기본 세트");
    }
    // 원래 상태의 열 세트가 평면 세트의 "열 출처: 현재 탭" 기준이다.
    auto Origin = View->ActiveFlatProfile() ? View->FlatOriginProfile() : View->ColumnProfile();
    if (State->searchOrigin_) {
        const auto Layout = State->searchOrigin_->view_.value(hc::columns::WorkspaceKey).toObject();
        if (const auto Saved = hc::columns::DecodeProfile(Layout.value("definition").toObject()); Saved && hc::columns::IsSupportedProfile(*Saved)) Origin = *Saved;
    }
    if (!View->ApplyFlatProfile(*Profile, Origin, Source)) View->SetFlatPresentation(true);
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (View->FlatTreeVisible() && Model->IsFlatListing() && Model->FlatOptions().items_ != hc::flat::Items::FilesAndFolders) {
        auto Options = Model->FlatOptions(); Options.items_ = hc::flat::Items::FilesAndFolders; Model->StartFlatListing(std::move(Options));
    }
}

void CmpPanel::RefreshFlatProfiles()
{
    // 설정 저장 후: 평면 보기 중인 탭은 고른 세트(없으면 조건 판정)를 다시 적용한다.
    for (const auto& State : vecTabStates) {
        if (!State || !State->Model || !State->View || !static_cast<CFSModel*>(State->Model)->IsFlatListing()) continue;
        applyFlatProfile(State, static_cast<CFSModel*>(State->Model)->FlatBase(), State->flatChosen_);
    }
    processPanelStatusText();
}

void CmpPanel::SetFlatOptions(hc::flat::Items Items, int MaxDepth, bool FollowReparse)
{
    flatItems_ = Items; flatMaxDepth_ = MaxDepth; flatFollowReparse_ = FollowReparse;
    const auto State = retrieveFocusState();
    auto* Model = State && State->Model ? static_cast<CFSModel*>(State->Model) : nullptr;
    if (!Model || !Model->IsFlatListing()) return;
    // 표시 대상 · 깊이는 열 세트를 다시 판정하지 않고 같은 기준 폴더를 다시 열거한다.
    auto Options = Model->FlatOptions();
    Options.items_ = Items; Options.maxDepth_ = MaxDepth; Options.followReparse_ = FollowReparse;
    Model->StartFlatListing(std::move(Options));
    syncPanelChrome(); processPanelStatusText();
}

void CmpPanel::ShowFlatSkipped()
{
    const auto State = retrieveFocusState();
    const auto* Model = State && State->Model ? static_cast<const CFSModel*>(State->Model) : nullptr;
    if (!Model || !Model->IsFlatListing()) return;
    const auto& Skipped = Model->FlatStatus().skipped_;
    QStringList Lines;
    for (const auto& Item : Skipped) Lines.append(QStringLiteral("%1\t%2").arg(QDir::toNativeSeparators(Item.path_), Item.reason_));
    hc::ui::MessageDialog Box(QMessageBox::Information, tr("건너뛴 폴더"),
        Skipped.empty() ? tr("건너뛴 폴더가 없습니다.") : tr("열거하지 못한 폴더 %1개가 있습니다. 이 폴더의 항목은 목록에 없습니다.").arg(Skipped.size()),
        QMessageBox::Ok, this);
    Box.setObjectName("hc.flatSkipped"); Box.setDetailedText(Lines.join('\n')); Box.TranslateStandardButtons(); Box.exec();
}

void CmpPanel::populateFlatMenu(QMenu* Menu)
{
    Menu->clear();
    const auto State = retrieveFocusState();
    const auto* Model = State && State->Model ? static_cast<const CFSModel*>(State->Model) : nullptr;
    const bool Flat = Model && Model->IsFlatListing();
    const auto Current = Flat ? Model->FlatOptions() : hc::flat::ListingOptions{};
    const auto Items = Flat ? Current.items_ : flatItems_;
    const int Depth = Flat ? Current.maxDepth_ : flatMaxDepth_;
    const bool Follow = Flat ? Current.followReparse_ : flatFollowReparse_;
    auto* Toggle = Menu->addAction(tr("평면 보기"), this, [this] { ToggleFlatView(); });
    Toggle->setCheckable(true); Toggle->setChecked(Flat); Toggle->setEnabled(Flat || CanStartFlatView());
    Menu->addSeparator();
    auto* Show = Menu->addMenu(tr("표시 대상")); auto* ShowGroup = new QActionGroup(Show);
    for (const auto& [Value, Label] : std::initializer_list<std::pair<hc::flat::Items, QString>>{
             {hc::flat::Items::Files, tr("파일만")}, {hc::flat::Items::FilesAndFolders, tr("파일과 폴더")}, {hc::flat::Items::Folders, tr("폴더만")}}) {
        auto* Action = Show->addAction(Label, this, [this, Value, Depth, Follow] { SetFlatOptions(Value, Depth, Follow); });
        Action->setCheckable(true); Action->setChecked(Items == Value); ShowGroup->addAction(Action);
    }
    auto* DepthMenu = Menu->addMenu(tr("깊이")); auto* DepthGroup = new QActionGroup(DepthMenu);
    for (const int Value : {std::numeric_limits<int>::max(), 1, 2, 3, 5}) {
        auto* Action = DepthMenu->addAction(Value == std::numeric_limits<int>::max() ? tr("전체") : tr("%1단계").arg(Value),
            this, [this, Items, Value, Follow] { SetFlatOptions(Items, Value, Follow); });
        Action->setCheckable(true); Action->setChecked(Depth == Value); DepthGroup->addAction(Action);
    }
    auto* Reparse = Menu->addAction(tr("정션 · 심볼릭 링크 폴더 따라가기"), this, [this, Items, Depth, Follow] { SetFlatOptions(Items, Depth, !Follow); });
    Reparse->setCheckable(true); Reparse->setChecked(Follow);
    Reparse->setToolTip(tr("링크가 가리키는 폴더도 열거합니다. 같은 폴더는 한 번만 방문합니다."));
    Menu->addSeparator();
    auto* Sets = Menu->addMenu(tr("평면 폴더 세트")); Sets->setEnabled(Flat);
    if (Flat) {
        auto* SetGroup = new QActionGroup(Sets);
        const auto Columns = hc::settings::AppSettings().CommittedObject()["columns"].toObject();
        const auto Library = hc::columns::WithBuiltInFlatProfiles(Columns[hc::columns::FlatProfilesKey].toObject());
        const auto* View = static_cast<const CGridView*>(State->View);
        const auto Active = View->ActiveFlatProfile() ? View->ActiveFlatProfile()->id_ : QUuid{};
        QVector<hc::columns::FlatProfile> Profiles;
        for (auto It = Library.begin(); It != Library.end(); ++It) if (const auto Profile = hc::columns::DecodeFlatProfile(It.value().toObject())) Profiles.append(*Profile);
        std::stable_sort(Profiles.begin(), Profiles.end(), [](const auto& A, const auto& B) {
            if (hc::columns::IsBuiltInFlatProfile(A.id_) != hc::columns::IsBuiltInFlatProfile(B.id_)) return hc::columns::IsBuiltInFlatProfile(A.id_);
            return A.title_.localeAwareCompare(B.title_) < 0; });
        for (const auto& Profile : Profiles) {
            const auto Id = Profile.id_;
            auto* Action = Sets->addAction(Profile.title_, this, [this, Id] { ChooseFlatProfile(Id); });
            Action->setCheckable(true); Action->setChecked(Id == Active); SetGroup->addAction(Action);
        }
    }
    Menu->addAction(tr("열 세트 편집…"), this, [this] {
        const auto Focus = retrieveFocusState(); auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Focus || !Bridge) return;
        auto* Grid = static_cast<CGridView*>(Focus->View);
        Bridge->RunFrom(Grid, [&](CommandWindow*) {
            Bridge->ShowColumnSettings(Grid, Grid->ActiveFlatProfile() ? Grid->ActiveFlatProfile()->id_ : hc::columns::FlatBuiltInProfileId);
        });
    });
    const auto Skipped = Flat ? Model->FlatStatus().skipped_.size() : 0;
    auto* Skip = Menu->addAction(Skipped ? tr("건너뛴 폴더 %1개 보기…").arg(Skipped) : tr("건너뛴 폴더 보기…"), this, [this] { ShowFlatSkipped(); });
    Skip->setEnabled(Skipped > 0);
}

void CmpPanel::ChooseFlatProfile(const QUuid& Id)
{
    const auto State = retrieveFocusState();
    if (!State || !State->Model || !static_cast<CFSModel*>(State->Model)->IsFlatListing()) return;
    State->flatChosen_ = Id;
    applyFlatProfile(State, static_cast<CFSModel*>(State->Model)->FlatBase(), Id);
    processPanelStatusText();
}

void CmpPanel::StopFlatView(bool Restore)
{
    const auto State = retrieveFocusState();
    if (!State || !State->Model || !static_cast<CFSModel*>(State->Model)->IsFlatListing()) return;
    stopEverythingSearch(CurrentTabIndex(), Restore);
    syncPanelChrome(); processPanelStatusText(); emit sigNavigationStateChanged();
}

void CmpPanel::ToggleFlatView()
{
    if (IsFlatView()) { StopFlatView(true); return; }
    const auto State = retrieveFocusState(); if (!State || !State->Model || !State->View) return;
    // 폴더를 고른 상태면 그 폴더들만 평면으로 본다(상대 경로는 현재 폴더 기준이므로 폴더 이름부터 나온다).
    QStringList Folders;
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (!Model->IsSearchResults())
        for (const auto& Index : static_cast<CGridView*>(State->View)->SelectedSourceIndexes()) {
            const auto Item = Model->GetFileInfo(Index);
            if (!Item || !Item->storageEntry_ || Item->Name_ == ".." || !Item->storageEntry_->directory_) continue;
            Folders.append(QString::fromStdString(Item->storageEntry_->locator_.root_));
        }
    StartFlatView(Folders);
}

bool CmpPanel::StopFlatEnumeration()
{
    const auto State = retrieveFocusState();
    auto* Model = State && State->Model ? static_cast<CFSModel*>(State->Model) : nullptr;
    if (!Model || !Model->IsFlatRunning()) return false;
    Model->StopFlatListing(false); processPanelStatusText(); syncFlatChrome();
    return true;
}

QString CmpPanel::flatStatusText(const CFSModel* Model) const
{
    const auto& Status = Model->FlatStatus();
    QString Text;
    if (!Status.failure_.isEmpty()) Text = tr("평면 · %1").arg(Status.failure_);
    else if (Model->IsFlatRunning()) Text = tr("평면 · 폴더 %1개 탐색 중 · Esc 중지").arg(Status.folders_);
    else if (Status.cancelled_) Text = tr("평면 · 중지됨, 부분 결과 · F5 다시 탐색");
    else Text = tr("평면 · 폴더 %1개").arg(Status.folders_);
    if (!Status.skipped_.empty()) Text += tr(" · 건너뛴 폴더 %1개").arg(Status.skipped_.size());
    if (Model->FlatChanged()) Text += tr(" · 변경됨, F5 다시 탐색");
    return Text;
}

void CmpPanel::syncFlatChrome()
{
    if (!viewMode_ || !flatChip_) return;
    const auto State = retrieveFocusState();
    const auto* Model = State && State->Model && !State->SystemView ? static_cast<const CFSModel*>(State->Model) : nullptr;
    const bool Flat = Model && Model->IsFlatListing();
    viewMode_->setToggleChecked(Flat);
    viewMode_->setToggleEnabled(Flat || CanStartFlatView());
    const bool Commit = Model && hc::git::IsGit(Model->WorkspaceLocation());
    for (auto* Button : {viewMode_->toggleButton(), viewMode_->toggleMenuButton()}) {
        if (!Button) continue;
        if (Commit && !Button->property("hc.git.flatTip").isValid()) {
            Button->setProperty("hc.git.flatTip", Button->toolTip());
            Button->setToolTip(tr("평면 보기는 로컬 또는 SMB의 실제 폴더에서만 사용할 수 있습니다. 커밋 폴더에서는 달라진 파일만 볼 수 있습니다."));
        } else if (!Commit && Button->property("hc.git.flatTip").isValid()) {
            Button->setToolTip(Button->property("hc.git.flatTip").toString());
            Button->setProperty("hc.git.flatTip", {});
        }
    }
    flatChip_->setVisible(Flat);
    if (!Flat) return;
    const auto& Options = Model->FlatOptions();
    QStringList Parts{tr("평면")};
    if (Options.roots_.size() > 1 || (Options.roots_.size() == 1
        && QString::fromStdString(Options.roots_.front().root_).compare(Model->FlatBase(), Qt::CaseInsensitive) != 0))
        Parts.append(tr("선택한 폴더 %1개").arg(Options.roots_.size()));
    Parts.append(Options.maxDepth_ == std::numeric_limits<int>::max() ? tr("깊이 전체") : tr("깊이 %1").arg(Options.maxDepth_));
    Parts.append(Options.items_ == hc::flat::Items::Files ? tr("파일만") : Options.items_ == hc::flat::Items::Folders ? tr("폴더만") : tr("파일과 폴더"));
    flatChip_->setText(Parts.join(" · ") + QStringLiteral("  ✕"));
    flatChip_->setToolTip(tr("평면 보기를 끝내고 기준 폴더로 돌아갑니다 (Backspace)"));
}

void CmpPanel::RevealItem( const QString& Folder, const QString& Key )
{
    const auto State = retrieveFocusState(); if (!State || !State->Model || Folder.trimmed().isEmpty()) return;
    auto* View = static_cast<CGridView*>(State->View);
    // 이미 그 폴더면 이동하지 않고 커서만 옮긴다. ChangeCurrentPath는 같은 경로에서 바로 돌아온다.
    if (!static_cast<CFSModel*>(State->Model)->IsSearchResults()
        && QDir::cleanPath(Folder).compare(QDir::cleanPath(CurrentPath()), Qt::CaseInsensitive) == 0) {
        View->RestoreSelection(View->CaptureSelection(), Key); return;
    }
    ChangeCurrentPath(Folder, {});
    State->workspace_.selection_ = {}; State->workspace_.focus_ = Key; State->restoreSelection_ = true;
}

void CmpPanel::OpenSearchLocation()
{
    const auto State = retrieveFocusState(); if (!State || !State->Model || !static_cast<CFSModel*>(State->Model)->IsSearchResults()) return;
    auto* View = static_cast<CGridView*>(State->View);
    const auto Focus = View->CaptureFocus();
    for (int Row = 0; Row < State->Model->rowCount(); ++Row) {
        const auto Item = State->Model->GetFileInfo(State->Model->index(Row, 0));
        if (!Item || !Item->storageEntry_ || hc::workspace::SelectionKey(*Item->storageEntry_) != Focus) continue;
        const auto Entry = *Item->storageEntry_;
        const auto Parent = RemotePanel::IsRemote(Entry.locator_)
            ? RemotePanel::Path(RemotePanel::Up(Entry.locator_).value_or(hc::storage::Locator{}))
            : QFileInfo(QString::fromStdString(Entry.locator_.root_)).absolutePath();
        ChangeCurrentPath(Parent, {});
        State->workspace_.selection_ = {Focus}; State->workspace_.focus_ = Focus; State->restoreSelection_ = true; break;
    }
}

bool CmpPanel::CanNavigateHistory(int Offset) const
{
    if (const auto* Detail = qobject_cast<CRegistryDetailView*>(GetFocusView(CurrentTabIndex()))) {
        const auto* Registry = Detail->Source(); return Registry && (Offset < 0 ? Registry->CanBack() : Offset > 0 && Registry->CanForward());
    }
    if (const auto* Environment = EnvironmentView()) return Offset < 0 ? Environment->CanBack() : Offset > 0 && Environment->CanForward();
    if (const auto* Registry = RegistryView()) return Offset < 0 ? Registry->CanBack() : Offset > 0 && Registry->CanForward();
    const int Index = ui.tabWidget->currentIndex(); if (Index < 0 || Index >= vecTabStates.size()) return false;
    const auto State = vecTabStates[Index]; const int Target = State->workspace_.historyIndex_ + Offset;
    // 시스템 보기에서 뒤로는 덮기 전 파일 목록으로 돌아간다.
    if (Offset < 0 && State->Model && State->Model->GetRoot() &&
        (State->Model->GetRoot()->property("hc.git.changed").toBool() || State->Model->GetRoot()->property("hc.git.mount").isValid())) return true;
    if (State->SystemView && !TagEditor() && Offset < 0) return true;
    return State->Model && !static_cast<CFSModel*>(State->Model)->IsLoading() && Target >= 0 && Target < State->workspace_.history_.size();
}
void CmpPanel::NavigateHistory(int Offset)
{
    if (auto* Detail = qobject_cast<CRegistryDetailView*>(GetFocusView(CurrentTabIndex()))) {
        if (auto* Registry = Detail->Source()) { if (Offset < 0) Registry->Back(); else if (Offset > 0) Registry->Forward(); } return;
    }
    if (auto* Environment = EnvironmentView()) { if (Offset < 0) Environment->Back(); else if (Offset > 0) Environment->Forward(); return; }
    if (auto* Registry = RegistryView()) { if (Offset < 0) Registry->Back(); else if (Offset > 0) Registry->Forward(); return; }
    if (const auto State = retrieveFocusState(); State && State->SystemView && !TagEditor() && Offset < 0) { HideSystemView(); return; }
    if (const auto State = retrieveFocusState(); Offset < 0 && State && State->Model && State->Model->GetRoot() &&
        State->Model->GetRoot()->property("hc.git.changed").toBool()) { git_->Execute("hc.git.changedOnly"); return; }
    // 커밋 안에서 연 압축은 영구 방문 기록에 넣지 않는다. 상위 폴더와 같은 길로 돌아간다.
    if (const auto State = retrieveFocusState(); Offset < 0 && State && State->Model && State->Model->GetRoot() &&
        State->Model->GetRoot()->property("hc.git.mount").isValid()) {
        static_cast<CFSModel*>(State->Model)->ChangeDirectory("..");
        return;
    }
    if (CanNavigateHistory(Offset)) navigateHistoryIndex(retrieveFocusState()->workspace_.historyIndex_ + Offset);
}
void CmpPanel::navigateHistoryIndex(int Index)
{
    const auto State = retrieveFocusState();
    if (auto* Tags=TagEditor()) {
        if (Index==State->workspace_.historyIndex_ || Index<0 || Index>=State->workspace_.history_.size()
            || static_cast<CFSModel*>(State->Model)->IsLoading() || !Tags->RequestClose()) {
            const QSignalBlocker Block(history_);
            history_->setCurrentIndex(State->workspace_.historyIndex_);
            syncPanelChrome();
            return;
        }
    } else if (State->SystemView && !HideSystemView(ui.tabWidget->currentIndex())) return;
    if (State->searchOrigin_) StopEverythingSearch(false);
    if (Index < 0 || Index >= State->workspace_.history_.size() || static_cast<CFSModel*>(State->Model)->IsLoading()) return;
    emit sig_NotifyPanelActivated();
    keepLocked(State);
    auto Saved = CaptureWorkspace(ui.tabWidget->currentIndex()).tabs_.front(); Saved.location_ = State->workspace_.history_[Index];
    if (Saved.location_.kind_ == hc::storage::LocatorKind::Plugin && RemotePanel::IsRemote(Saved.location_)
        && !static_cast<CFSModel*>(State->Model)->HasPlaceholder()) {
        ChangeCurrentPath(RemotePanel::Path(Saved.location_), {});
        State->Model->setProperty("hc.historyTarget", Index);
        return;
    }
    const auto Connection = Saved.historyConnections_.value(hc::workspace::LocationKey(Saved.location_)).toObject();
    Saved.provider_ = Connection.value("provider").toString(); Saved.nativeRoot_ = Connection.value("nativeRoot").toString();
    Saved.selection_.clear(); Saved.focus_.clear(); State->workspace_ = Saved;
    State->Model->setProperty("hc.historyTarget", Index); restoreTab(ui.tabWidget->currentIndex());
}
void CmpPanel::syncPanelChrome()
{
    if (!tabs_) return;
    if (auto* Bar = findChild<QWidget*>("hc.books.layout",Qt::FindDirectChildrenOnly)) Bar->setVisible(!bare_);
    // 실패 꼬리는 파일 보기에서만(아래 파일 보기 갈래가 다시 정한다). 다른 보기 · 상세는 평소 경로.
    if (path_) path_->setTailError(false);
    applySystemTitle(CurrentTabIndex());
    auto* Bar = tabs_->tabBar(); QSignalBlocker Blocker(Bar);
    while (Bar->count() > vecTabStates.size()) Bar->removeTab(Bar->count() - 1);
    applyRecycleTitles();
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        if (Index >= Bar->count()) Bar->addTab(ui.tabWidget->tabText(Index));
        // 이동 실패(빈 상태)인 탭은 실패한 폴더 이름(시안 er-01 탭 '없는 폴더') — 표시만, 저장 · 작업 공간 이름은 그대로.
        const auto Failure = navigationFailure(Index);
        // 미리 보기 탭은 보는 파일의 이름을 보인다. 저장하는 탭 이름은 그대로 둔다.
        const auto* Quick = qobject_cast<const CQuickView*>(vecTabStates[Index]->QuickView);
        const auto& Tab = vecTabStates[Index]->workspace_;
        const bool Preview = Quick && !Quick->Title().isEmpty();
        fm::style::TabMark Mark;
        Mark.emphasis = tabs_->tabMark(Index).emphasis;
        // 미리 보기가 덮은 동안에는 탭의 이름 · 색 · 자물쇠 대신 보는 파일만 보인다.
        const auto Caption = tabCaption(Index, &Mark.note);
        if (Preview) Mark.note.clear();
        else {
            Mark.color = fm::style::TabColor(Tab.color_);
            Mark.lock = Tab.lock_.kind_ == hc::workspace::TabLockKind::None ? fm::style::TabLock::None
                : Tab.lock_.kind_ == hc::workspace::TabLockKind::Open ? fm::style::TabLock::Open : fm::style::TabLock::Closed;
        }
        const auto TabText = Preview ? Quick->Title() + (Quick->IsModified() ? QStringLiteral(" *") : QString{})
            : Failure.page_ && !Failure.fallback_ && Tab.name_.isEmpty() ? Failure.title_ : Caption;
        if (Bar->tabText(Index) != TabText) Bar->setTabText(Index, TabText);
        if (const auto Tip = tabTip(Index); Bar->tabToolTip(Index) != Tip) Bar->setTabToolTip(Index, Tip);
        if (tabs_->tabMark(Index) != Mark) tabs_->setTabMark(Index, Mark);
        if (Bar->tabData(Index) != vecTabStates[Index]->workspace_.id_) Bar->setTabData(Index, vecTabStates[Index]->workspace_.id_);
        if (const auto Icon = toolIcon(Index); Icon.isEmpty()) tabs_->setTabGlyph(Index, tabGlyph(Index));
        else if (Icon == "book") {
            if (tabs_->tabMenuIcon(Index) != Icon) tabs_->setTabMenuIcon(Index,Icon);
            Bar->setTabIcon(Index,BookPanel::Icon(Tab.view_,this));
        } else tabs_->setTabMenuIcon(Index, Icon);
        syncRemoteTab(Index);
        vecTabStates[Index]->Index = Index;
    }
    Bar->setCurrentIndex(ui.tabWidget->currentIndex());
    emit sigTabsChanged();
    const auto State = retrieveFocusState();
    const bool DetailShown = State && State->QuickView && State->QuickView->GetViewMode() == CViewT::VM_DETAIL;
    const bool PreviewShown = State && qobject_cast<const CQuickView*>(State->QuickView);
    syncRecycle();
    tabs_->setVisible(!TagDetail() && !detailPane_ && !bare_);
    if (DetailShown)
        if (auto* Close = State->QuickView->findChild<QWidget*>(hc::ui::DetailCloseName)) Close->setVisible(detailPane_);
    if (auto* Tags = TagDetail()) Tags->SetPane(detailPane_);
    syncStatusRow();
    syncPluginHeader();
    if (git_ && git_->Sync()) { emit sigNavigationStateChanged(); return; }
    if (syncTerminal()) { emit sigNavigationStateChanged(); return; }
    // 레지스트리와 환경 변수는 자기 주소 줄이 있고, 프로세스와 서비스는 옮겨 다닐 경로가 없다. 같은 말을 두 줄에 쓰지 않는다.
    const bool OwnAddress = !DetailShown && (RegistryView() || EnvironmentView());
    const bool NoPath = !DetailShown && HasSystemToolView() && !TagEditor();
    drive_->setMenuIcon(!DetailShown && qobject_cast<const CSystemView*>(State ? State->SystemView : nullptr) ? toolIcon(CurrentTabIndex()) : QString{});
    ui.frmHDR->setVisible(!BookPanel::Current(this) && !TagDetail() && !IsToolTab() && !detailPane_ && !PreviewShown && !OwnAddress);
    path_->parentWidget()->setVisible(!TagDetail() && !IsToolTab() && !detailPane_ && !PreviewShown && !OwnAddress && !NoPath);
    if (IsToolTab()) {
        syncDocument();
        path_->setFullPath(ui.tabWidget->tabText(CurrentTabIndex()), false); viewMode_->hide(); historyButton_->setEnabled(false);
        emit sigNavigationStateChanged();
        return;
    }
    if (TagDetail()) {
        path_->setFullPath(tr("태그 상세"),false);
        viewMode_->hide();
        drive_->setText(tr("태그 상세"));
        historyButton_->setEnabled(false);
        emit sigNavigationStateChanged();
        return;
    }
    if (State && qobject_cast<CEnvironmentDetailView*>(State->QuickView)) {
        path_->setFullPath(tr("환경 변수 상세"), false); viewMode_->setVisible(false); drive_->setText(tr("환경 변수 상세")); historyButton_->setEnabled(false); emit sigNavigationStateChanged(); return;
    }
    if (const auto* Detail = State ? qobject_cast<CRegistryDetailView*>(State->QuickView) : nullptr) {
        path_->SetBreadcrumbsEnabled(false);
        path_->setFullPath(Detail->Location() ? Detail->Location()->Path() : tr("레지스트리 상세"), false);
        viewMode_->setVisible(false); drive_->setText(tr("레지스트리 상세"));
        historyButton_->setEnabled(false); ui.lblVolumeStatus->clear();
        emit sigNavigationStateChanged(); return;
    }
    if (const auto* Environment = EnvironmentView()) {
        path_->SetBreadcrumbsEnabled(false); path_->setFullPath(Environment->PathText(), false); viewMode_->setVisible(false); drive_->setText(tr("환경 변수")); historyButton_->setEnabled(false); emit sigNavigationStateChanged(); return;
    }
    if (const auto* Registry = RegistryView()) {
        path_->SetBreadcrumbsEnabled(false); path_->setFullPath(Registry->PathText(), false);
        viewMode_->setVisible(false); drive_->setText(tr("레지스트리"));
        historyButton_->setEnabled(false);
        emit sigNavigationStateChanged(); return;
    }
    if (const auto* System = State ? qobject_cast<const CSystemView*>(State->SystemView) : nullptr) {
        path_->SetBreadcrumbsEnabled(false);
        path_->setFullPath(System->PathText(), false);
        viewMode_->setVisible(false);
        drive_->setText(System->ViewKind() == CSystemView::Kind::Processes ? tr("프로세스") : tr("서비스"));
        historyButton_->setEnabled(!State->workspace_.history_.isEmpty());
        emit sigNavigationStateChanged();
        return;
    }
    if (!State || !State->Model || !State->View) return;
    const auto* SearchModel = static_cast<CFSModel*>(State->Model);
    const auto Kind = SearchModel->WorkspaceLocation().kind_;
    // 평면 보기는 기준 폴더 경로를 그대로 보이고 옆의 상태 칩으로 표시한다.
    const bool Everything = SearchModel->ResultSourceKind() == CFSModel::ResultSource::Everything;
    path_->SetBreadcrumbsEnabled(!Everything
        && (RemotePanel::IsRemote(SearchModel->WorkspaceLocation()) || Kind == hc::storage::LocatorKind::Local || Kind == hc::storage::LocatorKind::Smb));
    auto DisplayPath = CurrentPath();
    if (Kind == hc::storage::LocatorKind::Archive) {
        // CurrentPath is relative to the innermost container for storage I/O.
        // Show every container boundary so even its root has a visible path.
        DisplayPath = ArchiveDisplayPath(SearchModel->WorkspaceLocation());
    }
    if (const auto Bin = Everything ? hc::recycle::PanelView{} : RecycleView(); !Bin.crumbs_.empty()) {
        QList<QPair<QString, QString>> Names;
        for (const auto& Crumb : Bin.crumbs_) Names.append({Crumb.label_, Crumb.path_});
        path_->SetBreadcrumbsEnabled(true); path_->SetNamedPath(DisplayPath, Names);
    } else path_->setFullPath(Everything ? tr("색인 검색 · %1").arg(SearchModel->EverythingQuery()) : DisplayPath, !Everything);
    // 이동 실패 표시(경로 막대 실패 꼬리 · 실패한 경로)는 평소 경로 위에 덮는다.
    if (const auto Failure = navigationFailure(ui.tabWidget->currentIndex()); Failure.page_) {
        if (!Failure.fallback_) path_->setFullPath(Failure.path_);
        path_->setTailError(true, tr("열지 못한 위치"));
        failureChromeShown_ = !Failure.fallback_;
    } else { path_->setTailError(false); failureChromeShown_ = false; }
    syncFlatChrome();
    { QSignalBlocker ViewBlocker(viewMode_);
      auto* View = static_cast<CGridView*>(retrieveFocusState()->View);
      const bool Tags=TagEditor() || hc::tag::TagView::Enabled();
      if (Tags!=(viewMode_->items().size()==5)) {
          QStringList Items{tr("1줄"),tr("2줄"),tr("자동"),tr("썸네일")};
          if (Tags) Items.append(tr("태그"));
          viewMode_->setItems(Items);
      }
      viewMode_->setVisible(!State->SystemView || TagEditor());
      viewMode_->setCurrentIndex(TagEditor() ? 4 : int(QStringList{"one-line", "two-line", "auto", "thumbnails"}.indexOf(View->ListMode())));
      viewMode_->button(2)->setToolTip(tr("자동 → %1 · 패널 폭과 잘린 이름 비율 기준").arg(View->IsTwoLine() ? tr("2줄") : tr("1줄"))); }
    const auto Fs = ui.cbxVolume->currentData().value<nsHC::TySpFileSystem>();
    const auto Where = SearchModel->WorkspaceLocation();
    drive_->setProperty("fm.remote", RemotePanel::IsRemote(Where));
    drive_->setProperty("fm.computer", false);
    drive_->update();
    if (git_->Header(Where)) {
    } else if (syncPeerDrive(Where)) {
    } else if (RemotePanel::IsRemote(Where)) {
        const auto Name = RemotePanel::Profile(ConnectionProfiles(), RemotePanel::Id(Where))["name"].toString();
        drive_->setText(Name.isEmpty() ? RemotePanel::Id(Where) : Name);
    } else drive_->setText(Fs ? QDir::toNativeSeparators(Fs->GetRoot()) : tr("위치"));
    syncRemoteHeader();
    syncPluginLocation();
    historyButton_->setEnabled(!retrieveFocusState()->workspace_.history_.isEmpty());
    emit sigNavigationStateChanged();
}

int CmpPanel::retrieveCurrentIndex() const
{
    return ui.tabWidget->currentIndex();
}

CmpPanel::TySpTabState CmpPanel::retrieveFocusState()
{
    const auto Index = ui.tabWidget->currentIndex();
    if (Index < 0 || Index >= vecTabStates.size()) return {};
    return vecTabStates[Index];
}

CViewT* CmpPanel::retrieveFocusView() const
{
    const auto Current = retrieveCurrentIndex();
    if( Current < 0 || Current >= vecTabStates.size() )
        return {};

    const auto& State = vecTabStates.value( Current );
    if( State->QuickView != nullptr )
        return State->QuickView;
    if( State->SystemView != nullptr )
        return State->SystemView;

    return State->View;
}

QPoint CmpPanel::retrieveMenuPoint( const QPoint& GlobalCursor, QModelIndex SrcIndex )
{
    QPoint Pos( GlobalCursor );
    const auto View = retrieveFocusView();

    do
    {
        if( View->GetViewMode() != CViewT::VM_GRID )
            break;
        
        const auto GridViewBase = qobject_cast< CGridView* >( View )->BaseView();
        const auto Row = GridViewBase->getRow( SrcIndex );

        if( SrcIndex.isValid() == false || Row.isValid() == false )
            return Pos;

        QRect GlobalRowRect;
        const auto Grid = GridViewBase->grid();
       
        for( const auto& Info : Grid->hitInfoAll() )
        {
            if( Info.info() != GridHitInfo::Cell )
                continue;

            if( Info.row().rowIndex() != Row.rowIndex() )
                continue;

            if( Info.columnIndex() == 0 )
            {
                GlobalRowRect.setTopLeft( Grid->mapToGlobal( Info.rect().topLeft() ) );
                GlobalRowRect.setBottomRight( Grid->mapToGlobal( Info.rect().bottomRight() ) );
            }

            if( Info.columnIndex() == GridViewBase->getColumnCount() - 1 )
                GlobalRowRect.setBottomRight( Grid->mapToGlobal( Info.rect().bottomRight() ) );
        }

        do
        {
            if( Pos.isNull() == true )
            {
                Pos = GlobalRowRect.topLeft();
                break;
            }

            if( GlobalRowRect.contains( Pos ) == true )
                break;

            Pos = GlobalRowRect.topLeft();
            break;

        } while( false );

    } while( false );

    return Pos;
}

QVector<QModelIndex> CmpPanel::makeSrcModel( const TySpTabState& SrcState )
{
    QVector<QModelIndex> SrcModel;
    const auto View = qobject_cast< CGridView* >( SrcState->View );

    do
    {
        if( View == nullptr )
            break;

        const auto BaseGrid = View->BaseView();
        if( BaseGrid == nullptr )
            break;

        for (const auto& Index : View->SelectedSourceIndexes())
        {
            if( SrcState->Model->GetName( Index ) == ".." )
                continue;

            SrcModel.push_back( Index );
        }

        // 선택된 항목이 없다면 현재 커서가 위치한 항목을 복사한다. 
        if( SrcModel.isEmpty() == true )
        {
            const auto Row = BaseGrid->focusedRow();
            if (Row.isValid() && Row.type() == Qtitan::GridRow::DataRow)
            {
                const auto Index = SrcState->ConvertToSrcIndex( Row.modelIndex( 0 ) );
                if( SrcState->Model->GetName( Index ) != ".." )
                {
                    SrcModel.push_back( Index );
                }
            }
        }

    } while( false );

    return SrcModel;
}

void CmpPanel::processVolumeStatusText(const nsHC::TySpFileSystem& SpFileSystem)
{
    const auto Current = retrieveFocusState();
    if( syncDocument() ) { ++capacityGeneration_; return; }
    if (Terminal()) { ++capacityGeneration_; syncTerminal(); return; }
    if (BookPanel::Current(this)) { ++capacityGeneration_; ui.lblVolumeStatus->clear(); return; }
    if (git_ && git_->Volume()) { ++capacityGeneration_; return; }
    if (const auto* Environment = EnvironmentView()) { ++capacityGeneration_; ui.lblVolumeStatus->setText(Environment->SummaryText()); return; }
    // 시스템 보기의 머리줄은 드라이브 용량 대신 요약을 보인다.
    if (Current && (Current->tool_ || qobject_cast<CRegistryDetailView*>(Current->QuickView) || qobject_cast<CEnvironmentDetailView*>(Current->QuickView))) {
        ++capacityGeneration_; ui.lblVolumeStatus->clear(); ui.lblVolumeStatus->setToolTip({}); return;
    }
    if (const auto* Registry = RegistryView()) {
        ++capacityGeneration_; ui.lblVolumeStatus->setText(Registry->SummaryText()); ui.lblVolumeStatus->setToolTip({}); return;
    }
    if (const auto* System = Current ? qobject_cast<const CSystemView*>(Current->SystemView) : nullptr) {
        ++capacityGeneration_;
        ui.lblVolumeStatus->setText(System->SummaryText()); ui.lblVolumeStatus->setToolTip({});
        return;
    }
    const auto* CurrentModel = Current ? static_cast<CFSModel*>(Current->Model) : nullptr;
    const bool Automatic = CurrentModel && CurrentModel->IsAutomaticRefresh();
    if (Automatic
        && !hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject()).updateHeader) return;
    const auto Generation = ++capacityGeneration_;
    // Keep the last capacity until its replacement is ready during auto refresh.
    if (!Automatic) ui.lblVolumeStatus->setToolTip({});
    if (!SpFileSystem) { ui.lblVolumeStatus->clear(); return; }
    const auto Root = SpFileSystem->GetRoot();
    const auto Cate = SpFileSystem->GetCate();
    if (RemotePanel::IsRemote(Root)) {
        syncRemoteHeader();
        if (!CurrentModel || CurrentModel->HasPlaceholder() || CurrentModel->IsLoading()
            || CurrentModel->LastNavigationError() || !CurrentModel->SnapshotProvider()) return;
        const auto At = CurrentModel->WorkspaceLocation();
        auto Place = At;
        Place.nesting_.clear();
        Place.kind_ = hc::storage::LocatorKind::Plugin;
        const auto Server = RemotePanel::Sessions::Shared().Server(Place, ConnectionProfiles());
        if (!Server) return;
        auto *Watcher = new QFutureWatcher<hc::storage::Result<hc::storage::EntrySnapshot>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Generation, Watcher, At] {
            const auto Result = Watcher->result();
            Watcher->deleteLater();
            const auto Tab = retrieveFocusState();
            if (!Tab || !Tab->Model || Generation != capacityGeneration_
                || static_cast<CFSModel*>(Tab->Model)->WorkspaceLocation() != At) return;
            if (!Result.HasValue()) {
                // 다른 드라이브로 옮긴 뒤에 이전 드라이브의 용량이 남지 않게 한다.
                if (RemotePanel::IsPeer(At)) { Tab->Model->setProperty("hc.remoteCapacity", {}); syncRemoteHeader(); }
                return;
            }
            if (RemotePanel::IsPeer(At)) {
                auto& Roots = RemotePanel::pcRoots[RemotePanel::Id(At)];
                if (const auto Root = RemotePanel::Path(Result.Value().locator_); !Roots.contains(Root)) Roots.append(Root);
            }
            const auto& Hints = Result.Value().hints_;
            if (!Hints.contains("bytesFree") || !Hints.contains("bytesTotal")) return;
            const auto Free = QString::fromStdString(Hints.at("bytesFree")).toLongLong();
            const auto Total = QString::fromStdString(Hints.at("bytesTotal")).toLongLong();
            if (Free < 0 || Total <= 0) return;
            const auto Style = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true));
            const auto Capacity = tr("여유 %1 / %2").arg(GetFormattedSizeText(Free, Style), GetFormattedSizeText(Total, Style));
            Tab->Model->setProperty("hc.remoteCapacity", Capacity);
            syncRemoteHeader();
        });
        Watcher->setFuture(QtConcurrent::run([Server = *Server, Place] {
            hc::storage::OperationContext Context;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            if (Server.peer_) return RemotePanel::PeerDriveEntry(Server, Place, Context);
            return Server.Stat(Place, Context, nullptr, true);
        }));
        return;
    }
    if (SpFileSystem->GetFeatures() & nsHC::FS_FEA_PACK) {
        const auto State = retrieveFocusState();
        const auto* Model = State ? static_cast<CFSModel*>(State->Model) : nullptr;
        auto Location = SpFileSystem->ReadLocation("/");
        const auto SourceName = Location.nesting_.size() > 1 ? Location.nesting_[Location.nesting_.size() - 2].entry_ : Location.root_;
        const auto Name = QFileInfo(QString::fromStdString(SourceName)).fileName();
        auto Description = QString::fromStdString(Location.root_);
        for (std::size_t Index = 0; Index + 1 < Location.nesting_.size(); ++Index)
            Description += " → " + QString::fromStdString(Location.nesting_[Index].entry_);
        if (!Automatic) {
            ui.lblVolumeStatus->setText(tr("[%1] 크기 정보 조회 중").arg(Name));
            ui.lblVolumeStatus->setToolTip(Description);
        }
        // Use the accepted provider so another tab refreshing the same archive
        // cannot replace this tab's metadata. Never scan an archive on the GUI thread.
        if (!Model || State->pending_ || Model->IsLoading() || Model->HasPlaceholder() || Model->LastNavigationError()) return;
        const bool Snapshot = Model->ProviderEnabled();
        const auto Provider = Snapshot ? Model->SnapshotProvider() : SpFileSystem->ReadProvider();
        const auto Pack = qSharedPointerDynamicCast<nsHC::CFSPack>(SpFileSystem);
        const bool DiskContainer = Pack && Pack->GetWCX() && QFileInfo(Pack->GetWCX()->PluginPath()).absoluteFilePath().compare(
            QFileInfo(hc::plugins::BuiltinIsoOptions().binaryPath_).absoluteFilePath(), Qt::CaseInsensitive) == 0;
        if (!Provider) return;
        const auto Directory = QDir::toNativeSeparators(CurrentPath());
        using ContainerResult = hc::storage::Result<hc::storage::EntrySnapshot>;
        auto* Watcher = new QFutureWatcher<ContainerResult>(this);
        // Compare identities without retaining old archive/plugin resources on the GUI thread.
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, FileSystemIdentity = SpFileSystem.data(), ProviderIdentity = Provider.get(), Snapshot, DiskContainer, Directory, Name, Description] {
            const auto Result = Watcher->result(); Watcher->deleteLater();
            const auto Current = retrieveFocusState();
            if (Generation != capacityGeneration_ || !Current || Current->pending_ || Current->Model->GetRoot().data() != FileSystemIdentity
                || Directory.compare(QDir::toNativeSeparators(CurrentPath()), Qt::CaseInsensitive) != 0) return;
            const auto* Model = static_cast<CFSModel*>(Current->Model);
            if (Snapshot && (!Model->ProviderEnabled() || Model->SnapshotProvider().get() != ProviderIdentity)) return;
            if (!Result.HasValue()) {
                ui.lblVolumeStatus->setText(tr("[%1] 크기 정보 확인 불가").arg(Name));
                ui.lblVolumeStatus->setToolTip(Description + '\n' + QString::fromStdString(Result.Failure().code_)); return;
            }
            const auto& Hints = Result.Value().hints_;
            const auto Number = [&](const char* Key) -> std::optional<quint64> {
                const auto It = Hints.find(Key); if (It == Hints.end()) return {};
                bool Ok = false; const auto Bytes = QString::fromStdString(It->second).toULongLong(&Ok);
                return Ok ? std::optional<quint64>(Bytes) : std::nullopt;
            };
            const auto Packed = Number("containerBytes"), Unpacked = Number("unpackedBytes");
            const auto Kind = Hints.find("containerKind");
            const bool Image = DiskContainer || (Kind != Hints.end() && Kind->second == "diskImage");
            const auto Style = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true));
            const auto Format = [Style](quint64 Bytes) {
                return Bytes <= quint64(std::numeric_limits<qint64>::max()) ? GetFormattedSizeText(qint64(Bytes), Style)
                    : tr("%1 바이트").arg(QString::number(Bytes));
            };
            QString Summary;
            if (Image && Packed) Summary = tr("디스크 이미지 크기 %1").arg(Format(*Packed));
            else if (Packed && Unpacked) Summary = tr("해제 %1 / 압축 %2").arg(Format(*Unpacked), Format(*Packed));
            else if (Packed) Summary = tr("압축 크기 %1").arg(Format(*Packed));
            else Summary = tr("크기 정보 확인 불가");
            ui.lblVolumeStatus->setText(tr("[%1] %2").arg(Name, Summary));
            auto Details = Description + '\n' + Summary;
            if (Unpacked && !Image) Details += '\n' + tr("해제 크기: %1 바이트 · 압축 파일 전체 기준").arg(QString::number(*Unpacked));
            if (Packed) Details += '\n' + (Image ? tr("이미지 파일: %1 바이트") : tr("압축 파일: %1 바이트 · 헤더 등 포함")).arg(QString::number(*Packed));
            ui.lblVolumeStatus->setToolTip(Details);
        });
        Watcher->setFuture(QtConcurrent::run([Provider, Location] {
            hc::storage::OperationContext Context; Context.workload_.intent_ = hc::storage::WorkloadIntent::Automatic;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            return Provider->Resolve(Location, Context).get();
        }));
        return;
    }
    if (pluginMount()) { ui.lblVolumeStatus->clear(); ui.lblVolumeStatus->setToolTip({}); syncPluginLocation(); return; }
    if (Cate != nsHC::FS_CATE_LOCAL && Cate != nsHC::FS_CATE_REMOTE) { ui.lblVolumeStatus->setText(QDir::toNativeSeparators(Root)); return; }
    const auto State = retrieveFocusState();
    const auto* Model = State ? static_cast<CFSModel*>(State->Model) : nullptr;
    const auto Directory = QDir::toNativeSeparators(CurrentPath());
    const bool Remote = SpFileSystem->IsRemote();
    auto Volume = Root;
    if (Remote)
    {
        if (!Automatic) ui.lblVolumeStatus->setText(tr("[%1] 네트워크 드라이브").arg(Directory.isEmpty() ? Root : Directory));
        // Probe only a successfully opened location. Drive enumeration and failed
        // navigation must not reconnect an unavailable mapping for metadata.
        if (!Model || State->pending_ || Model->GetRoot() != SpFileSystem || Model->IsLoading()
            || Model->HasPlaceholder() || Model->LastNavigationError()) return;
        auto Unc = Directory;
        if (Unc.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive)) Unc = "\\\\" + Unc.mid(8);
        // A server lists shares; only a share (or a child) has disk capacity.
        if (Unc.startsWith("\\\\"))
        {
            const auto Parts = Unc.mid(2).split('\\', Qt::SkipEmptyParts);
            if (Parts.size() < 2) return;
            Volume = "\\\\" + Parts[0] + '\\' + Parts[1];
        }
    }
    const auto Name = Remote ? Volume : SpFileSystem->GetVolumeName();
    const auto QueryPath = Remote ? Directory : Root;
    if (!Automatic) ui.lblVolumeStatus->setText(tr("[%1] 용량 조회 중").arg(Name.isEmpty() ? Root : Name));
    auto* Watcher = new QFutureWatcher<QPair<quint64, quint64>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, SpFileSystem, Directory, Root, Name] {
        const auto Value = Watcher->result(); Watcher->deleteLater();
        const auto State = retrieveFocusState();
        if (Generation != capacityGeneration_ || !State || State->pending_ || State->Model->GetRoot() != SpFileSystem
            || Directory.compare(QDir::toNativeSeparators(CurrentPath()), Qt::CaseInsensitive) != 0) return;
        const auto SizeStyle = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true));
        ui.lblVolumeStatus->setText(Value.second ? tr("[%1] 여유 %2 / %3").arg(Name.isEmpty() ? Root : Name,
            GetFormattedSizeText(Value.first, SizeStyle), GetFormattedSizeText(Value.second, SizeStyle)) : tr("[%1] 용량 확인 불가").arg(Name.isEmpty() ? Root : Name));
        ui.lblVolumeStatus->setToolTip(ui.lblVolumeStatus->text());
    });
    Watcher->setFuture(QtConcurrent::run([QueryPath] {
        ULARGE_INTEGER Available{}, Total{};
        // UNC paths require a trailing backslash, including share roots.
        if (!GetDiskFreeSpaceExW((QueryPath.endsWith('\\') ? QueryPath : QueryPath + '\\').toStdWString().c_str(), &Available, &Total, nullptr))
            return qMakePair(quint64(0), quint64(0));
        return qMakePair(quint64(Available.QuadPart), quint64(Total.QuadPart));
    }));
}

void CmpPanel::processPanelStatusText()
{
    if (ui.tabWidget->currentIndex() < 0 || ui.tabWidget->currentIndex() >= vecTabStates.size()) return;
    const auto& State = retrieveFocusState();
    syncRecycle();
    if( syncDocument() ) return;
    if (Terminal()) { syncTerminal(); return; }
    if (git_ && git_->Status()) return;
    if (const auto* Book = BookPanel::Current(this)) {
        ui.lblStatus->setText(Book->left_);
        if (status_) { status_->setLeftText(Book->left_); status_->setRightText(Book->notice_.isEmpty() ? Book->right_ : Book->notice_); status_->setToolTip({}); }
        return;
    }
    if (const auto* Comic = State ? qobject_cast<hc::comic::ComicDetailView*>(State->QuickView) : nullptr) {
        ui.lblStatus->setText(Comic->StatusLeft());
        if (status_) { status_->setLeftText(Comic->StatusLeft()); status_->setRightText(Comic->StatusRight()); status_->setToolTip({}); }
        return;
    }
    const auto Unsaved = draftTitle(CurrentTabIndex()) ? tr("저장하지 않은 변경 %1개").arg(1) : QString{};
    if (State && qobject_cast<CEnvironmentDetailView*>(State->QuickView)) { ui.lblStatus->setText(tr("환경 변수 상세")); if (status_) { status_->setLeftText(tr("환경 변수 상세")); status_->setRightText(Unsaved); } return; }
    if (const auto* Detail = State ? qobject_cast<CRegistryDetailView*>(State->QuickView) : nullptr) {
        const auto Text = Detail->Location() ? Detail->Location()->Path() : tr("레지스트리 상세");
        ui.lblStatus->setText(Text); ui.lblVolumeStatus->clear();
        if (status_) { status_->setLeftText(tr("레지스트리 상세")); status_->setRightText(Unsaved); status_->setToolTip(Text); }
        return;
    }
    if (const auto* Detail=TagDetail(); Detail && Detail->Source()) {
        if (detailPane_) syncStatusRow();
        if (status_) { status_->setLeftText(Detail->Formats()); status_->setRightText(Detail->StatusHint().isEmpty() ? tr("원본 값은 원본 탭에서 확인하세요.") : Detail->StatusHint()); }
        return;
    }
    if (const auto* Tags=TagEditor()) {
        QStringList Warnings;
        const auto Text=Tags->Status(&Warnings);
        ui.lblStatus->setText(Text);
        if (status_) { status_->setLeftTextWithWarnings(Text,Warnings); status_->setRightText({}); }
        return;
    }
    if (const auto* Environment = EnvironmentView()) {
        ui.lblStatus->setText(Environment->SummaryText()); if (status_) { status_->setLeftText(Environment->StatusLeft()); status_->setRightText(Environment->StatusRight()); } applySystemTitle(CurrentTabIndex()); return;
    }
    if (const auto* Registry = RegistryView()) {
        ui.lblStatus->setText(Registry->SummaryText());
        if (status_) { status_->setLeftText(Registry->StatusLeft()); status_->setRightText(Registry->StatusRight()); status_->setToolTip(Registry->SummaryText()); }
        const int Current = ui.tabWidget->currentIndex(); applySystemTitle(Current);
        if (tabs_ && Current < tabs_->tabBar()->count()) {
            auto* Bar = tabs_->tabBar();
            if (Bar->tabText(Current) != ui.tabWidget->tabText(Current)) Bar->setTabText(Current, ui.tabWidget->tabText(Current));
            if (Bar->tabToolTip(Current) != ui.tabWidget->tabToolTip(Current)) Bar->setTabToolTip(Current, ui.tabWidget->tabToolTip(Current));
        }
        if (path_) path_->setFullPath(Registry->PathText(), false);
        return;
    }
    if (const auto* System = State ? qobject_cast<const CSystemView*>(State->SystemView) : nullptr) {
        ui.lblStatus->setText(System->SummaryText());
        if (status_) { status_->setLeftText(System->StatusLeft()); status_->setRightText(System->StatusRight()); status_->setToolTip(System->SummaryText()); }
        applySystemTitle(ui.tabWidget->currentIndex());
        if (tabs_ && ui.tabWidget->currentIndex() < tabs_->tabBar()->count()) {
            auto* Bar = tabs_->tabBar(); const int Current = ui.tabWidget->currentIndex();
            if (Bar->tabText(Current) != ui.tabWidget->tabText(Current)) Bar->setTabText(Current, ui.tabWidget->tabText(Current));
            if (Bar->tabToolTip(Current) != ui.tabWidget->tabToolTip(Current)) Bar->setTabToolTip(Current, ui.tabWidget->tabToolTip(Current));
        }
        if (path_) path_->setFullPath(System->PathText(), false);
        return;
    }
    if (!State || !State->Model) return;
    const bool Automatic = State->automaticSnapshot_ || static_cast<CFSModel*>(State->Model)->IsAutomaticRefresh();
    const auto Refresh = hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject());
    if (!State->footerValid_ || !Automatic || Refresh.updateFooter) {
        State->footerTotalSize_ = State->Model->GetTotalSize();
        State->footerFileCount_ = State->Model->GetFileCount();
        State->footerDirectoryCount_ = State->Model->GetDirectoryCount();
        State->footerValid_ = true;
    }
    const auto SizeStyle = static_cast< TyEnSizeStyle >( hc::settings::AppSettings().SizeStyle(false) );

    ui.lblStatus->setText( tr("크기: %1 / %2\t파일: %3 / %4\t폴더: %5 / %6")
                           .arg( GetFormattedSizeText( State->SelectedSize, SizeStyle ) ).arg( GetFormattedSizeText( State->footerTotalSize_, SizeStyle ) )
                           .arg( State->SelectedFileCount ).arg( State->footerFileCount_ )
                           .arg( State->SelectedDirectoryCount ).arg( State->footerDirectoryCount_ ) );
    auto ColumnSource = static_cast<CGridView*>(State->View)->ColumnSourceText();
    if (State->Model->property("hc.git.columns").toBool()) {
        const auto* Grid = static_cast<CGridView*>(State->View);
        ColumnSource = tr("열 세트: %1 · 그룹: %2").arg(Grid->ColumnProfile().title_,
            Grid->ColumnProfile().grouping_ ? tr("달라진 점") : tr("없음"));
    } else if (RemotePanel::IsRemote(static_cast<CFSModel*>(State->Model)->WorkspaceLocation())) {
        if (ColumnSource.startsWith(tr("열 세트: 원격 (자동)"))) ColumnSource = tr("열 세트: 원격(자동)");
        const auto Response = State->Model->property("hc.responseMs");
        if (Response.isValid()) ColumnSource += tr(" · 응답 %1 ms").arg(Response.toLongLong());
        // 다른 PC에서는 열 구성보다 작업이 어디에서 실행되는지가 중요하다.
        if (const auto Peer = peerStatusText(static_cast<CFSModel*>(State->Model)->WorkspaceLocation()); !Peer.isEmpty()) ColumnSource = Peer;
    } else if (const auto Mounted = pluginMount(); Mounted && Mounted->Info()->view_) {
        // 플러그인이 정한 보기를 그대로 쓰는 동안에는 이름만 보인다.
        const auto Own = tr("열 세트: %1").arg(Mounted->Info()->view_->title_);
        if (ColumnSource.startsWith(Own + tr(" (자동)"))) ColumnSource = Own;
    }
    ui.lblStatus->setText(ui.lblStatus->text() + "\n" + ColumnSource);
    if (status_) {
        const auto* SearchModel = static_cast<CFSModel*>(State->Model);
        if (remoteStatusText()) return;
        if (SearchModel->RecycleOthers() && SearchModel->IsRecycleView()) {
            const auto Summary = hc::recycle::LastSummary(SearchModel->WorkspaceLocation(), true);
            if (!Summary.items_ && Summary.unreadable_) {
                status_->setLeftText(tr("접근 거부")); status_->setRightText(tr("사용자 폴더 %1개").arg(Summary.unreadable_)); status_->setToolTip({});
                return;
            }
        }
        if (SearchModel->GetRoot() && SearchModel->GetRoot()->property("hc.git.changed").toBool()) {
            status_->setLeftText(tr("파일 %1 / %2개 선택 · %3 / %4").arg(State->SelectedFileCount).arg(State->footerFileCount_)
                .arg(GetFormattedSizeText(State->SelectedSize, SizeStyle), GetFormattedSizeText(State->footerTotalSize_, SizeStyle)));
            status_->setRightText(tr("전체 트리로 돌아가기 Alt+D"));
            status_->setToolTip(ui.lblStatus->text());
            return;
        }
        if (SearchModel->IsFlatListing()) {
            status_->setLeftText(tr("파일 %1 / %2개 선택 · %3 / %4").arg(State->SelectedFileCount).arg(State->footerFileCount_)
                .arg(GetFormattedSizeText(State->SelectedSize, SizeStyle), GetFormattedSizeText(State->footerTotalSize_, SizeStyle)));
            status_->setRightText(flatStatusText(SearchModel) + " · " + ColumnSource);
            status_->setToolTip(ui.lblStatus->text());
            return;
        }
        if (SearchModel->IsSearchResults()) {
            const auto Progress = SearchModel->EverythingStatus();
            status_->setLeftText(Progress);
            status_->setRightText(tr("%1개 선택 · %2").arg(State->SelectedFileCount + State->SelectedDirectoryCount).arg(ColumnSource));
            status_->setToolTip(Progress + '\n' + ui.lblStatus->text());
            return;
        }
        const auto Model = static_cast<CFSModel*>(State->Model);
        const auto First = Model->rowCount() ? Model->GetFileInfo(Model->index(0, 0)) : nullptr;
        const int ParentCount = First && First->Name_ == ".." ? 1 : 0;
        const int FolderCount = std::max(0, State->footerDirectoryCount_ - ParentCount);
        // 실패: 종류 · 시도 시각(시안 er-01 .pstat "찾을 수 없음 · 15:42:10에 시도"). 코드는 오류 화면 세부 정보에만.
        const auto FailureText = [&]() -> QString {
            const auto Failure = Model->LastNavigationError();
            using hc::storage::ErrorCategory;
            const auto Where = QString::fromStdString(Model->WorkspaceLocation().root_);
            const bool Network = RemotePanel::IsRemote(Where) || hc::ui::DescribeNavigationError(*Failure, Where).network_
                || QDir::toNativeSeparators(Where).startsWith(QLatin1String("\\\\"));
            const auto Kind = Failure->category_ == ErrorCategory::Cancelled ? tr("목록 조회 취소") : Failure->category_ == ErrorCategory::NotFound ? tr("찾을 수 없음")
                : Failure->category_ == ErrorCategory::AccessDenied ? tr("접근 거부") : Network ? tr("연결 실패") : tr("목록 조회 실패");
            return State->failedAt_.isValid() ? tr("%1 · %2에 시도").arg(Kind, QLocale().toString(State->failedAt_.time(), QStringLiteral("HH:mm:ss"))) : Kind;
        };
        // 알림 띠(파일로 연 압축 실패)는 폴더 목록이 멀쩡하므로 평소 상태 줄(시안 er-04).
        const auto Failure = navigationFailure(ui.tabWidget->currentIndex());
        status_->setLeftText(Model->IsLoading() && !Model->IsAutomaticRefresh() ? (State->navigationStatus_.isEmpty() ? tr("목록 조회 중…") : State->navigationStatus_) : Model->LastNavigationError() && Failure.page_
            ? FailureText() :
            tr("파일 %1 / %2개 선택 · %3 / %4").arg(State->SelectedFileCount).arg(State->footerFileCount_)
            .arg(GetFormattedSizeText(State->SelectedSize, SizeStyle), GetFormattedSizeText(State->footerTotalSize_, SizeStyle)));
        status_->setRightText((Search().isEmpty() ? tr("폴더 %1개").arg(FolderCount) : tr("검색 결과 %1개").arg(std::max(0, State->ProxyModel->rowCount() - ParentCount))) + " · " + (paneStatus_.isEmpty() ? ColumnSource : paneStatus_));
        status_->setToolTip(ui.lblStatus->text());
        if (auto* Grid=qobject_cast<CGridView*>(State->View); Grid && Grid->HasRuleTargets())
            status_->setRightText(tr("점선 행 = 정리 미리보기 · 아직 쓰지 않음"));
        // 빈 상태 오류가 목록을 덮는 동안 오른쪽은 모델이 머문 곳(시안 er-01 .pstat '이전 위치').
        if (Model->LastNavigationError() && Failure.page_ && !Failure.fallback_ && !Failure.previous_.isEmpty())
            status_->setRightText(tr("이전 위치: %1").arg(Failure.previous_));
    }
}

//void CmpPanel::Initialize()
//{
//    //ui.cbxVolume->setEditable( true );
//    //ui.cbxVolume->lineEdit()->setReadOnly( true );
//
//    const auto ColorScheme = TyStColorSchemeMgr::GetInstance()->Current();
//
//    sltColorSchemeChanged( ColorScheme );
//
//    //connect( &viewClickTimer, &QTimer::timeout, [this]() {
//    //    const auto View = retrieveFocusView();
//    //    if( View == nullptr )
//    //        return;
//
//    //    View->showEditor( GridEditor::ActivateByClick );
//    //} );
//
//    initializeVolumeList();
//
//
//    //AddTab();
//}
//
//void CmpPanel::sltColorSchemeChanged( const TyColorScheme& ColorScheme )
//{
//    auto Palette = ui.cbxVolume->palette();
//    ui.cbxVolume->setFont( ColorScheme.Dialog_Font );
//
//
//    // TODO: 현재 있는 그리드들에 색상 / 글꼴 적용
//}
//

//
////Qtitan::GridBandedTableView* CmpPanel::GetFocusView() const
////{
////    return retrieveFocusView();
////}
////
////


////void CmpPanel::FileNormalization( const QModelIndex& SrcIndex )
////{
////    const auto State = retrieveFocusState();
////    const auto ModelIndex = State->ProxyModel->mapToSource( SrcIndex );
////    const auto Node = State->Model->GetFileInfo( ModelIndex );
////
////    if( Node.IsNormalizedByNFD == FALSE )
////        return;
////
////    const DWORD Ret = State->Model->Rename( ModelIndex, Node.Name.normalized( QString::NormalizationForm_C ) );
////    if( Ret != ERROR_SUCCESS )
////    {
////        // TODO: 오류처리, 오류창 표시
////        // 관리자 권한으로 재시도할 수 있음
////        return;
////    }
////
////    State->Model->setData( ModelIndex, Node.Name.normalized( QString::NormalizationForm_C ), Qt::EditRole );
////}
////
////void CmpPanel::RenameFileName( const QModelIndex& SrcIndex )
////{
////    UNREFERENCED_PARAMETER( SrcIndex );
////
////    viewClickTimer.stop();
////
////    for( const auto& State : vecTabStates )
////        State->LastFocusedRowIndex = -1;
////
////    const auto View = retrieveFocusView();
////    View->setFocusedColumnIndex( 0 );
////    View->showEditor( GridEditor::ActivateByKeyPress_F2 );
////}
////

////int CmpPanel::InitializeGrid()
////{
////    const auto Page = new QWidget;
////    const auto Vertical = new QVBoxLayout;
////    Page->setLayout( Vertical );
////    Page->setSizePolicy( QSizePolicy( QSizePolicy::Policy::Expanding, QSizePolicy::Policy::Expanding ) );
////
////    const auto Grid = new Qtitan::Grid;
////    Grid->setViewType( Qtitan::Grid::BandedTableView );
////    Grid->setSizePolicy( QSizePolicy( QSizePolicy::Policy::Expanding, QSizePolicy::Policy::Expanding ) );
////    Grid->setAttribute( Qt::WA_KeyCompression );
////    Grid->setAttribute( Qt::WA_InputMethodEnabled );
////    Grid->viewport()->setAttribute( Qt::WA_KeyCompression );
////    Grid->viewport()->setAttribute( Qt::WA_InputMethodEnabled );
////
////    Vertical->addWidget( Grid );
////
////    // TODO: 탭 이름 => 현재 디렉토리, 만약 루트 디렉토리라면 드라이브 문자 함께 표시
////    const auto currentIndex = ui.tabWidget->addTab( Page, tr("D:/") );
////    ui.tabWidget->setCurrentIndex( currentIndex );
////
////    Grid->installEventFilter( this );
////    Grid->setContextMenuPolicy( Qt::CustomContextMenu );
////
////    const auto View = Grid->view< GridBandedTableView >();
////    Grid->viewport()->setFocusPolicy( Qt::StrongFocus );
////
////    View->beginUpdate();
////    auto& BaseOpts = View->options();
////    auto& TableOpts = View->tableOptions();
////    auto& BandedOpts = View->bandedOptions();
////
////    BaseOpts.setShowWaitCursor( true );
////    BaseOpts.setGroupsHeader( false );
////    BaseOpts.setScrollBarsTransparent( true );
////    BaseOpts.setMainMenuDisabled( false );              // true 이면 
////    BaseOpts.setAutoCreateColumns( false );
////    BaseOpts.setColumnMovingEnabled( false );
////    BaseOpts.setAlternatingRowColors( false );
////    BaseOpts.setScrollRowStyle( Qtitan::ScrollByPixel );
////    BaseOpts.setGridLines( Qtitan::LinesNone );
////    BaseOpts.setModelDecoration( true );
////    BaseOpts.setModelItemsDragEnabled( true );
////    BaseOpts.setRowStyle( Qtitan::GridViewOptions::RowStyleNormal );
////    BaseOpts.setSelectedDecorationOpacity( 0.2 );
////    BaseOpts.setSelectionPolicy( Qtitan::GridViewOptions::IgnoreSelection );
////    BaseOpts.setFieldChooserEnabled( false );
////    BaseOpts.setRubberBandSelection( false );
////    BaseOpts.setTransparentBackground( true );
////    BaseOpts.setBackgroundColor( QColor( "cyan" ) );
////    BaseOpts.setSelectedBackgroundColor( QColor( 255, 112, 43 ) );
////    BaseOpts.setSelectedInverseColor( true );
////    BaseOpts.setModelDecorationOpacityRole( FSModel::USR_ROLE_HIDDENOPACITY );
////    BaseOpts.setRowAutoHeight( true );
////
////    BaseOpts.setGroupsHeaderText( "Fdsfds" );
////    BaseOpts.setColumnHeaderHints( true );
////    
////    BaseOpts.setFocusFollowsMouse( false );
////    BaseOpts.setFocusFrameEnabled( false );
////    BaseOpts.setShowFocusDecoration( true );
////    BaseOpts.setKeepFocusedRow( true );
////    BaseOpts.setRowFocusMode( true );
////    BaseOpts.setRowFocusColor( QColor( 51, 79, 102 ) );
////    
////    BaseOpts.setDragEnabled( true );
////    BaseOpts.setDropEnabled( true );
////    BaseOpts.setFieldChooserEnabled( false );
////    BaseOpts.setGroupsHeaderTextColor( "white" );
////    
////    TableOpts.setRowsQuickSelection( false );
////    TableOpts.setRowFrozenButtonVisible( false );
////    TableOpts.setColumnsQuickCustomization( false );
////    
////    BandedOpts.setBandsHeader( false );
////    BandedOpts.setBandsQuickCustomization( false );
////    
////
////    const auto StColumnMgr = new CColumnMgr;
////    StColumnMgr->Initialize();
////    const auto ColumnView = StColumnMgr->GetColumnView( 0 );
////
////    const auto Model = new FSModel;
////    const auto ProxyModel = new FSProxyModel;
////
////    Model->SetRoot( "C:" );
////    Model->SetCurrentPath( "\\" );
////    Model->SetColumnView( ColumnView );
////    connect( Model, &FSModel::sigChangedDirectory, this, &CmpPanel::oo_ChangedDirectory );
////
////    ProxyModel->setSourceModel( Model );
////
////    View->removeBands();
////    View->addBand( tr( "FS" ) );
////
////    // TODO: CColumnMgr 은 당연히 전역 싱글턴으로 분리되어야 한다. 
////    View->setModel( ProxyModel );
////    
////    BaseOpts.setBackgroundColor( "black" );
////    
////    // 모든 단축키 등 해제
////    for( const auto& act : View->actions() )
////    {
////        (void)act->disconnect();
////        act->setShortcut( {} );
////    }
////    
////    Qtitan::GridBandedTableColumn* GridColumn = nullptr;
////    
////    // GridColumn = View->addColumn( 0, )
////    
////    for( const auto& Column : ColumnView.VecColumns )
////    {
////        GridColumn = View->addColumn( Column.Index, Column.Name );
////        if( GridColumn != nullptr )
////        {
////            GridColumn->setBandIndex( 0 );
////            GridColumn->setAutoWidth( true );
////            GridColumn->setRowIndex( Column.Row );
////            GridColumn->setMinWidth( 30 );
////            // GridColumn->setWidth( 100 );
////            GridColumn->setTextAlignment( Column.Align );
////            GridColumn->setTextColor( "silver" );
////            GridColumn->setDecorationColor( "blue" );   // 컬럼 배경 색
////            GridColumn->editorRepository()->setEditorActivationPolicy( GridEditor::ActivationPolicy() );
////            if( Column.Content.contains( "HC.Fs.name", Qt::CaseInsensitive ) == true )
////            {
////                GridColumn->setSortLocaleAware( true );
////                GridColumn->setSortOrder( Qtitan::SortAscending, true );
////                GridColumn->dataBinding()->setSortRole( Qt::UserRole );
////                
////            }
////            GridColumn->setFilterButtonVisible( false );
////        }
////    }
////    
////    connect( View, &Qtitan::GridViewBase::contextMenu, this, &CmpPanel::oo_grdLocal_contextMenu );
////    connect( View, &Qtitan::GridViewBase::cellClicked, this, &CmpPanel::oo_grdLocal_cellClicked );
////    connect( View, &Qtitan::GridViewBase::rowDblClicked, this, &CmpPanel::oo_grdLocal_rowDblClicked );
////    connect( View, &Qtitan::GridViewBase::focusRowChanged, this, &CmpPanel::oo_grdLocal_rowFocusChanged );
////    connect( View, &Qtitan::GridViewBase::editorStarted, this, &CmpPanel::oo_grdLocal_editorStarted );
////    connect( View, &Qtitan::GridViewBase::editorPosting, this, &CmpPanel::oo_grdLocal_editorPosting );
////    connect( View, &Qtitan::GridViewBase::selectionChanged, this, &CmpPanel::oo_grdLocal_selectionChanged );
////
////    View->endUpdate();
////    
////    auto State = std::make_shared<TyTabState>( currentIndex, View, Model, ProxyModel );
////    vecTabStates.push_back( State );
////
////    Model->ChangeDirectory( QModelIndex() );
////    View->bestFit( FitToHeaderPercent );
////    
////    return currentIndex;
////}
////
//

////QModelIndex CmpPanel::retrieveFocusViewCursorIndex() const
////{
////    const auto View = retrieveFocusView();
////    if( View == nullptr )
////        return {};
////
////    const auto& Row = View->focusedRow();
////    if( Row.isValid() == false )
////        return {};
////
////    return Row.modelIndex( 0 );
////}
