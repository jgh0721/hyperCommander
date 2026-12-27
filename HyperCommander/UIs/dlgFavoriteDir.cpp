#include "stdafx.h"
#include "dlgFavoriteDir.hpp"
#include "UniqueLibs/gitDisplay.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/remote/favorite.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include <fmwidgets/LabelTone.h>
#include <fmwidgets/Tag.h>
#include "UniqueLibs/qtMessageDialog.hpp"

#include "cmnHCUtils.hpp"
#include "solFavoriteDirMgr.hpp"

#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/WindowChrome.h>
#include <fmwidgets/SettingsWidgets.h>
#include <QDir>
#include <QFileDialog>
#include <QStyledItemDelegate>

namespace RemotePanel = hc::remote::panel;

namespace {
QJsonObject FavoriteProfiles()
{
    return hc::settings::AppSettings().Read(hc::settings::Section::Connections).toObject();
}
// Two-line favorite row: number · folder icon · name, then the command target path in the fixed-width font.
// The item text stays the plain name (the slots look items up by it); the path comes from Qt::UserRole.
class FavoriteItemDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override {
        Q_UNUSED(Index);
        const int PathHeight = QFontMetrics(fm::style::monoFontDelta(1)).height();
        return QSize(0, qMax(56, Option.fontMetrics.height() + PathHeight + 12));
    }
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override {
        QStyleOptionViewItem Base = Option; initStyleOption(&Base, Index); Base.text.clear(); Base.icon = {};
        Option.widget->style()->drawControl(QStyle::CE_ItemViewItem, &Base, Painter, Option.widget);
        const auto& Colors = fm::style::themeColorsFor(Option.widget);
        using fm::style::Token;
        const bool Selected = Option.state & QStyle::State_Selected;
        const bool Active = Selected && Option.widget->isActiveWindow();
        const bool OnFill = Active && !Colors.isPaperFluent() && Colors.fillsSelection();
        const auto Mono = fm::style::monoFontDelta(1);
        const int PathHeight = qMax(18, QFontMetrics(Mono).height());
        const int Line = Option.fontMetrics.height();
        const int Top = Option.rect.top() + (Option.rect.height() - Line - PathHeight) / 2;
        const auto Number = QString::number(Index.row() + 1);
        const int NumberWidth = Option.fontMetrics.horizontalAdvance(QString::number(Index.model()->rowCount()));
        const QRect R = Option.rect.adjusted(40, 0, -16, 0);
        Painter->save();
        if (Active && Colors.isPaperFluent()) {
            Painter->fillRect(Option.rect, Colors[Token::AccentSoft]);
            if (Option.widget->hasFocus()) {
                Painter->setPen(QPen(Colors[Token::Accent], 2));
                Painter->setBrush(Qt::NoBrush);
                Painter->drawRect(QRectF(Option.rect).adjusted(1, 1, -1, -1));
            }
        }
        Painter->setPen(OnFill ? Colors[Token::OnAccent] : Colors[Token::Fg2]);
        const auto Grip = static_cast<const fm::ui::ReorderListWidget*>(Option.widget)->HandleRect(Index.row());
        for (int Offset : {-4, 0, 4}) Painter->drawLine(Grip.left() + 18, Grip.center().y() + Offset, Grip.left() + 29, Grip.center().y() + Offset);
        Painter->drawText(QRect(R.left(), R.top(), NumberWidth, R.height()), Qt::AlignLeft | Qt::AlignVCenter, Number);
        const auto Path = Index.data(Qt::UserRole).toString();
        const auto Profiles = FavoriteProfiles();
        const bool Remote = RemotePanel::IsRemote(Path);
        const auto Id = Remote ? Path.section('/', 2, 2) : QString{};
        const bool Missing = RemotePanel::FavoriteMissing(Path, Profiles);
        const bool Network = Path.startsWith(QStringLiteral("\\\\")) || Path.startsWith(QStringLiteral("//"));
        const int IconLeft = R.left() + NumberWidth + 8;
        fm::style::paintGlyph(Painter, RemotePanel::IsPeer(Path) ? fm::style::Glyph::Computer : Remote ? fm::style::Glyph::Server : Network ? fm::style::Glyph::Drive : fm::style::Glyph::Folder, QRectF(IconLeft, R.top() + (R.height() - 16) / 2.0, 16, 16),
            OnFill ? Colors[Token::OnAccent] : Remote ? Colors[Token::Fg] : Network ? Colors[Token::KExe] : Colors[Token::Folder]);
        const int Left = IconLeft + 24;
        Painter->setPen(OnFill ? Colors[Token::OnAccent] : Colors[Missing ? Token::Fg3 : Token::Fg]);
        const auto Caption = Option.fontMetrics.elidedText(Index.data().toString(), Qt::ElideRight, R.right() - Left - (Remote ? 20 : 0));
        Painter->drawText(QRect(Left, Top, R.right() - Left, Line), Qt::AlignLeft | Qt::AlignVCenter, Caption);
        if (Remote && !Missing) {
            const auto Status = RemotePanel::Sessions::Shared().Status(Id);
            RemotePanel::StatusIcon(const_cast<QWidget*>(Option.widget), Status).paint(
                Painter, Left + Option.fontMetrics.horizontalAdvance(Caption) + 4, Top + (Line - 16) / 2, 16, 16);
        }
        Painter->setFont(Mono);
        Painter->setPen(OnFill ? Colors[Token::OnAccent] : Colors[Token::Fg2]);
        Painter->drawText(QRect(Left, Top + Line, R.right() - Left, PathHeight), Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(Mono).elidedText(Missing ? tr("삭제된 연결") : RemotePanel::FavoriteLabel(Path, Profiles), Qt::ElideMiddle, R.right() - Left));
        Painter->restore();
    }
};
}

DECLARE_CMNLIBSV2_NAMESPACE

QFavoriteDirConfigure::QFavoriteDirConfigure( QWidget* Parent, Qt::WindowFlags Flags )
    : nsHC::QBaseUI( Parent, Flags )
{
    ui.setupUi( this );

    const auto Favorites = TyStFavoriteDirMgr::GetInstance();
    for( qsizetype Index = 0; Index < Favorites->GetCount(); ++Index )
        items_.append( Favorites->GetItem( Index ) );
    drivesOn_ = Favorites->GetDrivesOn();
    shellPathsOn_ = Favorites->GetShellPathsOn();
    connectionsOn_ = Favorites->GetConnectionsOn();
    // Populate controls without invoking persistence through toggled signals.
    const QSignalBlocker None( ui.rdoDrivesOnNone ), Top( ui.rdoDrivesOnTop ), Bottom( ui.rdoDrivesOnBottom );
    ui.rdoDrivesOnNone->setChecked( drivesOn_ == CFavoriteDirMgr::DRIVES_ON_NONE );
    ui.rdoDrivesOnTop->setChecked( drivesOn_ == CFavoriteDirMgr::DRIVES_ON_TOP );
    ui.rdoDrivesOnBottom->setChecked( drivesOn_ == CFavoriteDirMgr::DRIVES_ON_BOTTOM );
    connect( ui.edtCommand, &QLineEdit::textEdited, this, [this] { on_edtCommand_editingFinished(); } );
    connect( ui.edtPath, &QLineEdit::textEdited, this, [this] { on_edtPath_editingFinished(); ui.lstDir->viewport()->update(); } );
    arrangeLayout();
    refresh();
    connect(ui.lstDir->model(), &QAbstractItemModel::rowsMoved, this, [this](const QModelIndex&, int First, int Last, const QModelIndex&, int Destination) {
        Q_UNUSED(Last);
        items_.move(First, Destination > First ? Destination - 1 : Destination);
        refreshItem(ui.lstDir->currentItem() ? ui.lstDir->currentItem()->text() : QString{});
        ui.lstDir->viewport()->update();
    });
}

void QFavoriteDirConfigure::arrangeLayout()
{
    // 32 px title bar + close, like every other dialog (the old frame had its own literal X).
    setWindowTitle( tr( "폴더 즐겨찾기" ) );
    ui.frmTitleBar->hide();
    auto* Outer = qobject_cast<QVBoxLayout*>( layout() );
    Outer->insertWidget( 0, new fm::ui::WindowChrome( this, this, { false, false } ) );
    auto* Body = new QWidget( this ); auto* Columns = new QHBoxLayout( Body ); Columns->setContentsMargins( 16, 16, 16, 16 ); Columns->setSpacing( 12 );
    Outer->insertWidget( 1, Body, 1 );

    // Left: items card with compact actions in its header band.
    auto* Items = new fm::ui::Card( tr( "항목" ), Body );
    ui.lstDir->setToolTip( tr( "☰ 끌어서 순서 변경 · Alt+↑↓" ) );
    auto* ItemRows = new QVBoxLayout( Items ); ItemRows->setContentsMargins( 0, 0, 0, 0 );
    ui.lstDir->setFrameShape( QFrame::NoFrame ); ui.lstDir->setItemDelegate( new FavoriteItemDelegate( ui.lstDir ) ); ItemRows->addWidget( ui.lstDir );
    auto* Actions = new QWidget( Items ); auto* ActionRow = new QHBoxLayout( Actions ); ActionRow->setContentsMargins( 0, 0, 6, 0 ); ActionRow->setSpacing( 4 );
    ui.btnAdd->setText( tr( "추가(&A)" ) ); ui.btnRemove->setText( tr( "삭제(&D)" ) );
    moveUp_ = new QPushButton( QStringLiteral( "↑" ), Actions ); moveUp_->setObjectName( "hc.favorites.moveUp" ); moveUp_->setToolTip( tr( "위로 이동" ) ); moveUp_->setAccessibleName( tr( "위로 이동" ) );
    moveDown_ = new QPushButton( QStringLiteral( "↓" ), Actions ); moveDown_->setObjectName( "hc.favorites.moveDown" ); moveDown_->setToolTip( tr( "아래로 이동" ) ); moveDown_->setAccessibleName( tr( "아래로 이동" ) );
    for( auto* Button : { ui.btnAdd, ui.btnRemove, moveUp_, moveDown_ } ) {
        Button->setParent( Actions );
        fm::style::setSmall( Button );
        Button->setFont( fm::style::pixelFont( font(), 12 ) );
        const auto Text = Button->fontMetrics().size( Qt::TextShowMnemonic, Button->text() );
        Button->setFixedSize( Text.width() + 18, qMax( 24, Text.height() + 6 ) );
        Button->setAutoDefault( false );
        ActionRow->addWidget( Button );
    }
    Items->setFixedWidth( qMax( 300, Actions->sizeHint().width() + fontMetrics().horizontalAdvance( Items->title() ) + 40 ) );
    Items->setHeaderWidget( Actions );
    connect( moveUp_, &QPushButton::clicked, this, [this] { moveCurrent( -1 ); } );
    connect( moveDown_, &QPushButton::clicked, this, [this] { moveCurrent( 1 ); } );
    Columns->addWidget( Items );

    // Right: the selected item and the drive list position.
    auto* Side = new QVBoxLayout; Side->setSpacing( 12 ); Columns->addLayout( Side, 1 );
    auto* Selected = new fm::ui::Card( tr( "선택한 항목" ), Body ); Side->addWidget( Selected );
    auto* Grid = new QGridLayout( Selected ); Grid->setContentsMargins( 16, 16, 16, 16 ); Grid->setSpacing( 8 );
    Grid->setColumnMinimumWidth( 0, 72 );
    Grid->setColumnMinimumWidth( 2, 104 );
    nameView_ = new QLineEdit( Selected ); nameView_->setObjectName( "hc.favorites.name" ); nameView_->setReadOnly( true ); nameView_->setAccessibleName( tr( "이름" ) );
    auto* NameLabel = new QLabel( tr( "이름" ), Selected ); NameLabel->setBuddy( nameView_ );
    Grid->addWidget( NameLabel, 0, 0 ); Grid->addWidget( nameView_, 0, 1 ); Grid->addWidget( ui.btnRename, 0, 2 );
    auto* CommandLabel = new QLabel( tr( "명령어(&C)" ), Selected ); CommandLabel->setBuddy( ui.edtCommand );
    ui.btnSelectCMD->setText( tr( "선택…" ) ); ui.btnSelectCMD->setMinimumSize( 0, 0 ); ui.btnSelectCMD->setMaximumSize( QWIDGETSIZE_MAX, QWIDGETSIZE_MAX );
    ui.btnSelectCMD->setToolTip( tr( "폴더를 골라 'cd 경로' 명령을 넣습니다." ) );
    Grid->addWidget( CommandLabel, 1, 0 ); Grid->addWidget( ui.edtCommand, 1, 1 ); Grid->addWidget( ui.btnSelectCMD, 1, 2 );
    auto* PathLabel = new QLabel( tr( "대상 경로" ), Selected ); PathLabel->setBuddy( ui.edtPath );
    browse_ = new QPushButton( tr( "찾아보기" ), Selected ); browse_->setObjectName( "hc.favorites.browse" ); browse_->setAutoDefault( false );
    Grid->addWidget( PathLabel, 2, 0 ); Grid->addWidget( ui.edtPath, 2, 1 ); Grid->addWidget( browse_, 2, 2 );
    hc::theme::BindCodeFont(ui.edtCommand); hc::theme::BindCodeFont(ui.edtPath);
    auto* Hint = new QLabel(tr("명령어는 ‘cd 경로’처럼 씁니다. 서버의 폴더는 ‘연결 이름:/경로’로 씁니다."), Selected);
    Hint->setWordWrap(true);
    Grid->addWidget(Hint, 3, 0, 1, 3);
    Grid->setColumnStretch(1, 1);
    // 위치를 고르는 동안에는 연결하지 않는다. 서버의 시작 폴더 또는 기존 경로를 편집할 수 있다.
    const auto Picker = [this](QPushButton* Button, bool Command) {
        auto* Menu = new QMenu(Button);
        Button->setMenu(Menu);
        connect(Menu->addAction(tr("이 PC의 폴더")), &QAction::triggered, this, [this, Command] {
            const auto Previous = items_.value(ui.lstDir->currentRow()).Path;
            const auto Folder = QFileDialog::getExistingDirectory(this, tr("이동할 폴더"),
                (RemotePanel::IsRemote(Previous) || Previous.startsWith("git://")) ? QString{} : Previous);
            if (Folder.isEmpty()) return;
            const auto Path = QDir::toNativeSeparators(Folder);
            if (Command) ui.edtCommand->setText(QStringLiteral("cd \"%1\"").arg(Path));
            else ui.edtPath->setText(Path);
            on_edtCommand_editingFinished();
            ui.lstDir->viewport()->update();
        });
        auto* Servers = Menu->addMenu(tr("서버의 폴더"));
        const auto Profiles = FavoriteProfiles();
        for (const auto& Value : Profiles["items"].toArray()) {
            const auto Server = Value.toObject();
            if (Server["type"] != "sftp") continue;
            RemotePanel::ConnectionAction(Servers, Server, [this, Server, Profiles](QString Location) {
                const int Row = ui.lstDir->currentRow();
                if (Row < 0 || Row >= items_.size()) return;
                auto& Item = items_[Row];
                if (Item.Path.startsWith("sftp://"))
                    Location = "sftp://" + Server["id"].toString() + "/" + Item.Path.section('/', 3);
                const auto At = RemotePanel::ParsePath(Location, RemotePanel::Charset(Server));
                if (!At) return;
                Item.Path = RemotePanel::Path(*At);
                Item.Command = "cd " + Item.Path;
                ui.lstDir->currentItem()->setData(Qt::UserRole, Item.Path);
                refreshItem(Item.Name);
                ui.edtPath->setFocus();
                ui.edtPath->setCursorPosition(ui.edtPath->text().size());
            });
        }
        Servers->setEnabled(!Servers->isEmpty());
        if (Servers->isEmpty()) Servers->menuAction()->setToolTip(tr("연결 관리에서 서버를 먼저 등록하세요."));
    };
    Picker(ui.btnSelectCMD, true);
    Picker(browse_, false);
    for (auto* Button : {ui.btnRename, ui.btnSelectCMD, browse_})
        Button->setMinimumHeight(qMax(32, Button->fontMetrics().height() + 8));

    auto* Drives = new fm::ui::Card( tr( "드라이브 목록" ), Body ); Side->addWidget( Drives );
    auto* DriveRows = new QVBoxLayout( Drives ); DriveRows->setContentsMargins( 16, 16, 16, 16 ); DriveRows->setSpacing( 8 );
    auto* DriveLine = new QHBoxLayout; DriveLine->addWidget( new QLabel( tr( "팝업 위치" ), Drives ) );
    for( auto* Choice : { ui.rdoDrivesOnNone, ui.rdoDrivesOnTop, ui.rdoDrivesOnBottom } ) { Choice->setParent( Drives ); DriveLine->addWidget( Choice ); }
    DriveRows->addLayout( DriveLine );
    auto* DriveHint = new QLabel( tr( "드라이브는 하위 메뉴로 접히며, 항목 번호 키 1~9는 즐겨찾기 순서를 따릅니다." ), Drives ); DriveHint->setWordWrap( true ); DriveRows->addWidget( DriveHint );
    auto* Shell = new fm::ui::Card(tr("셸 경로 목록"), Body); Side->addWidget(Shell);
    auto* ShellRows = new QVBoxLayout(Shell); ShellRows->setContentsMargins(16, 16, 16, 16); ShellRows->setSpacing(8);
    auto* Positions = new QHBoxLayout; ShellRows->addLayout(Positions);
    Positions->addWidget(new QLabel(tr("팝업 위치"), Shell));
    const QStringList Labels{tr("표시 안함"), tr("상단에 표시"), tr("하단에 표시")};
    for (int Index = 0; Index < Labels.size(); ++Index) {
        auto* Radio = new QRadioButton(Labels[Index], Shell);
        Radio->setObjectName(QStringLiteral("hc.favorites.shellPosition%1").arg(Index));
        Radio->setChecked(int(shellPathsOn_) == Index); Positions->addWidget(Radio);
        connect(Radio, &QRadioButton::toggled, this, [this, Index](bool Checked) {
            if (Checked) shellPathsOn_ = static_cast<CFavoriteDirMgr::TyEnDrivesOn>(Index);
        });
    }
    auto* Combo = new fm::ui::CheckListCombo(Shell); shellPaths_ = Combo;
    Combo->setObjectName("hc.favorites.shellPaths"); Combo->setAccessibleName(tr("Ctrl+G에 표시할 셸 경로"));
    const auto Enabled = TyStFavoriteDirMgr::GetInstance()->GetShellPaths();
    const auto Choices = CFavoriteDirMgr::ShellPathChoices();
    QStringList Names;
    for (const auto& Choice : Choices) Names.append(Choice.Name);
    Combo->setCheckItems(Names);
    int Mask = 0;
    for (int Row = 0; Row < Choices.size(); ++Row) {
        Combo->setItemData(Row, Choices[Row].Id);
        if (Enabled.contains(Choices[Row].Id)) Mask |= 1 << Row;
    }
    Combo->setCheckedMask(Mask); ShellRows->addWidget(Combo);
    Combo->setToolTip(Combo->summaryText());
    connect(Combo, &fm::ui::CheckListCombo::checkedMaskChanged, Combo, [Combo] { Combo->setToolTip(Combo->summaryText()); });
    auto* ShellHint = new QLabel(tr("여러 경로를 선택할 수 있습니다. 같은 위치에서는 드라이브 다음에 표시하며, 이동할 때 최신 경로를 확인합니다."), Shell);
    ShellHint->setWordWrap(true); ShellRows->addWidget(ShellHint);
    auto* Servers = new fm::ui::Card(tr("연결 목록"), Body);
    auto* Badge = new fm::ui::Tag(tr("새"), fm::ui::Tag::Info, Servers);
    Badge->setCompact(true);
    Servers->setTitleWidget(Badge);
    Side->addWidget(Servers);
    auto* Rows = new QVBoxLayout(Servers);
    Rows->setContentsMargins(16, 16, 16, 16);
    Rows->setSpacing(8);
    auto* ChoicesRow = new QHBoxLayout;
    Rows->addLayout(ChoicesRow);
    ChoicesRow->addWidget(new QLabel(tr("팝업 위치"), Servers));
    for (int Index = 0; Index < Labels.size(); ++Index) {
        auto* Radio = new QRadioButton(Labels[Index], Servers);
        Radio->setObjectName(QStringLiteral("hc.favorites.connectionsPosition%1").arg(Index));
        Radio->setChecked(int(connectionsOn_) == Index);
        ChoicesRow->addWidget(Radio);
        connect(Radio, &QRadioButton::toggled, this, [this, Index](bool Checked) {
            if (Checked) connectionsOn_ = static_cast<CFavoriteDirMgr::TyEnDrivesOn>(Index);
        });
    }
    auto* Description = fm::ui::labelTone(new QLabel(tr("연결 관리에 등록한 서버를 하위 메뉴로 표시합니다. 같은 위치에서는 셸 경로 다음에 표시합니다. 등록한 서버가 없으면 메뉴에 나오지 않습니다."), Servers), fm::style::Token::Fg3, true);
    Description->setWordWrap(true);
    Rows->addWidget(Description);
    for (auto* Info : {Hint, DriveHint, ShellHint})
        fm::ui::labelTone(Info, fm::style::Token::Fg3, true);
    for (auto* Text : {NameLabel, CommandLabel, PathLabel})
        fm::ui::labelTone(Text, fm::style::Token::Fg2);
    for (auto* Row : {DriveLine, Positions, ChoicesRow}) {
        fm::ui::labelTone(static_cast<QLabel*>(Row->itemAt(0)->widget()), fm::style::Token::Fg2);
        for (int Index = 1; Index < Row->count(); ++Index) {
            auto* Radio = Row->itemAt(Index)->widget();
            Radio->setFixedHeight(qMax(20, Radio->fontMetrics().height()));
        }
        Row->setSpacing(16);
        Row->addStretch();
    }
    Side->addStretch();

    // Footer: count status at the left, OK (primary) · Cancel at the right.
    auto* Footer = new QFrame( this ); Footer->setFrameShape( QFrame::StyledPanel ); fm::style::setFooter( Footer );
    // 종이색 바닥 줄 64(Carbon 시안 .df — 단추 32 + 위아래 15 + 틀 1 px), 다른 디자인은 예전 여백
    const bool PaperFooter = fm::style::themeColorsFor( this ).isPaperFluent();
    auto* FooterRow = new QHBoxLayout( Footer ); FooterRow->setContentsMargins( PaperFooter ? QMargins( 15, 15, 15, 15 ) : QMargins( 16, 10, 16, 10 ) ); FooterRow->setSpacing( 8 );
    status_ = new QLabel( Footer ); status_->setObjectName( "hc.favorites.status" ); FooterRow->addWidget( status_, 1 );
    ui.btnOK->setText(tr("확인(&O)"));
    ui.btnCancel->setText(tr("취소(&C)"));
    fm::ui::labelTone(status_, fm::style::Token::Fg2, true);
    for( auto* Button : { ui.btnOK, ui.btnCancel } ) { Button->setParent( Footer ); FooterRow->addWidget( Button ); }
    fm::style::setButtonRole( ui.btnOK, fm::style::ButtonRole::Primary ); ui.btnOK->setDefault( true );
    Outer->insertWidget( 2, Footer );
    ui.frmContent->hide(); ui.frmFooter->hide();
    const int Width = qMax(800, minimumSizeHint().width());
    resize(Width, qMax(818, heightForWidth(Width)));
}

void QFavoriteDirConfigure::moveCurrent( int Offset )
{
    const int Row = ui.lstDir->currentRow(), Target = Row + Offset;
    if( Row < 0 || Target < 0 || Target >= items_.size() ) return;
    on_edtCommand_editingFinished();
    ui.lstDir->MoveRow(Row, Target);
}

void QFavoriteDirConfigure::on_btnClose_clicked( bool checked )
{
    on_btnCancel_clicked( checked );
}

void QFavoriteDirConfigure::on_lstDir_currentItemChanged( QListWidgetItem* Current, QListWidgetItem* Previous )
{
    UNREFERENCED_PARAMETER( Current );
    UNREFERENCED_PARAMETER( Previous );

    const auto Name = Current ? Current->text() : QString{};
    refreshItem( Name );
}

QString QFavoriteDirConfigure::promptName( const QString& Initial, int ExcludedRow )
{
    QString Candidate = Initial;
    for( ;; )
    {
        bool Accepted = false;
        Candidate = hc::ui::InputDialog::getText( this, tr( "즐겨찾기 이름" ), tr( "항목의 이름을 지정해 주세요:" ),
            QLineEdit::Normal, Candidate, &Accepted ).trimmed();
        if( !Accepted ) return {};
        bool Valid = !Candidate.isEmpty() && !Candidate.contains( QRegularExpression( "[\\r\\n\\x{2028}\\x{2029}]" ) );
        for( qsizetype Index = 0; Index < items_.size(); ++Index )
            if( Index != ExcludedRow && items_[ Index ].Name.compare( Candidate, Qt::CaseInsensitive ) == 0 ) Valid = false;
        if( Valid ) return Candidate;
        ::ShowMSGBox( this, QMessageBox::Information, tr( "빈 이름, 여러 줄 이름 또는 이미 있는 이름은 사용할 수 없습니다." ) );
    }
}

void QFavoriteDirConfigure::on_btnAdd_clicked( bool checked )
{
    const auto Name = promptName( tr( "새 항목" ) );
    if( Name.isEmpty() ) return;
    items_.append( { Name, "", "" } );
    ui.lstDir->addItem( Name );
    ui.lstDir->setCurrentRow( ui.lstDir->count() - 1 );
    if( status_ ) status_->setText( tr( "항목 %1개 · 확인으로 저장 · 취소로 이전 내용 유지" ).arg( items_.size() ) );
}

void QFavoriteDirConfigure::on_btnRemove_clicked( bool checked )
{
    const auto Current = ui.lstDir->currentItem();
    if( Current == nullptr )
        return;

    items_.removeAt( ui.lstDir->row( Current ) );

    refresh();
    refreshItem( "" );
}

void QFavoriteDirConfigure::on_btnRename_clicked( bool checked )
{
    const auto Current = ui.lstDir->currentItem();
    if( Current == nullptr ) return;
    on_edtCommand_editingFinished();
    const auto Name = promptName( Current->text(), ui.lstDir->currentRow() );
    if( Name.isEmpty() ) return;
    items_[ ui.lstDir->currentRow() ].Name = Name;
    Current->setText( Name );
    if( nameView_ ) nameView_->setText( Name );
}

void QFavoriteDirConfigure::on_edtCommand_editingFinished()
{
    CFavoriteDirMgr::TyFavoriteDir Item;

    const auto Current = ui.lstDir->currentItem();
    if( Current == nullptr ) return;

    Item.Name       = Current->text();
    const auto Profiles = FavoriteProfiles();
    const auto Original = items_.value(ui.lstDir->currentRow());
    const auto Resolve = [&](const QString& Text, const QString& Before) {
        if (hc::git::IsGit(Before) && Text == hc::ui::GitDisplay(Before)) return Before;
        if (hc::git::IsGit(Text)) return Text;
        return RemotePanel::FavoritePath(Text, Before, Profiles);
    };
    Item.Path = Resolve(ui.edtPath->text(), Original.Path);
    Item.Command = ui.edtCommand->text();
    if (Item.Command.startsWith("cd ", Qt::CaseInsensitive)) {
        const auto Previous = Original.Command.mid(3);
        auto Target = Resolve(Item.Command.mid(3), Previous);
        if (Previous == Original.Path && (RemotePanel::IsRemote(Target) || RemotePanel::IsRemote(Item.Path) || hc::git::IsGit(Target) || hc::git::IsGit(Item.Path))) {
            if (Item.Path == Original.Path && Target != Previous) {
                Item.Path = Target;
                ui.edtPath->setText(hc::git::IsGit(Item.Path) ? hc::ui::GitDisplay(Item.Path) : RemotePanel::FavoriteLabel(Item.Path, Profiles));
            } else if (Item.Path != Original.Path && Target == Previous) {
                Target = Item.Path;
                ui.edtCommand->setText("cd " + (hc::git::IsGit(Target) ? hc::ui::GitDisplay(Target) : RemotePanel::FavoriteLabel(Target, Profiles)));
            }
        }
        Item.Command = Item.Command.left(3) + Target;
    }

    items_[ ui.lstDir->currentRow() ] = Item;
    Current->setData( Qt::UserRole, Item.Path );
}

void QFavoriteDirConfigure::on_edtPath_editingFinished()
{
    on_edtCommand_editingFinished();
}

void QFavoriteDirConfigure::on_btnOK_clicked( bool checked )
{
    on_edtCommand_editingFinished();

    // 표시 이름이 겹치는 경우에는 시작 폴더 메뉴에서 고른 연결 ID만 저장한다.
    const auto Profiles = FavoriteProfiles();
    for (int Row = 0; Row < items_.size(); ++Row) {
        const auto& Item = items_[Row];
        const auto Arg = Item.Command.startsWith("cd ", Qt::CaseInsensitive) ? Item.Command.mid(3) : QString{};
        for (const auto& Path : {Item.Path, Arg}) {
            if (RemotePanel::Aliases(Path, Profiles).size() > 1 ||
                (RemotePanel::IsRemote(Path) && !RemotePanel::ParsePath(Path))) {
                ui.lstDir->setCurrentRow(Row);
                hc::ui::MessageDialog::warning(this, tr("폴더 즐겨찾기"),
                    tr("서버 경로를 확인하세요. 같은 이름의 연결이 있으면 서버의 폴더 메뉴에서 연결을 선택하세요."));
                return;
            }
        }
    }
    QStringList ShellPaths;
    for (int Row = 0; Row < shellPaths_->count(); ++Row)
        if (shellPaths_->itemData(Row, Qt::CheckStateRole).toInt() == Qt::Checked)
            ShellPaths.append(shellPaths_->itemData(Row).toString());
    if( !TyStFavoriteDirMgr::GetInstance()->ApplyConfiguration( items_, drivesOn_, shellPathsOn_, ShellPaths, connectionsOn_ ) )
    {
        ::ShowMSGBox( this, QMessageBox::Warning, tr( "즐겨찾기를 저장하지 못했습니다. 설정 파일의 쓰기 권한을 확인한 뒤 다시 시도하세요." ) );
        return;
    }
    done( Accepted );
}

void QFavoriteDirConfigure::on_btnCancel_clicked( bool checked )
{
    done( Rejected );
}

void QFavoriteDirConfigure::on_rdoDrivesOnNone_toggled( bool checked )
{

    if( checked ) drivesOn_ = CFavoriteDirMgr::DRIVES_ON_NONE;
}

void QFavoriteDirConfigure::on_rdoDrivesOnTop_toggled( bool checked )
{

    if( checked ) drivesOn_ = CFavoriteDirMgr::DRIVES_ON_TOP;
}

void QFavoriteDirConfigure::on_rdoDrivesOnBottom_toggled( bool checked )
{

    if( checked ) drivesOn_ = CFavoriteDirMgr::DRIVES_ON_BOTTOM;
}

void QFavoriteDirConfigure::refresh()
{

    QSignalBlocker Blocker( ui.lstDir );
    ui.lstDir->clear();

    for( const auto& Item : items_ )
    {
        auto* Row = new QListWidgetItem( Item.Name, ui.lstDir );
        Row->setData( Qt::UserRole, Item.Path ); Row->setToolTip(hc::git::IsGit(Item.Path) ? hc::ui::GitDisplay(Item.Path) : RemotePanel::FavoriteLabel(Item.Path, FavoriteProfiles()));
    }
    if( status_ ) status_->setText( tr( "항목 %1개 · 확인으로 저장 · 취소로 이전 내용 유지" ).arg( items_.size() ) );

    ui.lstDir->setCurrentItem( nullptr );
    refreshItem( {} );
}

void QFavoriteDirConfigure::refreshItem( const QString& Name )
{
    const bool HasItem = !Name.isEmpty();
    ui.edtCommand->setEnabled( HasItem );
    ui.edtPath->setEnabled( HasItem );
    ui.btnSelectCMD->setEnabled( HasItem );
    ui.btnRemove->setEnabled( HasItem );
    ui.btnRename->setEnabled( HasItem );
    if( browse_ ) browse_->setEnabled( HasItem );
    const int Row = ui.lstDir->currentRow();
    if( moveUp_ ) moveUp_->setEnabled( HasItem && Row > 0 );
    if( moveDown_ ) moveDown_->setEnabled( HasItem && Row >= 0 && Row + 1 < items_.size() );
    if( nameView_ ) nameView_->setText( Name );

    ui.edtCommand->setText( "" );
    ui.edtPath->setText( "" );

    if( Name.isEmpty() == true )
        return;

    const auto Item = items_.value( ui.lstDir->currentRow() );

    const auto Profiles = FavoriteProfiles();
    ui.edtCommand->setText(Item.Command.startsWith("cd git://", Qt::CaseInsensitive)
        ? "cd " + hc::ui::GitDisplay(Item.Command.mid(3)) : RemotePanel::FavoriteCommand(Item.Command, Profiles));
    ui.edtPath->setText(hc::git::IsGit(Item.Path) ? hc::ui::GitDisplay(Item.Path) : RemotePanel::FavoriteLabel(Item.Path, Profiles));
}
