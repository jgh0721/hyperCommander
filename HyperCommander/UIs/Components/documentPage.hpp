#pragma once

/// UIs
#include "cmpView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/documentTabs.hpp"

namespace hc::books { class BookBinding; }
namespace hc::workspace { struct TabState; }

class CDocumentPage final : public CViewT
{
    Q_OBJECT

public:
    using Tabs = hc::document::DocumentTabs;
    using Resolver = hc::document::TabResolver;
    using State = hc::document::DocumentTab::State;

    static CDocumentPage* Open( Tabs& Manager, hc::storage::Locator At, QString SessionId,
                                QWidget* Parent, bool* Existing = nullptr, Resolver Resolve = {} );
    static CDocumentPage* Restore( Tabs& Manager, const hc::workspace::TabState& Tab,
                                   QWidget* Parent, bool* Existing = nullptr, Resolver Resolve = {} );
    static CDocumentPage* Adopt( hc::document::DocumentTab* Document, QWidget* Parent );
    void Capture( hc::workspace::TabState& Tab ) const;
    hc::document::DocumentTab* Document() const { return document_; }
    QString Title() const { return document_->Title(); }
    QString Header() const;
    QString bookTitle_;
    hc::books::BookBinding* book_ = nullptr;
    std::function<bool()> nextBook_;
    QString StatusLeft() const { return document_->StatusLeft(); }
    QString StatusRight() const { return document_->StatusRight(); }
    State CurrentState() const { return document_->CurrentState(); }
    bool Dirty() const { return document_->Dirty(); }
    QString CopyProblem() const
    {
        return Dirty() ? tr( "저장하지 않은 문서입니다. 저장한 뒤 다시 여세요." ) : tr( "같은 문서는 두 탭에 열 수 없습니다. 탭을 옮기세요." );
    }
    bool Save() { return document_->Save(); }
    bool SaveAs( const QString& Path = {} ) { return document_->SaveAs( Path ); }
    bool Undo() { return document_->Undo(); }
    bool Redo() { return document_->Redo(); }
    bool Find() { return document_->Find(); }
    bool CanFind() const { return document_->CanFind(); }
    bool SearchFor( const QString& Text ) { return document_->SearchFor( Text ); }
    bool RequestClose() { return document_->RequestClose(); }
    bool IsEditing() const override { return document_ && document_->HasInputFocus(); }
    void EnsureKeyboardFocusOnView() const override { document_->Focus(); }
    void CloseView() override { if( document_->parentWidget() == this ) RequestClose(); }

signals:
    void changed();
    void closeRequested();
    void returnFocusRequested();
    void tabKeyRequested( int Step );

private:
    explicit CDocumentPage( QWidget* Parent );
    void attach( hc::document::DocumentTab* Document );
    hc::document::DocumentTab* document_ = nullptr;
};
