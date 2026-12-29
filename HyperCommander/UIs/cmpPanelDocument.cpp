#include "stdafx.h"
#include "cmpPanel.hpp"
#include "cmpPanelBooks.hpp"

/// UIs
#include "Components/cmpView.hpp"
#include "Components/documentPage.hpp"
#include "dlgMain.hpp"
#include "panelSet.hpp"
#include "soloMode.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "workspaceUi.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"

/// 공통 라이브러리
#include "commonLibs/document/documentFormatSupport.hpp"

/// 외부 라이브러리
#include <fmwidgets/PanelStatusBar.h>
#include <fmwidgets/PanelTabStrip.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractProxyModel>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QScopeGuard>
#include <QStatusBar>
#include <QUuid>

namespace
{
using namespace hc::storage;
using hc::document::DocumentTab;
using hc::document::DocumentTabs;

bool ShowDocument( QMainUI* Main, const Locator& At );

// 닫기를 취소할 때까지 저장할 수 없는 문서도 그대로 둔다. 마지막 창이 닫힐 때만 내용이 사라진다.
class CDocumentShutdown final : public QObject
{
  public:
    CDocumentShutdown( QMainUI* Main, DocumentTabs* Tabs ) : QObject( Tabs ), windows_( Main->Windows() ), tabs_( Tabs )
    {
        host_ = windows_.Commands().Viewers();
        if( !host_ ) return;
        host_->keeper_.losing_ = [this] {
            QList<QtViewerHost::LostDocument> Result;
            // 뷰어가 끝났거나 이미 보관한 문서는 스스로 묻지 못한다.
            for( auto* Tab : lost() ) Result.append( { Tab, Tab->Title(), Tab->Running() && windows_.Recent() && windows_.Recent()->KeepsSession(), Tab->Content() } );
            return Result;
        };
        host_->keeper_.drop_ = [this]( const QList<QtViewerHost::LostDocument>& Items ) {
            dropped_.clear();
            for( const auto& Item : Items ) if( auto* Tab = qobject_cast<DocumentTab*>( Item.view_ ) ) dropped_.append( { Tab, Item.content_ } );
        };
        host_->keeper_.resume_ = [this] { resume(); };
        host_->keeper_.documents_ = [this] {
            if( kept_ ) return true;
            if( tabs_->Parking() ) return false;
            if( tabs_->ClosingDocuments() )
            {
                if( auto* Window = windows_.Recent() ) Window->statusBar()->showMessage( tr( "닫는 문서의 변경 여부를 확인하고 있습니다. 잠시 후 다시 끝내세요." ), 8000 );
                QTimer::singleShot( 0, this, [this] { finish( false ); } );
                return false;
            }
            const auto Pages = pages();
            if( std::none_of( Pages.begin(), Pages.end(), []( auto* Page ) {
                return Page->Document()->Running() || Page->Dirty();
            } ) ) return true;
            tabs_->ParkAll();
            return false;
        };
        connect( tabs_, &DocumentTabs::waitRequired, this, [this]( DocumentTab* Tab ) {
            hc::ui::MessageDialog Box( QMessageBox::Question, tr( "문서 보관" ),
                tr( "‘%1’ 문서를 보관하고 있습니다. 더 기다리시겠습니까?\n지금 끝내면 마지막에 고친 내용이 빠질 수 있습니다." ).arg( Tab->Title() ),
                QMessageBox::NoButton, windows_.Recent() );
            auto* Wait = Box.addButton( tr( "더 기다리기(&W)" ), QMessageBox::AcceptRole );
            auto* Leave = Box.addButton( tr( "지금 끝내기(&Q)" ), QMessageBox::DestructiveRole );
            Box.setDefaultButton( Wait );
            Box.setEscapeButton( Wait );
            Box.exec();
            const bool Hurry = Box.clickedButton() == Leave;
            if( Hurry ) hurried_.append( Tab );
            tabs_->ContinueParking( Hurry );
        } );
        connect( tabs_, &DocumentTabs::parkFinished, this, &CDocumentShutdown::parked );
        check_.setInterval( 100 );
        connect( &check_, &QTimer::timeout, this, [this] {
            if( !pending_ || pending_->CurrentState() == DocumentTab::State::Closed ) { finish( true ); return; }
            const auto Info = pending_->Details();
            if( !pending_->Running() || ( Info.commandSequence_ == sequence_ && Info.commandError_ ) )
            { finish( false ); return; }
            if( !Info.HasDocumentState( sequence_ ) ) return;
            const auto Items = Info.documentState_["documents"].toArray();
            if( !Items.isEmpty() && Items.first().toObject()["view"].toObject()["exitCancelled"] == token_ ) finish( false );
        } );
    }
    ~CDocumentShutdown() override
    {
        if( host_ )
        {
            host_->keeper_.documents_ = {};
            host_->keeper_.losing_ = {};
            host_->keeper_.drop_ = {};
            host_->keeper_.resume_ = {};
        }
    }
  private:
    // 지금 끝내면 고친 내용이 사라지는 문서. 다음에 켤 때 탭이 돌아오지 않으면 보관해도 열 곳이 없다. 빠른 보기와 같은 판단이다.
    QList<DocumentTab*> lost() const
    {
        auto Result = tabs_->Unparkable();
        Result.removeIf( []( const auto* Tab ) { return !Tab->HasChanges(); } );
        if( windows_.Recent() && windows_.Recent()->KeepsSession() ) return Result;
        for( const auto* Page : pages() )
            // 버리기로 한 문서는 이미 페이지를 떠났다.
            if( auto* Tab = Page->Document(); Tab && Page->isAncestorOf( Tab ) && Tab->HasChanges() && !Result.contains( Tab ) ) Result.append( Tab );
        return Result;
    }
    // 물을 때의 내용 그대로다. 뷰어가 열어 둔 문서는 지금의 편집 번호로만 가린다. 보관하느라 닫았으면 보관본의 번호를 쓰고, 그것을 모르면 다시 묻는다.
    bool answered( const DocumentTab* Tab ) const
    {
        const auto Now = Tab->Content();
        const auto Kept = Now.kind_ == hc::ui::UnsavedItem::Kind::Document ? Now : Tab->Seen();
        return std::ranges::any_of( dropped_, [&]( const auto& Each ) { return Each.first == Tab && ( Each.second == Now || ( !Kept.version_.isEmpty() && Each.second == Kept ) ); } );
    }
    void resume()
    {
        check_.stop();
        pending_.clear();
        dropped_.clear();
        kept_ = false;
        hurried_.clear();
        tabs_->Resume();
    }
    void finish( bool Kept )
    {
        check_.stop();
        if( Kept ) kept_ = true;
        else resume();
        if( host_ ) host_->DocumentsDone( Kept );
    }
    void parked( const QList<DocumentTab*>& Remaining )
    {
        auto Lost = Remaining;
        // 물은 뒤에 고친 문서. 보관했어도 다음에 켤 때 열 탭이 없다.
        for( auto* Tab : lost() ) if( !Lost.contains( Tab ) ) Lost.append( Tab );
        Lost.removeIf( [this]( auto* Tab ) { return !Tab->HasChanges() || answered( Tab ) || hurried_.contains( Tab ); } );
        if( Lost.isEmpty() ) { finish( true ); return; }
        auto* Tab = Lost.first();
        // 지연 안내의 결정은 그 문서에만 적용한다. 다른 문서를 버리기 전에 전체 목록을 따로 확인한다.
        if( !hurried_.isEmpty() || Lost.size() > 1 || !Tab->Running() || !ShowDocument( windows_.Recent(), Tab->Location() ) )
        {
            QStringList Names;
            for( auto* Item : Lost ) Names.append( Item->Title() );
            const auto Choice = hc::ui::MessageDialog::question( windows_.Recent(), tr( "문서 보관 실패" ),
                tr( "다음 문서를 보관하지 못했습니다. 저장하지 않은 내용을 버리고 끝내시겠습니까?\n\n%1" ).arg( Names.join( '\n' ) ),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel );
            finish( Choice == QMessageBox::Discard );
            return;
        }
        // 한 문서만 남았을 때는 뷰어의 저장 · 버리기 · 취소를 사용한다. 취소한 경우에도 끝내기 대기를 푼다.
        token_ = QUuid::createUuid().toString( QUuid::Id128 );
        pending_ = Tab;
        sequence_ = Tab->Send( { { "action", "requestViewerClose" }, { "exitToken", token_ } } );
        if( !sequence_ ) { finish( false ); return; }
        check_.start();
    }
    QList<CDocumentPage*> pages() const
    {
        QList<CDocumentPage*> Result;
        for( auto* Window : windows_.All() ) Result.append( Window->findChildren<CDocumentPage*>() );
        return Result;
    }
    CAppWindows& windows_;
    DocumentTabs* tabs_;
    QPointer<QtViewerHost> host_;
    QList<std::pair<QPointer<DocumentTab>, hc::ui::UnsavedItem>> dropped_;
    QPointer<DocumentTab> pending_;
    QTimer check_;
    QString token_;
    quint64 sequence_ = 0;
    QList<QPointer<DocumentTab>> hurried_;
    bool kept_ = false;
};

DocumentTabs* Documents( QMainUI* Main )
{
    if( !Main ) return nullptr;
    if( auto* Old = Main->Windows().DocumentsIfCreated() ) return Old;
    const auto Catalog = hc::document::SharedHandlerCatalog( hc::settings::AppSettings() );
    const auto Target = Catalog->targets_.find( "builtin.hyperviewer" );
    if( Target == Catalog->targets_.end() || !Target->second.descriptor_.available_ ) return nullptr;
    // F3의 창과 별개로 문서 탭의 수명과 보관 순서를 관리한다.
    auto* Controller = new QtPluginViewerController( Main, [] {
        const auto Base = QDir::tempPath() + "/hc-viewer-content";
        QDir().mkpath( Base );
        MaterializationLimits Limits;
        Limits.maxActiveFiles_ = std::numeric_limits<std::size_t>::max();
        return MakeNativeMaterializer( Base.toStdString(), Limits );
    } );
    auto* Tabs = new DocumentTabs( Controller, Target->second.plugin_, &Main->Windows() );
    Controller->setParent( Tabs );
    new CDocumentShutdown( Main, Tabs );
    return Tabs;
}

bool ShowDocument( QMainUI* Main, const Locator& At )
{
    if( !Main ) return false;
    auto* Manager = Main->Workspaces();
    if( !Manager ) return false;
    for( auto* Page : Manager->Pages() )
    {
        // 처음 보는 워크스페이스는 문서가 실제로 있는 곳만 연다.
        if( !Page->IsOpened() )
        {
            const auto Saved = Page->Capture();
            bool Found = false;
            for( const auto& Panel : Saved.panels_ )
                for( const auto& Tab : Panel.tabs_ )
                    if( Tab.provider_ == "hc.document" && hc::workspace::SamePlace( Tab.location_, At ) ) Found = true;
            if( !Found ) continue;
            if( Main->Workspaces()->Current() != Page && !( Main = Main->Windows().Select( Page->Id(), Main ) ) ) return false;
        }
        auto* Set = Page->Panels();
        if( !Set ) continue;
        for( auto* Panel : Set->Panels() )
        {
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
            {
                if( !Panel->IsToolTab( Index ) ) continue;
                const auto Tab = Panel->CaptureWorkspace( Index ).tabs_.value( 0 );
                if( Tab.provider_ != "hc.document" || !hc::workspace::SamePlace( Tab.location_, At ) ) continue;
                if( Main->Workspaces()->Current() != Page && !( Main = Main->Windows().Select( Page->Id(), Main ) ) ) return false;
                if( Page->Solo() && Page->Solo()->IsHidden( Panel ) ) Page->Solo()->ShowBoth();
                Set->SetActive( Panel );
                Panel->ActivateTab( Index );
                Panel->SetFocusView( Index );
                return true;
            }
        }
    }
    return false;
}
}

CDocumentPage* CmpPanel::Document( int Index ) const
{
    if( Index < 0 ) Index = CurrentTabIndex();
    const auto State = vecTabStates.value( Index );
    return State ? qobject_cast<CDocumentPage*>( State->QuickView ) : nullptr;
}

bool CmpPanel::SupportsDocument( const QString& Name )
{
    const auto Catalog = hc::document::SharedHandlerCatalog( hc::settings::AppSettings() );
    const auto Extension = QFileInfo( Name ).suffix().toLower().toStdString();
    // 일반 압축 파일과 실행 파일은 그림책인지 이름만으로 알 수 없다. 전문 확장자만 바로 연다.
    if( Extension != "cbz" && Extension != "cbr" && Extension != "cb7"
        && std::ranges::find( hc::document::ImageBookExtensions, Extension ) != hc::document::ImageBookExtensions.end() ) return false;
    const auto* Viewer = Catalog->registry_.Find( "builtin.hyperviewer" );
    return Viewer && hc::document::DocumentHandlerResolver::Supports( *Viewer, hc::document::DocumentIntent::View, { Name.toStdString() } );
}

bool CmpPanel::CanOpenDocument( QModelIndex Index ) const
{
    const auto State = vecTabStates.value( CurrentTabIndex() );
    if( !State || State->tool_ || State->SystemView || State->pending_ ) return false;
    const auto* Model = static_cast<const CFSModel*>( State->Model );
    while( const auto* Proxy = qobject_cast<const QAbstractProxyModel*>( Index.model() ) ) Index = Proxy->mapToSource( Index );
    if( !Model || !Model->CanUseSnapshot() || !Index.isValid() || Index.model() != Model ) return false;
    const auto Entry = Model->GetFileInfo( Index );
    return Entry && Entry->storageEntry_ && !Entry->storageEntry_->directory_ && !( Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY )
        && SupportsDocument( Entry->Name_ );
}

bool CmpPanel::OpenDocument( QModelIndex Index )
{
    if( !CanOpenDocument( Index ) ) return false;
    auto* Model = static_cast<CFSModel*>( vecTabStates[CurrentTabIndex()]->Model );
    while( const auto* Proxy = qobject_cast<const QAbstractProxyModel*>( Index.model() ) ) Index = Proxy->mapToSource( Index );
    auto* Main = qobject_cast<QMainUI*>( window() );
    auto* Set = CPanelSet::Owner( this );
    if( !Main || !Set ) return false;
    const auto Entry = Model->GetFileInfo( Index );
    if( !Entry || !Entry->storageEntry_ || Entry->storageEntry_->directory_ ) return false;
    const auto File = *Entry->storageEntry_;
    const auto At = File.locator_;
    if( ShowDocument( Main, At ) ) return true;
    auto* Tabs = Documents( Main );
    if( !Tabs ) return false;
    QPointer<CmpPanel> Into = Set->Target( this );
    if( !Into ) Into = this;
    CDocumentPage::Resolver Resolve;
    if( !At.nesting_.empty() || ( At.kind_ != LocatorKind::Local && At.kind_ != LocatorKind::Smb ) )
    {
        auto Reader = Model->ProviderFor( File );
        if( !Reader ) return false;
        std::shared_ptr<IWritableStorage> Writer;
        if( At.kind_ == LocatorKind::Plugin && Model->GetRoot() ) Writer = Model->GetRoot()->WriteProvider();
        Resolve = [Reader, Writer, File]( const Locator&, OperationContext ) -> Result<hc::plugins::HostedViewerSession::DocumentInput> {
            return hc::plugins::HostedViewerSession::DocumentInput{ std::make_shared<ProviderContentSource>( Reader, File ), Writer };
        };
    }
    bool Existing = false;
    auto* Page = CDocumentPage::Open( *Tabs, At, {}, Into, &Existing, Resolve );
    if( Existing )
    {
        // 삭제 되돌리기를 기다리는 화면은 열린 워크스페이스 검색에서 빠진다. 그 화면을 먼저 정리한다.
        if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() )
            if( auto* Workspaces = Bridge->Workspaces() ) Workspaces->FinishUndo();
        // 뷰어의 답을 기다리는 동안 패널이 없어졌을 수 있다.
        if( !Into ) return false;
        Page = CDocumentPage::Open( *Tabs, At, {}, Into, &Existing, std::move( Resolve ) );
    }
    if( !Page || Existing ) return false;
    const int Added = Into->OpenToolTab( Page, Page->Header() );
    if( Added < 0 ) { delete Page; return false; }
    Into->bindDocument( Page );
    if( Main->Solo() && Main->Solo()->IsHidden( Into ) ) Main->Solo()->ShowBoth();
    Set->SetActive( Into );
    Into->SetFocusView( Added );
    emit Into->sigDeferredWorkspaceSave();
    return true;
}

hc::document::DocumentTabs* CmpPanel::bookDocuments() { return Documents(qobject_cast<QMainUI*>(window())); }

void CmpPanel::bindDocument( CDocumentPage* Page )
{
    const int At = ToolTab( Page );
    if( At >= 0 ) {
        BookPanel::BindDocument(this,Page,vecTabStates[At]->workspace_.view_);
        Page->Capture( vecTabStates[At]->workspace_ );
    }
    connect( Page, &CDocumentPage::tabKeyRequested, this, [this, Page]( int Step ) {
        if( Document() != Page ) return;
        if( Step == 2 ) RequestCloseTab( CurrentTabIndex() );
        else if( Step == 1 ) NextTab();
        else if( Step == -1 ) PrevTab();
    }, Qt::QueuedConnection );
    connect( Page, &CDocumentPage::changed, this, [this, Page] {
        const int Index = ToolTab( Page );
        if( Index < 0 ) return;
        const auto State = vecTabStates[Index];
        if (Page->nextBook_ && Page->Document()->CloseRefused()) Page->nextBook_ = {};
        const auto Previous = hc::workspace::ViewerSessionOf( State->workspace_ );
        const bool Renamed = State->workspace_.location_ != Page->Document()->Location();
        if( Renamed ) QTimer::singleShot( 0, Page, [Owner = QPointer<CmpPanel>( this ), Page] {
            if( Owner && Owner->ToolTab( Page ) >= 0 ) Owner->mergeSavedDocument( Page );
        } );
        const bool Moved = Renamed || State->workspace_.view_.value( "hc.document.dirty" ).toBool() != Page->Dirty();
        Page->Capture( State->workspace_ );
        if( Moved || Previous != Page->Document()->SessionId() ) emit sigDeferredWorkspaceSave();
        if( ui.tabWidget->tabText( Index ) != Page->Header() )
        {
            ui.tabWidget->setTabText( Index, Page->Header() );
            ui.tabWidget->setTabToolTip( Index, Page->Title() );
            syncPanelChrome();
            emit sigTitleChanged();
        }
        if( Index == CurrentTabIndex() ) syncDocument();
    } );
    connect( Page, &CDocumentPage::closeRequested, this, [this, Page] {
        auto Next = std::move(Page->nextBook_);
        if (!Next || !Next()) CloseToolTab(Page);
    } );
    connect( Page, &CDocumentPage::returnFocusRequested, this, [this, Page] {
        if( Document() != Page ) return;
        auto* Set = CPanelSet::Owner( this );
        auto* Other = Set ? Set->Target( this ) : nullptr;
        if( Other && Other != this )
        {
            Set->SetActive( Other );
            Other->SetFocusView( Other->CurrentTabIndex() );
            return;
        }
        // 한 패널이면 문서를 열었던 목록으로 돌아간다.
        int At = FindTab( vecTabStates[CurrentTabIndex()]->toolFrom_ );
        if( At < 0 ) for( int I = 0; I < TabCount(); ++I ) if( !IsToolTab( I ) ) { At = I; break; }
        if( At >= 0 ) { ActivateTab( At ); SetFocusView( At ); }
        else tabs_->setFocus( Qt::ShortcutFocusReason );
    } );
}

void CmpPanel::mergeSavedDocument( CDocumentPage* Page )
{
    auto* Main = qobject_cast<QMainUI*>( window() );
    if( !Main || !Main->Workspaces() ) return;
    const auto At = Page->Document()->Location();
    const hc::ui::UnsavedItems None;
    for( auto* Workspace : Main->Workspaces()->Pages() )
    {
        if( !Workspace->IsOpened() )
        {
            auto Saved = Workspace->Capture();
            for( auto& Panel : Saved.panels_ )
                for( int I = Panel.tabs_.size() - 1; I >= 0; --I )
                {
                    const auto Tab = Panel.tabs_.at( I );
                    if( Tab.provider_ != "hc.document" || !hc::workspace::SamePlace( Tab.location_, At )
                        || hc::workspace::HoldsDocument( Tab ) ) continue;
                    retireSaved( Main, { Workspace->Id(), nullptr }, Tab, None );
                    if( Panel.tabs_.size() == 1 ) { Panel.tabs_[I] = hc::workspace::DefaultSession().workspaces_.first().panels_.first().tabs_.first(); Panel.tabs_[I].id_ = Tab.id_; }
                    else
                    {
                        Panel.tabs_.removeAt( I );
                        if( I < Panel.active_ || Panel.active_ >= Panel.tabs_.size() ) --Panel.active_;
                    }
                }
            Workspace->Prepare( Saved );
            continue;
        }
        for( auto* Owner : Workspace->Panels()->Panels() )
            for( int I = Owner->TabCount() - 1; I >= 0; --I )
            {
                if( !Owner->isDocument( I ) || Owner->Document( I ) == Page || Owner->DescribeWork( I ).unsaved_ ) continue;
                const auto Other = Owner->CaptureWorkspace( I ).tabs_.value( 0 );
                // 다른 뷰어에는 독립된 세션이 있다. 저장 뒤 늦게 온 입력도 뷰어가 한 번 더 확인한다.
                if( hc::workspace::SamePlace( Other.location_, At ) ) Owner->closeTabAt( I, &None );
            }
    }
}

bool CmpPanel::syncDocument()
{
    const auto* Page = Document();
    if( !Page ) return false;
    ui.lblStatus->setText( Page->StatusLeft() );
    ui.lblVolumeStatus->clear();
    if( status_ )
    {
        status_->setLeftText( Page->StatusLeft() );
        const auto Notice = Page->property( "hc.book.notice" ).toString();
        status_->setRightText( Notice.isEmpty() ? Page->StatusRight() : Notice );
        status_->setToolTip( {} );
    }
    return true;
}

bool CmpPanel::isDocument( int Index ) const
{
    const auto State = vecTabStates.value( Index );
    return State && ( Document( Index ) || State->workspace_.provider_ == "hc.document" );
}

bool CmpPanel::ShowExistingDocument( QWidget* Window, const hc::workspace::TabState& Tab )
{
    auto* Main = qobject_cast<QMainUI*>( Window );
    return Main && Tab.provider_ == "hc.document" && ShowDocument( Main, Tab.location_ );
}

void CmpPanel::ForgetDocument( hc::workspace::TabState& Tab )
{
    hc::workspace::SetViewerSession( Tab, {} );
    Tab.view_.remove( "hc.document.dirty" );
    // 빠른 보기에서 고치던 문서는 폴더 탭의 상세로 적혀 있다.
    if( hc::workspace::DetailOf( Tab )["type"] == "document" ) hc::workspace::SetDetail( Tab, {} );
}

bool CmpPanel::ConfirmDocuments( const QList<QPair<CmpPanel*, QStringList>>& Groups, hc::ui::UnsavedItems& Approved, bool Panel )
{
    using namespace hc::ui::workspace;
    // 묻는 동안 더 고친 것은 사용자가 보지 못했다. 더 물을 것이 없을 때까지 묻는다.
    for( ;; )
    {
        hc::ui::UnsavedItems New;
        QList<RunningItem> Work;
        Entry Description;
        Description.name_ = Panel ? tr( "패널" ) : tr( "선택한 탭" );
        for( const auto& [Owner, Ids] : Groups )
        {
            PanelEntry Part;
            for( const auto& Id : Ids )
            {
                const int Index = Owner->FindTab( Id );
                if( Index < 0 || ( !Panel && Owner->vecTabStates[Index]->workspace_.lock_.kind_ != hc::workspace::TabLockKind::None ) ) continue;
                Part.tabs_.append( TabEntry{} );
                const auto Held = Owner->isDocument( Index ) ? Owner->UnsavedOf( Index ) : hc::ui::UnsavedItems{};
                if( hc::ui::AllAnswered( Approved, Held ) ) continue;
                New += Held;
                Work.append( { RunningItem::Kind::Document, Id, "document", Owner->tabCaption( Index ),
                    tr( "저장하지 않은 내용은 닫으면 사라집니다." ) } );
            }
            if( !Part.tabs_.isEmpty() ) Description.panels_.append( Part );
        }
        if( Work.isEmpty() ) return true;
        CWorkspaceDeleteDialog Dialog( Description, Work, Groups.first().first );
        if( Dialog.exec() != QDialog::Accepted ) return false;
        Approved += New;
    }
}

void CmpPanel::returnDocument( QMainUI* Main, const Place& From, DocumentTab* Tab )
{
    auto* Manager = Main->Workspaces();
    auto* Page = Manager ? Manager->Find( From.workspace_ ) : nullptr;
    const auto Tell = [Main, Title = Tab->Title()]( const QString& Where ) {
        Main->statusBar()->showMessage( Where.isEmpty() ? tr( "‘%1’ 문서를 닫지 않았습니다. 저장하지 않은 내용이 있는지 확인하세요." ).arg( Title )
            : tr( "‘%1’ 문서를 닫지 않고 ‘%2’ 워크스페이스에 다시 열었습니다. 저장하지 않은 내용이 있는지 확인하세요." ).arg( Title, Where ), 8000 );
    };
    // 아직 열지 않은 워크스페이스에는 화면을 만들지 않고 저장한 탭으로 돌려놓는다.
    if( Page && !Page->IsOpened() && !Tab->Running() )
    {
        auto Saved = Page->Capture();
        if( const auto Into = std::ranges::find_if( Saved.panels_, []( const auto& Each ) { return Each.tabs_.size() < MaxTabs; } ); Into != Saved.panels_.end() )
        {
            hc::workspace::TabState Kept;
            Kept.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
            auto* View = CDocumentPage::Adopt( Tab, Main );
            View->hide();
            View->Capture( Kept );
            View->deleteLater();
            Into->tabs_.append( Kept );
            Page->Prepare( Saved );
            if( auto* Any = Main->Panels() ? Main->Panels()->Active() : nullptr ) emit Any->sigDeferredWorkspaceSave();
            Tell( Page->Name() );
            return;
        }
    }
    auto* Set = Page && Page->IsOpened() ? Page->Panels() : Main->Panels();
    auto* Into = !Set ? nullptr : From.panel_ && Set->Shown().contains( From.panel_ ) ? From.panel_.data() : Set->Active();
    const auto Again = [Main, From = Place{ From.workspace_, nullptr }, Tab] { returnDocument( Main, From, Tab ); };
    if( !Into ) { QTimer::singleShot( 500, Tab, Again ); return; }
    auto* View = CDocumentPage::Adopt( Tab, Into );
    const int Added = Into->OpenToolTab( View, View->Header() );
    if( Added < 0 )
    {
        // 탭 한도가 찼으면 새 탭이 생길 때까지 같은 뷰어를 살려 둔다.
        Tab->Retire();
        Tab->hide();
        Tab->setParent( Main );
        delete View;
        Main->statusBar()->showMessage( tr( "‘%1’ 문서를 다시 표시할 탭이 필요합니다. 다른 탭을 닫아 주세요." ).arg( Tab->Title() ), 8000 );
        QTimer::singleShot( 1000, Tab, Again );
        return;
    }
    Tab->show();
    Into->bindDocument( View );
    if( Set == Main->Panels() )
    {
        if( Main->Solo() && Main->Solo()->IsHidden( Into ) ) Main->Solo()->ShowBoth();
        Set->SetActive( Into );
        Into->SetFocusView( Added );
    }
    emit Into->sigDeferredWorkspaceSave();
    // 닫은 곳이 없어졌거나 앞에 있지 않으면 어디로 돌아왔는지 알린다.
    const auto* Where = Page && Page->IsOpened() ? Page : Manager ? Manager->Current() : nullptr;
    Tell( Where && ( Where != Page || Where != Manager->Current() ) ? Where->Name() : QString{} );
}

QString CmpPanel::SettleQuick( CQuickView* View, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until )
{
    using hc::ui::CloseReply;
    if( !View || !View->NeedsReply() ) return {};
    // 기다리는 동안 다시 읽지 않는다. 그 사이에 고친 것은 답한 내용이 아니다.
    const auto Now = View->Content();
    const auto Answer = Now ? hc::ui::AnswerFor( Approved, *Now ) : std::nullopt;
    const QPointer<CQuickView> Quick = View;
    const QPointer<QMainUI> Main = qobject_cast<QMainUI*>( View->window() );
    const auto Title = View->Title();
    auto Reply = View->Retire( Answer );
    bool Told = false;
    if( Reply == CloseReply::Waiting )
    {
        ++settling_;
        const auto Leave = qScopeGuard( [] { --settling_; } );
        QEventLoop Loop;
        QElapsedTimer Time;
        QTimer Timer;
        QObject::connect( &Timer, &QTimer::timeout, &Loop, [&] {
            Reply = Quick ? Quick->Retire( Answer ) : CloseReply::Closed;
            // Windows 가 끝날 때는 더 기다리지 않는다. 닫지 않은 것으로 두면 그쪽 검사가 보관한다.
            if( Reply != CloseReply::Waiting || Until.hasExpired() || ( Main && Main->SessionEnding() ) ) { Loop.quit(); return; }
            if( Told || !Main || Time.elapsed() < 300 ) return;
            Told = true;
            Main->statusBar()->showMessage( tr( "‘%1’ 문서에 저장하지 않은 내용이 있는지 확인하고 있습니다." ).arg( Title ) );
        } );
        Time.start();
        Timer.start( 20 );
        // 그동안의 키와 마우스는 버리지 않고 끝난 뒤에 처리한다.
        Loop.exec( QEventLoop::ExcludeUserInputEvents );
    }
    if( !Quick || Reply == CloseReply::Closed )
    {
        if( Told && Main ) Main->statusBar()->clearMessage();
        return {};
    }
    Quick->KeepOpen();
    const auto Why = ( Reply == CloseReply::Waiting ? tr( "‘%1’ 문서가 응답하지 않아 닫지 않았습니다." )
        : tr( "‘%1’ 문서를 닫지 않았습니다. 저장하지 않은 내용이 있는지 확인하세요." ) ).arg( Title );
    if( Main ) Main->statusBar()->showMessage( Why, 8000 );
    return Why;
}

void CmpPanel::retireViewer( QMainUI* Main, const Place& From, DocumentTab* Tab, const std::optional<hc::ui::UnsavedItem>& Answer )
{
    if( !Main || !Tab || Main->Windows().ProtectsViewer( Tab->SessionId() ) ) return;
    // 패널이 먼저 사라져도 뷰어의 마지막 확인이 끝날 때까지 편집 화면을 유지한다.
    Tab->Retire();
    Tab->hide();
    Tab->setParent( Main );
    auto* Timer = new QTimer( Tab );
    Timer->setInterval( 100 );
    QObject::connect( Timer, &QTimer::timeout, Tab, [From, Tab, Timer, Answer, Sent = false, Tries = 0]() mutable {
        auto* Main = qobject_cast<QMainUI*>( Tab->window() );
        if( !Main ) return;
        if( Tab->CurrentState() == DocumentTab::State::Closed ) { Timer->stop(); Tab->deleteLater(); return; }
        if( !Sent && !Tab->Busy() ) Sent = Answer ? Tab->Discard( Answer ) : Tab->CloseIfClean();
        if( Tab->CurrentState() == DocumentTab::State::Closed ) { Timer->stop(); Tab->deleteLater(); return; }
        // 저장하거나 복구 사본을 쓰는 중이었으면 마친 뒤에 다시 청한다.
        if( Tab->CloseRefused() && Tab->Error() == "document-close-busy" ) { Tab->Retire(); Sent = false; }
        if( !Tab->CloseRefused() && ++Tries < 300 && ( !Sent || Tab->Running() ) ) return;
        Timer->stop();
        Timer->deleteLater();
        // 고친 것이 없다고 뷰어가 알린 문서다. 정리가 늦거나 뷰어가 끝났다고 되돌려 놓으면 사용자가 할 일이 없다.
        if( !Answer && !Tab->CloseRefused() && !Tab->HasChanges() && Tab->Known() ) { Tab->deleteLater(); return; }
        // 버리겠다고 답하지 않은 내용이 있거나, 버렸는지 알 수 없다.
        if( !Answer || Tab->Running() || Tab->Error() == "document-stale-revision" ) { returnDocument( Main, From, Tab ); return; }
        Main->statusBar()->showMessage( tr( "%1의 복구 사본을 정리하지 못했습니다." ).arg( Tab->Title() ), 8000 );
        Tab->deleteLater();
    } );
    Timer->start();
}

void CmpPanel::retireSaved( QMainUI* Main, const Place& From, const hc::workspace::TabState& Saved, const hc::ui::UnsavedItems& Approved )
{
    auto Id = hc::workspace::ViewerSessionOf( Saved );
    auto At = std::optional( Saved.location_ );
    const bool Own = Saved.provider_ == "hc.document";
    if( !Own )
    {
        // 빠른 보기에서 고치다가 닫은 문서다. 세션과 원본의 위치가 폴더 탭의 상세에 있다.
        const auto Detail = hc::workspace::DetailOf( Saved );
        const auto View = Detail["type"] == "document" ? Detail["view"].toObject() : QJsonObject{};
        Id = View["session"].toString();
        At = hc::workspace::DecodeLocation( View["location"].toObject() );
    }
    if( Id.isEmpty() || !At || ( Main && Main->Windows().ProtectsViewer( Id ) ) ) return;
    auto* Tabs = Documents( Main );
    if( !Tabs || Tabs->Find( *At, Id ) ) return;
    auto* Tab = Tabs->Open( *At, Id, Main );
    if( !Tab ) return;
    if( !Own ) Tab->RestoreDirty( true );
    else if( Saved.view_["hc.document.dirty"].isBool() ) Tab->RestoreDirty( Saved.view_["hc.document.dirty"].toBool() );
    retireViewer( Main, From, Tab, hc::ui::AnswerFor( Approved, Tab->Content() ) );
}

void CmpPanel::retireDocument( int Index, const hc::ui::UnsavedItems& Approved )
{
    auto* Main = qobject_cast<QMainUI*>( window() );
    if( !Main ) return;
    const auto* Page = Main->Workspaces() ? Main->Workspaces()->Owner( this ) : nullptr;
    const Place From{ Page ? Page->Id() : QString{}, this };
    if( auto* View = Document( Index ) )
    {
        View->disconnect( this );
        View->Document()->disconnect( View );
        retireViewer( Main, From, View->Document(), hc::ui::AnswerFor( Approved, View->Document()->Content() ) );
    }
    else retireSaved( Main, From, vecTabStates[Index]->workspace_, Approved );
}

void CmpPanel::DiscardDocuments( QMainWindow* Window, CWorkspacePage* Workspace, const hc::ui::UnsavedItems& Approved )
{
    if( Workspace->IsOpened() )
    {
        for( auto* Panel : Workspace->Panels()->Shown() )
            for( int I = 0; I < Panel->TabCount(); ++I )
                if( Panel->isDocument( I ) || Panel->KeepsDocument( I ) ) Panel->retireDocument( I, Approved );
        return;
    }
    QList<hc::workspace::TabState> Tabs;
    for( const auto& Panel : Workspace->Capture().panels_ ) Tabs += Panel.tabs_;
    DiscardSaved( qobject_cast<QMainUI*>( Window ), {}, Tabs, Approved );
}

bool CmpPanel::closeDocument( int Index )
{
    auto* Page = Document( Index );
    if( !Page && isDocument( Index ) )
    {
        restoreTab( Index );
        Page = Document( Index );
    }
    if( !Page ) return false;
    auto* Tab = Page->Document();
    if( Tab->CurrentState() == DocumentTab::State::Closed ) return true;
    const auto Now = Tab->Content();
    if( !Tab->Running() && Tab->SessionId().isEmpty() && Tab->Dirty() )
    {
        if( hc::ui::MessageDialog::question( this, tr( "문서 탭 닫기" ),
            tr( "%1에서 고친 내용을 되살릴 수 없습니다. 탭을 닫으시겠습니까?" ).arg( Page->Title() ),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel ) == QMessageBox::Discard ) Tab->Discard( Now );
        return false;
    }
    if( !Tab->Running() && !Tab->SessionId().isEmpty() )
    {
        // 고친 것이 없으면 보관소가 마지막으로 확인하고 닫는다. 확인하지 못하면 다시 표시한다.
        if( !Tab->Dirty() && Tab->Known() ) Tab->CloseIfClean();
        else if( hc::ui::MessageDialog::question( this, tr( "문서 탭 닫기" ),
                tr( "%1의 보관한 내용을 버리고 닫으시겠습니까?" ).arg( Page->Title() ),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel ) == QMessageBox::Discard ) Tab->Discard( Now );
    }
    else
    {
        if( Tab->Dirty() ) ActivateTab( Index );
        Page->RequestClose();
    }
    // 실제 제거는 뷰어의 닫기 응답을 받은 뒤에 한다.
    return false;
}

void CmpPanel::prepareDocument( const TySpTabState& State )
{
    if( State->workspace_.provider_ == "hc.document" ) State->tool_ = true;
}

void CmpPanel::restoreDocument( int Index )
{
    const auto State = vecTabStates[Index];
    if( !State->pending_ || State->QuickView ) return;
    auto* Tabs = Documents( qobject_cast<QMainUI*>( window() ) );
    bool Existing = false;
    auto* Page = Tabs ? CDocumentPage::Restore( *Tabs, State->workspace_, this, &Existing ) : nullptr;
    if( !Page || Existing )
    {
        SetPaneStatus( Existing ? tr( "이미 열린 문서입니다." ) : tr( "문서 뷰어를 열 수 없습니다." ) );
        return;
    }
    State->pending_ = false;
    State->QuickView = Page;
    Page->ApplyColorScheme( TyStColorSchemeMgr::GetInstance()->Current() );
    connect( Page, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated );
    bindDocument( Page );
    replacePage( Index, Page );
    ui.tabWidget->setTabText( Index, Page->Header() );
    ui.tabWidget->setTabToolTip( Index, Page->Title() );
}
