#include "stdafx.h"
#include "documentPage.hpp"
#include "../bookBinding.hpp"

/// 고유 라이브러리
#include "UniqueLibs/workspace/workspaceState.hpp"

CDocumentPage::CDocumentPage( QWidget* Parent ) : CViewT( Parent )
{
    setObjectName( "hc.documentPage" );
}

CDocumentPage* CDocumentPage::Open( Tabs& Manager, hc::storage::Locator At, QString SessionId,
                                   QWidget* Parent, bool* Existing, Resolver Resolve )
{
    auto* Found = Manager.Find( At, SessionId );
    if ( Existing ) *Existing = Found != nullptr;
    if ( Found ) return qobject_cast<CDocumentPage*>( Found->parentWidget() );

    auto* Page = new CDocumentPage( Parent );
    auto* Document = Manager.Open( std::move( At ), std::move( SessionId ), Page, std::move( Resolve ) );
    if ( !Document ) { delete Page; return nullptr; }
    Page->attach( Document );
    return Page;
}

CDocumentPage* CDocumentPage::Adopt( hc::document::DocumentTab* Document, QWidget* Parent )
{
    auto* Page = new CDocumentPage( Parent );
    Document->Retire( false );
    Page->attach( Document );
    return Page;
}

void CDocumentPage::attach( hc::document::DocumentTab* Document )
{
    auto* Page = this;
    Page->document_ = Document;
    auto* Rows = new QVBoxLayout( Page );
    Rows->setContentsMargins( 0, 0, 0, 0 );
    Rows->addWidget( Document );
    Page->setFocusProxy( Document );
    Page->setWindowTitle( Document->Header() );
    using Tab = hc::document::DocumentTab;
    connect( Document, &Tab::activated, Page, &CViewT::sig_NotifyViewActivated );
    connect( Document, &Tab::changed, Page, [Page] {
        Page->setWindowTitle( Page->Header() );
        emit Page->changed();
    } );
    connect( Document, &Tab::closeRequested, Page, &CDocumentPage::closeRequested );
    connect( Document, &Tab::returnFocusRequested, Page, &CDocumentPage::returnFocusRequested );
    connect( Document, &Tab::tabKeyRequested, Page, &CDocumentPage::tabKeyRequested );
}

QString CDocumentPage::Header() const
{
    if (bookTitle_.isEmpty()) return document_->Header();
    return book_ ? hc::books::BookCaption(bookTitle_,book_->Part()) : bookTitle_;
}

void CDocumentPage::Capture( hc::workspace::TabState& Tab ) const
{
    if (book_) {
        Tab.view_.remove("hc.book.page");
        Tab.view_.remove("hc.book.caption");
        const auto View = book_->View();
        for (auto It = View.begin(); It != View.end(); ++It) Tab.view_.insert(It.key(),It.value());
    }
    Tab.location_ = document_->Location();
    Tab.provider_ = QStringLiteral( "hc.document" );
    hc::workspace::SetViewerSession( Tab, document_->SessionId() );
    if( document_->Known() ) Tab.view_["hc.document.dirty"] = document_->Dirty();
}

CDocumentPage* CDocumentPage::Restore( Tabs& Manager, const hc::workspace::TabState& Tab,
                                      QWidget* Parent, bool* Existing, Resolver Resolve )
{
    if ( Tab.provider_ != QStringLiteral( "hc.document" ) ) return nullptr;
    auto* Page = Open( Manager, Tab.location_, hc::workspace::ViewerSessionOf( Tab ), Parent, Existing, std::move( Resolve ) );
    if( Page && ( !Existing || !*Existing ) && Tab.view_["hc.document.dirty"].isBool() )
        Page->Document()->RestoreDirty( Tab.view_["hc.document.dirty"].toBool() );
    return Page;
}
