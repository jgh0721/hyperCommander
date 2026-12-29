#include "stdafx.h"
#include "previewFullscreen.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "cmpPanelBooks.hpp"
#include "Components/documentPage.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "Components/cmpView.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/windowGeometry.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDockWidget>
#include <QEvent>
#include <QStatusBar>
#include <QToolBar>

DECLARE_CMNLIBSV2_NAMESPACE

CPreviewFullscreen::CPreviewFullscreen( QMainWindow* Window, CPanelSet* Set )
    : QObject( Window ), window_( Window ), set_( Set )
{
    setObjectName( "hc.previewFullscreen" );
}

CmpPanel* CPreviewFullscreen::PreviewPanel() const
{
    if (book_) {
        for (auto* Panel : set_->Panels()) if (Panel->Document() == book_) return Panel;
        return nullptr;
    }
    if (auto* Reader = BookPanel::Reader(set_->Active())) return Reader;
    for( auto* Panel : set_->Shown() )
        if( qobject_cast<CQuickView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) ) return Panel;
    return nullptr;
}

CQuickView* CPreviewFullscreen::Preview() const
{
    const auto* Panel = PreviewPanel();
    return Panel ? qobject_cast<CQuickView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) : nullptr;
}

bool CPreviewFullscreen::CanToggle() const
{
    if( active_ || BookPanel::Reader(set_->Active()) ) return true;
    const auto* View = Preview();
    return View && View->CanFullscreen();
}

bool CPreviewFullscreen::Enter()
{
    auto* View = Preview();
    auto* Reader = BookPanel::Reader(set_->Active());
    if( active_ || !window_->isVisible() || (!Reader && (!View || View->HasVideo() || !View->CanFullscreen())) ) return false;
    book_ = Reader ? Reader->Document() : nullptr;
    view_ = View;
    inside_ = View && View->HasKeyboard();
    path_ = View ? View->DocumentPath() : QString{};
    geometry_ = window_->saveGeometry();
    state_ = window_->windowState() & ~Qt::WindowMinimized;
    // 화면 반쪽에 붙인 창도 그 자리로 돌아오게 지금 자리를 그대로 기억한다.
    normal_ = window_->isMaximized() ? window_->normalGeometry() : window_->geometry();
    active_ = true;
    hideChrome();
    const auto Keys = hc::ui::CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), "hc.panel.toggleSolo" );
    const auto Plain = std::find_if( Keys.cbegin(), Keys.cend(), []( const QKeySequence& Key ) { return Key[0].keyboardModifiers() == Qt::NoModifier; } );
    if (Reader) Reader->Document()->Document()->Send({{"action","hostFullscreen"},{"active",true}});
    else View->SetFullscreen( true, Plain != Keys.cend() ? Plain->toString( QKeySequence::NativeText ) : QString{} );
    emit activeChanged( true );
    window_->showFullScreen();
    if( view_ ) view_->EnsureKeyboardFocusOnView();
    if (book_) static_cast<CDocumentPage*>(book_.data())->EnsureKeyboardFocusOnView();
    return true;
}

void CPreviewFullscreen::Leave( Keyboard Where )
{
    if( !active_ ) return;
    active_ = false;
    const QPointer<CQuickView> View = std::exchange( view_, nullptr );
    const auto Path = View ? View->DocumentPath() : QString{};
    if( View ) View->SetFullscreen( false );
    if (auto* Page = qobject_cast<CDocumentPage*>(book_.data()))
        Page->Document()->Send({{"action","hostFullscreen"},{"active",false}});
    book_.clear();
    showChrome();
    window_->setWindowState( state_ );
    if( !( state_ & Qt::WindowMaximized ) ) hc::ui::SetWindowGeometryInWorkArea( *window_, normal_ );
    emit activeChanged( false );
    if( !View ) return;
    if( !Path.isEmpty() && Path != path_ ) emit documentLeft( Path );
    // 목록에서 들어왔으면 목록으로 돌아가 계속 넘겨 본다. 고친 문서는 놓치지 않게 문서 안에 둔다.
    if( Where == Keyboard::List || ( !inside_ && View->Unpin() ) ) emit listFocusRequested();
    else View->EnsureKeyboardFocusOnView();
}

void CPreviewFullscreen::ContentChanged()
{
    if( active_ && (book_ ? !PreviewPanel() : !view_ || view_ != Preview()) ) Leave();
}

void CPreviewFullscreen::hideChrome()
{
    const auto Hide = [this]( QWidget* Widget ) {
        if( !Widget ) return;
        // 접은 줄을 다른 코드가 다시 보이려 하면 나온 뒤에 보인다.
        Widget->installEventFilter( this );
        watched_.append( Widget );
        if( Widget->isHidden() ) return;
        hidden_.append( Widget );
        Widget->hide();
    };
    Hide( window_->menuWidget() );
    // statusBar() 는 없으면 새로 만든다.
    Hide( window_->findChild<QStatusBar*>( QString(), Qt::FindDirectChildrenOnly ) );
    for( auto* Bar : window_->findChildren<QToolBar*>( QString(), Qt::FindDirectChildrenOnly ) ) Hide( Bar );
    for( auto* Dock : window_->findChildren<QDockWidget*>( QString(), Qt::FindDirectChildrenOnly ) ) Hide( Dock );
    for( auto* Child : window_->centralWidget()->findChildren<QWidget*>( QString(), Qt::FindDirectChildrenOnly ) )
        if( !Child->isWindow() && !Child->isAncestorOf( set_->Tree() ) ) Hide( Child );
}

void CPreviewFullscreen::showChrome()
{
    for( const auto& Widget : std::exchange( watched_, {} ) )
        if( Widget ) Widget->removeEventFilter( this );
    for( const auto& Widget : std::exchange( hidden_, {} ) )
        if( Widget ) Widget->show();
}

bool CPreviewFullscreen::eventFilter( QObject* Watched, QEvent* Event )
{
    if( active_ && Event->type() == QEvent::ShowToParent )
    {
        const QPointer<QWidget> Widget = static_cast<QWidget*>( Watched );
        if( !hidden_.contains( Widget ) ) hidden_.append( Widget );
        QMetaObject::invokeMethod( this, [this, Widget] { if( active_ && Widget ) Widget->hide(); }, Qt::QueuedConnection );
    }
    return QObject::eventFilter( Watched, Event );
}
