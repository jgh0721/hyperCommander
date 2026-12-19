#include "stdafx.h"
#include "dlgExternalConfigure.hpp"
#include <QDir>

#include "UIs/dlgExternalConfigure_Item.hpp"

#include "UniqueLibs/externalEditorMgr.hpp"
#include "UniqueLibs/qtDialogFrame.hpp"

CExternalConfigure::CExternalConfigure( QWidget* parent /* = nullptr*/, Qt::WindowFlags f /* = Qt::Dialog*/ )
    : QDialog( parent, f )
{
    ui.setupUi( this );
    // The native caption already closes the window; the legacy title frame under it doubled the title bar.
    ui.frmTitleBar->hide();
    auto* Footer = hc::ui::ApplyDialogFrame( this, { tr( "편집기 환경설정" ), tr( "F4로 여는 외부 편집기와 연결할 확장자를 관리합니다. 변경은 바로 저장됩니다." ), fm::ui::glyph::Rename } );
    ui.frame->setFrameShape( QFrame::NoFrame );
    ui.btnClose->setText( tr( "닫기" ) ); ui.btnClose->setMinimumSize( 0, 0 ); ui.btnClose->setMaximumSize( QWIDGETSIZE_MAX, QWIDGETSIZE_MAX );
    hc::ui::MoveToFooter( Footer, ui.btnClose, true ); ui.btnClose->setDefault( true );

    ui.tblEditor->horizontalHeaderItem( 0 )->setSizeHint( QSize( 32, 32 ) );
    // 창은 .ui 높이 0 으로 만들어 최소 크기로 뜬다. 골격(머리 · 바닥 64)이 커진 뒤 목록이 머리글만 남게 줄어
    // 들었으므로 머리글 + 세 줄을 최소로 둔다.
    ui.tblEditor->setMinimumHeight( ui.tblEditor->horizontalHeader()->sizeHint().height() + 3 * ui.tblEditor->verticalHeader()->defaultSectionSize() + 2 * ui.tblEditor->frameWidth() );
    Refresh();
}

void CExternalConfigure::Refresh()
{
    const auto StExternalMgr = TyStExternalEditorMgr::GetInstance();
    const auto VecSettings = StExternalMgr->RetrieveSettings();

    ui.tblEditor->clearContents();
    ui.tblEditor->setRowCount( 0 );

    for( const auto& Item : VecSettings )
    {
        const auto Row = ui.tblEditor->rowCount();
        ui.tblEditor->setRowCount( Row + 1 );
        
        if( Item.Icon.isNull() == false )
            ui.tblEditor->setItem( Row, COL_ICON, new QTableWidgetItem( Item.Icon, "" ));
        else
        {
            QIcon Icon;
            if( Item.IconPath.isEmpty() == false )
            {
                if( Item.IconPath.section( '.', -1 ).compare( "exe", Qt::CaseInsensitive ) == 0 )
                {
                    QFileIconProvider IconProvider;
                    Icon = IconProvider.icon( QFileInfo( Item.IconPath ) );
                }
                else
                {
                    Icon = QIcon( Item.IconPath );
                }

                if( Icon.isNull() == false )
                    ui.tblEditor->setItem( Row, COL_ICON, new QTableWidgetItem( Icon, "" ) );
                else
                    ui.tblEditor->setItem( Row, COL_ICON, {} );
            }
            else
            {
                ui.tblEditor->setItem( Row, COL_ICON, {} );
            }
        }
        ui.tblEditor->setItem( Row, COL_NAME,       new QTableWidgetItem( Item.Name ) );
        ui.tblEditor->setItem( Row, COL_PROGRAM,    new QTableWidgetItem( QDir::toNativeSeparators(Item.FilePath) ) );
        ui.tblEditor->setItem( Row, COL_CMDLINE,    new QTableWidgetItem( Item.CMDLine ) );
        ui.tblEditor->setItem( Row, COL_DETECT,     new QTableWidgetItem( Item.Detect ) );
        ui.tblEditor->setItem( Row, COL_EXTS,       new QTableWidgetItem( Item.VecExtensions.toList().join( '|' ) ) );
        ui.tblEditor->item( Row, COL_NAME )->setData( Qt::UserRole, QVariant::fromValue( Item ) );
    }
}

QSet< int > CExternalConfigure::SelectedRow() const
{
    QSet< int > SelectedRows;
    for( const auto Sel : ui.tblEditor->selectedItems() )
        SelectedRows.insert( Sel->row() );
    return SelectedRows;
}

void CExternalConfigure::on_btnClose_clicked( bool checked )
{
    done( Rejected );
}

void CExternalConfigure::on_btnAdd_clicked( bool checked )
{
    CExternalConfigureItem AddModify;

    if( AddModify.exec() == Accepted )
    {
        const auto StExternalMgr = TyStExternalEditorMgr::GetInstance();
        StExternalMgr->AddItem( AddModify.GetItem() );
        
        QTimer::singleShot( 1, this, &CExternalConfigure::Refresh );
    }
}

void CExternalConfigure::on_btnModify_clicked( bool checked )
{
    QSet< int > SelectedRows = SelectedRow();
    if( SelectedRows.isEmpty() == true )
    {
        return;
    }

    if( SelectedRows.size() > 1 )
    {
        return;
    }

    CExternalConfigureItem Editor;

    // SelectedRows 에는 하나만 있어야 한다. 
    const auto SelectedRow = *SelectedRows.begin();
    Editor.SetItem( ui.tblEditor->item( SelectedRow, COL_NAME )->data( Qt::UserRole ).value< TyExternalEditor >() );

    const auto Result = Editor.exec();

    if( Result == QDialog::Accepted )
    {
        const auto StExternalMgr = TyStExternalEditorMgr::GetInstance();
        StExternalMgr->ModifyItem( SelectedRow, Editor.GetItem() );

        QTimer::singleShot( 1, this, &CExternalConfigure::Refresh );
    }
}

void CExternalConfigure::on_btnRemove_clicked( bool checked )
{
    const auto StExternalMgr = TyStExternalEditorMgr::GetInstance();
    
    QSet< int > SelectedRows = SelectedRow();
    if( SelectedRows.isEmpty() == true )
    {
        return;
    }

    if( SelectedRows.size() > 1 )
    {
        return;
    }

    StExternalMgr->RemoveItem( *SelectedRows.begin() );
    
    QTimer::singleShot( 1, this, &CExternalConfigure::Refresh );
}
