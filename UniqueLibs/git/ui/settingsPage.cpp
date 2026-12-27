#include "stdafx.h"
#include "settingsPage.hpp"

/// 모듈
#include "gitParts.hpp"
#include "trustDialog.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/FlowLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
namespace
{
    using fm::ui::Button;
    using fm::ui::Label;

    // 선택 배경은 카드 안쪽을 모두 채우고, 글만 테두리 한 픽셀을 포함해 양쪽 16씩 띄운다.
    class TrustedRow final : public QStyledItemDelegate
    {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;

        QSize sizeHint( const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
        {
            return { Option.fontMetrics.horizontalAdvance( Index.data().toString() ) + 2 * Inset, 32 };
        }

        void paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
        {
            auto Cell = Option;
            initStyleOption( &Cell, Index );
            const auto Text = std::exchange( Cell.text, {} );
            Cell.widget->style()->drawControl( QStyle::CE_ItemViewItem, &Cell, Painter, Cell.widget );
            const auto Area = Cell.rect.adjusted( Inset, 0, -Inset, 0 );
            Painter->save();
            Painter->setClipRect( Area, Qt::IntersectClip );
            Painter->setFont( Cell.font );
            Cell.widget->style()->drawItemText( Painter, Area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                Cell.palette, Cell.state.testFlag( QStyle::State_Enabled ), Cell.fontMetrics.elidedText( Text, Cell.textElideMode, Area.width() ),
                Cell.state.testFlag( QStyle::State_Selected ) ? QPalette::HighlightedText : QPalette::Text );
            Painter->restore();
        }

    private:
        static constexpr int Inset = 15;
    };

    class TrustedList final : public QTreeWidget
    {
    public:
        TrustedList()
        {
            connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { clipCorners(); } );
        }

    protected:
        void resizeEvent( QResizeEvent* Event ) override
        {
            QTreeWidget::resizeEvent( Event );
            clipCorners();
        }

    private:
        void clipCorners()
        {
            // 첫 줄과 끝 줄의 선택 칠이 카드의 둥근 테두리를 덮지 않도록 한다.
            const auto& Colors = fm::style::themeColorsFor( this );
            if( fm::style::squareCorners( Colors ) ) return clearMask();
            const int Radius = Colors.isPaperFluent() ? 7 : 5;
            QPainterPath Inside;
            Inside.addRoundedRect( QRectF( rect() ), Radius, Radius );
            setMask( QRegion( Inside.toFillPolygon().toPolygon() ) );
        }
    };

    void row( QVBoxLayout* Rows, const QString& Title, QWidget* Control )
    {
        auto* Layout = new QHBoxLayout;
        auto* Caption = new QLabel( Title );
        Caption->setWordWrap( true );
        Caption->setMinimumHeight( 32 );
        Caption->setBuddy( Control );
        Control->setAccessibleName( Title );
        Layout->addWidget( Caption, 1 );
        Layout->addWidget( Control );
        Rows->addLayout( Layout );
    }

    class GitOptions final : public SettingsPage
    {
    public:
        GitOptions( QWidget* Parent, setup::Lookup Find ) : SettingsPage( Parent ), find_( std::move( Find ) )
        {
            setObjectName( "hc.settings.git" );
            auto* Layout = new QVBoxLayout( this );
            // 환경 설정의 SpaceSettingsHeader와 동일하게 단독으로 열 때도 24를 확보한다.
            Layout->setSpacing( 24 );
            auto* Header = new fm::ui::DialogHeader( this );
            Header->setTitle( tr( "Git" ) );
            Header->setSubtitle( tr( "Git 프로그램, 파일 목록의 Git 표시, 커밋 폴더와 신뢰하는 저장소를 설정합니다." ) );
            Layout->addWidget( Header );
            auto* Columns = new fm::ui::CardColumns;
            Layout->addWidget( Columns );
            Layout->addStretch();
            auto Card = [&]( int Index, const QString& Name ) {
                auto* Panel = new fm::ui::Card( Name );
                Columns->addCard( Index, Panel );
                auto* Rows = new QVBoxLayout( Panel );
                Rows->setContentsMargins( 16, 16, 16, 16 );
                Rows->setSpacing( 8 );
                return Rows;
            };

            auto* Runtime = Card( 0, tr( "Git 프로그램" ) );
            mode_ = choice( Runtime, "program", "git.exe", { { tr( "자동으로 찾기" ), "auto" }, { tr( "git.exe 고르기…" ), "path" } } );
            connect( mode_, &QComboBox::activated, this, [this]( int Index ) { choose( Index ); } );
            path_->setElideMode( Qt::ElideMiddle );
            path_->setTextFormat( Qt::PlainText );
            Runtime->addWidget( path_ );
            auto* Status = new QHBoxLayout;
            Status->setSpacing( 8 );
            mark_->setObjectName( "hc.settings.git.mark" );
            mark_->setFixedSize( 16, 16 );
            Status->addWidget( mark_, 0, Qt::AlignVCenter );
            state_->setObjectName( "hc.settings.git.state" );
            Status->addWidget( state_, 1 );
            state_->setWordWrap( true );
            state_->setProperty( "hc.settings.help", false );
            connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { updateMark(); } );
            Runtime->addLayout( Status );
            acquire_ = choice( Runtime, "acquire", tr( "Git이 없을 때" ), { { tr( "확인 후 내려받기" ), "ask" },
                { tr( "묻지 않고 내려받기" ), "auto" }, { tr( "내려받지 않음" ), "never" } } );
            connect( acquire_, &QComboBox::currentIndexChanged, this, [this] { showProgram(); } );
            message_->setWordWrap( true );
            message_->setTextFormat( Qt::PlainText );
            Runtime->addWidget( message_ );
            probeStatus_->setObjectName( "hc.settings.git.probeStatus" );
            probeStatus_->setWordWrap( true );
            probeStatus_->hide();
            Runtime->addWidget( probeStatus_ );
            auto* Buttons = new fm::ui::FlowLayout( 8, 8 );
            Runtime->addLayout( Buttons );
            auto Add = [&]( const QString& Key, const QString& Text, auto Action ) {
                auto* Item = new Button( Text );
                Item->setAutoDefault( false );
                Item->setObjectName( "hc.settings.git." + Key );
                Buttons->addWidget( Item );
                connect( Item, &QPushButton::clicked, this, Action );
                return Item;
            };
            download_ = Add( "download", setup::DownloadText(), [this] {
                installer_.Install( current_.lookup_.program_.Usable() ? QList<Part>{ Part::Lfs } : QList<Part>{ Part::Git, Part::Lfs } );
            } );
            download_->setRole( Button::Primary );
            files_ = Add( "files", tr( "받은 파일로 설치(&F)…" ), [this] { setup::ChooseFiles( this ); } );
            folder_ = Add( "folder", tr( "폴더 열기(&P)" ), [] { QDesktopServices::openUrl( QUrl::fromLocalFile( RuntimeFolder() ) ); } );
            remove_ = Add( "remove", tr( "지우기(&X)…" ), [this] { remove(); } );
            stop_ = Add( "stop", tr( "중지(&S)" ), [this] { installer_.Cancel(); } );
            connect( &installer_, &RuntimeInstaller::sigChanged, this, [this] {
                if( !isVisible() ) return;
                if( setup::Busy() ) showProgram();
                else refresh();
            } );

            auto* List = Card( 0, tr( "파일 목록" ) );
            toggle( List, "branchButton", tr( "경로 줄에 브랜치 표시" ) );
            choice( List, "networkDrives", tr( "네트워크 · 이동식 드라이브" ), { { tr( "누를 때만 읽기" ), "click" },
                { tr( "자동으로 읽기" ), "auto" }, { tr( "읽지 않음" ), "never" } } );

            auto* Commit = Card( 1, tr( "커밋 폴더" ) );
            choice( Commit, "openIn", tr( "여는 위치" ), { { tr( "반대편 패널" ), "opposite" }, { tr( "이 패널의 새 탭" ), "tab" } } );
            toggle( Commit, "lastChange", tr( "‘마지막 변경’ 날짜 표시" ) );
            Commit->addWidget( new Label( tr( "이력이 긴 저장소에서는 날짜가 나중에 채워집니다." ), Label::Help ) );
            choice( Commit, "extractDate", tr( "꺼낸 파일의 날짜" ), { { tr( "마지막으로 바꾼 커밋" ), "last" },
                { tr( "지금 연 커밋" ), "commit" }, { tr( "꺼낸 시각" ), "now" } } );
            choice( Commit, "extractContent", tr( "꺼낼 내용" ), { { tr( "커밋에 저장된 그대로" ), "raw" },
                { tr( "작업 폴더에 꺼낼 때처럼" ), "filtered" } } );

            auto* Trust = Card( 1, tr( "신뢰하는 저장소" ) );
            trusted_->setObjectName( "hc.settings.git.trusted" );
            trusted_->setAccessibleName( tr( "신뢰하는 저장소" ) );
            trusted_->setColumnCount( 2 );
            trusted_->setRootIsDecorated( false );
            trusted_->setHeaderHidden( true );
            trusted_->header()->setStretchLastSection( false );
            trusted_->header()->setSectionResizeMode( 0, QHeaderView::Stretch );
            trusted_->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents );
            trusted_->setTextElideMode( Qt::ElideMiddle );
            trusted_->setItemDelegate( new TrustedRow( trusted_ ) );
            auto* Frame = new fm::ui::Card;
            auto* Inset = new QVBoxLayout( Frame );
            Inset->setContentsMargins( 0, 0, 0, 0 );
            trusted_->setFrameShape( QFrame::NoFrame );
            trusted_->setFixedHeight( 64 );
            Inset->addWidget( trusted_ );
            Trust->addWidget( Frame );
            auto* Actions = new QHBoxLayout;
            trustStatus_->setObjectName( "hc.settings.git.trustStatus" );
            trustStatus_->setWordWrap( true );
            Trust->addWidget( trustStatus_ );
            addFolder_ = new Button( tr( "추가(&D)…" ) );
            addFolder_->setAutoDefault( false );
            addFolder_->setObjectName( "hc.settings.git.add" );
            addFolder_->setEnabled( false );
            Actions->addWidget( addFolder_ );
            auto* Drop = new Button( tr( "빼기(&R)" ) );
            Drop->setObjectName( "hc.settings.git.drop" );
            Drop->setAutoDefault( false );
            Drop->setEnabled( false );
            Actions->addWidget( Drop );
            Actions->addStretch();
            Trust->addLayout( Actions );
            connect( trusted_, &QTreeWidget::currentItemChanged, this, [Drop]( QTreeWidgetItem* Item ) { Drop->setEnabled( Item ); } );
            connect( addFolder_, &QPushButton::clicked, this, [this] {
                const auto Folder = QFileDialog::getExistingDirectory( this, tr( "신뢰하는 저장소 추가" ) );
                if( Folder.isEmpty() ) return;
                addFolder_->setEnabled( false );
                trustNotice( tr( "Git 저장소를 찾는 중…" ) );
                trustLookup_.Run( [Folder]( const OperationContext& ) { return FindCandidate( Folder, true ); }, [this]( const auto& Result ) {
                    addFolder_->setEnabled( true );
                    if( !Result ) return trustNotice( tr( "선택한 폴더에서 Git 저장소를 찾지 못했습니다." ) );
                    trustNotice();
                    const auto Path = Result->bare_ ? Result->gitDirectory_ : Result->workTree_;
                    if( !setup::Ask( this, tr( "이 저장소를 신뢰할까요?" ), setup::TrustSubtitle( *Result ),
                        tr( "아는 사람이 만든 저장소만 신뢰하세요. 적용이나 확인을 누르면 신뢰 목록에 추가합니다." ),
                        tr( "신뢰 안 함(&N)" ), tr( "이 저장소 신뢰(&T)" ), setup::Prompt::Trust ) ) return;
                    if( !paths().contains( Path, Qt::CaseInsensitive ) )
                    {
                        appendPath( Path, tr( "적용 대기" ) );
                        trustNotice();
                        emit edited();
                    }
                } );
            } );
            connect( Drop, &QPushButton::clicked, this, [this] {
                if( auto* Item = trusted_->currentItem() )
                {
                    delete Item;
                    if( !trustLookup_.Running() ) trustNotice();
                    emit edited();
                }
            } );
        }

        bool DeferSave( bool Close ) override
        {
            if( !probe_.Running() ) return false;
            // 기다리는 중에 적용과 확인을 연달아 눌러도 한 번만 저장한다.
            closeAfterSave_ = Close || closeAfterSave_.value_or( false );
            probeStatus_->setText( tr( "Git 프로그램을 확인한 뒤 적용합니다." ) );
            return true;
        }

        void CancelPending() override
        {
            closeAfterSave_.reset();
            query_.Cancel();
            probe_.Cancel();
            trustLookup_.Cancel();
            trustRead_.Cancel();
            probeStatus_->hide();
            mode_->setEnabled( true );
        }

        void Load( const QJsonObject& General ) override
        {
            QSignalBlocker Block( this );
            CancelPending();
            const auto Git = General["git"].toObject(), Defaults = hc::defaults::Git();
            const auto Value = [&]( const QString& Key ) { return Git.value( Key ).isUndefined() ? Defaults.value( Key ) : Git.value( Key ); };
            writable_ = Git["version"].toInt( 1 ) == 1;
            setEnabled( writable_ );
            setToolTip( writable_ ? QString{} : tr( "다른 버전의 Git 설정을 보존합니다." ) );
            selected_ = Value( "program" ) == "path" ? Git["programPath"].toString() : QString{};
            for( auto [Key, Item] : choices_.asKeyValueRange() ) Item->setCurrentIndex( Item->findData( Value( Key ).toString() ) );
            for( auto [Key, Item] : toggles_.asKeyValueRange() ) Item->setChecked( Value( Key ).toBool() );
            loadTrust();
            if( isVisible() ) refresh();
        }

        void Store( QJsonObject& General ) const override
        {
            if( !writable_ ) return;
            auto Git = General["git"].toObject();
            Git["version"] = 1;
            for( auto [Key, Item] : choices_.asKeyValueRange() ) Git[Key] = Item->currentData().toString();
            for( auto [Key, Item] : toggles_.asKeyValueRange() ) Git[Key] = Item->isChecked();
            Git["programPath"] = selected_;
            General["git"] = Git;
        }

        void Commit() override
        {
            if( !writable_ ) return;
            ForgetProgram();
            if( !trustLoaded_ ) return;
            // 적용 직전에 다른 창이 바꾼 항목을 덮지 않도록 여기서 편집한 차이만 저장한다.
            auto& Registry = RepositoryRegistry::Shared();
            const auto Now = paths();
            // 저장에 성공한 항목만 기준 목록에 옮긴다. 실패하면 아직 적용하지 못한 차이를 다시 시도할 수 있다.
            const auto Before = original_;
            for( const auto& Path : Before )
            {
                if( Now.contains( Path, Qt::CaseInsensitive ) ) continue;
                if( !Registry.Distrust( Path ) )
                {
                    emit edited();
                    return setup::ShowTrustFailure( this, true );
                }
                original_.removeAll( Path );
            }
            for( int I = 0; I < Now.size(); ++I )
            {
                const auto& Path = Now[I];
                if( original_.contains( Path, Qt::CaseInsensitive ) ) continue;
                if( !Registry.Trust( Path ) )
                {
                    emit edited();
                    return setup::ShowTrustFailure( this );
                }
                original_.append( Path );
                trusted_->topLevelItem( I )->setText( 1, tr( "%1 허용" ).arg( QDate::currentDate().toString( Qt::ISODate ) ) );
            }
        }

    protected:
        void showEvent( QShowEvent* Event ) override
        {
            SettingsPage::showEvent( Event );
            refresh();
        }

    private:
        QComboBox* choice( QVBoxLayout* Rows, const QString& Key, const QString& Title,
                           std::initializer_list<std::pair<QString, const char*>> Entries )
        {
            auto* Box = new QComboBox;
            choices_[Key] = Box;
            Box->setObjectName( "hc.settings.git." + Key );
            Box->setFixedWidth( 208 );
            for( const auto& [Name, Value] : Entries ) Box->addItem( Name, QString::fromLatin1( Value ) );
            row( Rows, Title, Box );
            if( Key != "program" ) connect( Box, &QComboBox::currentIndexChanged, this, &SettingsPage::edited );
            return Box;
        }

        void toggle( QVBoxLayout* Rows, const QString& Key, const QString& Name )
        {
            auto* Box = new fm::ui::Switch;
            toggles_[Key] = Box;
            Box->setObjectName( "hc.settings.git." + Key );
            row( Rows, Name, Box );
            connect( Box, &QCheckBox::toggled, this, &SettingsPage::edited );
        }

        void trustNotice( QString Text = {} )
        {
            if( Text.isEmpty() && !trusted_->topLevelItemCount() ) Text = tr( "신뢰하는 저장소가 없습니다." );
            trustStatus_->setText( Text );
            trustStatus_->setVisible( !Text.isEmpty() );
        }

        void loadTrust()
        {
            // 늦게 도착한 목록이 편집을 덮지 않게 첫 조회가 끝날 때까지 신뢰 목록만 잠근다.
            trustLoaded_ = false;
            addFolder_->setEnabled( false );
            trusted_->clear();
            original_.clear();
            trustNotice( tr( "신뢰 목록을 읽는 중…" ) );
            trustRead_.Run( []( const OperationContext& ) -> std::optional<QList<TrustedPath>> {
                bool Ok = false;
                auto Items = RepositoryRegistry::Shared().Trusted( &Ok );
                if( !Ok ) return std::nullopt;
                return Items;
            }, [this]( const auto& Items ) {
                if( !Items ) return trustNotice( tr( "신뢰 목록을 읽지 못했습니다. 설정 폴더를 확인한 뒤 설정 창을 다시 여세요." ) );
                for( const auto& Item : *Items )
                    appendPath( Item.path_, tr( "%1 허용" ).arg( Item.allowed_.toLocalTime().date().toString( Qt::ISODate ) ) );
                original_ = paths();
                trustLoaded_ = true;
                addFolder_->setEnabled( true );
                trustNotice();
            } );
        }

        void appendPath( const QString& Path, const QString& Since )
        {
            auto* Item = new QTreeWidgetItem( trusted_, { QDir::toNativeSeparators( Path ), Since } );
            Item->setToolTip( 0, Item->text( 0 ) );
            Item->setData( 0, Qt::UserRole, Path );
            trusted_->setCurrentItem( Item );
        }

        QStringList paths() const
        {
            QStringList Result;
            for( int I = 0; I < trusted_->topLevelItemCount(); ++I )
                Result.append( trusted_->topLevelItem( I )->data( 0, Qt::UserRole ).toString() );
            return Result;
        }

        void choose( int Index )
        {
            probeStatus_->hide();
            if( !Index )
            {
                selected_.clear();
                emit edited();
                return refresh();
            }
            mode_->setCurrentIndex( selected_.isEmpty() ? 0 : 1 );
            const auto File = setup::ChooseProgram( this );
            if( File.isEmpty() ) return;
            mode_->setEnabled( false );
            probeStatus_->setText( tr( "Git 프로그램을 확인하는 중…" ) );
            probeStatus_->show();
            probe_.Run( [File]( const OperationContext& Context ) { return setup::CheckProgram( File, Context ); },
                [this, File]( const QString& Problem ) {
                    const auto Close = std::exchange( closeAfterSave_, std::nullopt );
                    mode_->setEnabled( true );
                    if( !Problem.isEmpty() ) return probeStatus_->setText( Problem );
                    probeStatus_->hide();
                    selected_ = File;
                    mode_->setCurrentIndex( 1 );
                    emit edited();
                    refresh();
                    if( Close ) emit saveReady( *Close );
                }, std::chrono::seconds( 10 ) );
        }

        void notice( const QString& Text )
        {
            message_->setText( setup::WrapPath( Text ) );
            message_->setVisible( !Text.isEmpty() );
        }

        void refresh()
        {
            if( !writable_ ) return;
            const QJsonObject Options{ { "program", mode_->currentData().toString() }, { "programPath", selected_ } };
            query_.Run( [Options, Find = find_]( const OperationContext& Context ) { return Find( Options, Context ); },
                [this]( const setup::ProgramState& State ) { current_ = State; showProgram(); } );
        }

        void updateMark()
        {
            const bool Found = current_.lookup_.program_.Usable();
            const auto& Colors = fm::style::themeColorsFor( mark_ );
            if( !Found )
                return mark_->setPixmap( fm::style::glyphIcon( fm::style::Glyph::Warning, Colors[Token::Warn], 16 ).pixmap( 16 ) );
            QPixmap Check( mark_->size() * mark_->devicePixelRatioF() );
            Check.setDevicePixelRatio( mark_->devicePixelRatioF() );
            Check.fill( Qt::transparent );
            QPainter Painter( &Check );
            PaintCheck( &Painter, mark_->rect(), Colors[Token::Ok] );
            Painter.end();
            mark_->setPixmap( Check );
        }

        void showProgram()
        {
            const auto& Program = current_.lookup_.program_;
            const bool Found = Program.Usable();
            const bool Private = !current_.local_.git_.isEmpty() || !current_.local_.lfs_.isEmpty();
            const bool Never = acquire_->currentData().toString() == "never";
            const bool Busy = setup::Busy() || removeJob_.Running();
            const bool Lfs = !Program.lfsPath_.isEmpty();
            const bool Chosen = mode_->currentData().toString() == "path";
            const auto Location = Program.source_ == ProgramSource::Downloaded ? QStringLiteral( "%LOCALAPPDATA%\\HyperCommander\\Git" )
                : QDir::toNativeSeparators( Found ? Program.path_ : current_.lookup_.skippedPath_ );
            path_->setText( Location );
            path_->setVisible( !Location.isEmpty() );
            updateMark();
            if( Found )
            {
                const auto Source = Program.source_ == ProgramSource::Downloaded ? tr( "내려받은 Git" )
                    : Program.source_ == ProgramSource::Chosen ? tr( "직접 고른 Git" ) : tr( "설치된 Git" );
                state_->setText( tr( "%1 · %2 · %3" ).arg( Program.version_.toString(), Source, Lfs ? tr( "LFS 있음" ) : tr( "LFS 없음" ) ) );
            }
            else if( !current_.lookup_.skippedVersion_.isNull() )
                state_->setText( tr( "설치된 Git이 오래되었습니다. %1 이상이 필요합니다." ).arg( MinimumVersion().toString() ) );
            else state_->setText( tr( "찾지 못함 · Git 기능을 쓸 수 없음" ) );

            download_->setText( Found ? tr( "Git LFS 내려받기(&G)" ) : setup::DownloadText() );
            download_->setVisible( !Busy && !Never && ( !Found || !Lfs ) );
            files_->setVisible( !Busy && ( !Found || !Lfs ) );
            folder_->setVisible( Private && !Busy );
            remove_->setVisible( Private && !Busy );
            stop_->setVisible( setup::Busy() );
            if( setup::Busy() ) notice( tr( "Git을 준비하는 중 · %1 / %2 MB" ).arg( setup::Megabytes( installer_.Received() ), setup::Megabytes( installer_.Total() ) ) );
            else if( removeJob_.Running() ) notice( tr( "전용 Git을 지우는 중" ) );
            else if( installer_.State() == RuntimeState::Failed ) notice( installer_.ErrorText() );
            else if( Chosen && Program.source_ != ProgramSource::Chosen ) notice( tr( "고른 git.exe를 사용할 수 없습니다. 다시 고르세요." ) );
            else if( Never && ( !Found || !Lfs ) ) notice( tr( "‘내려받지 않음’을 선택해 내려받기 단추를 숨겼습니다." ) );
            else notice( {} );
        }

        void remove()
        {
            if( !setup::Ask( this, tr( "내려받은 Git을 지울까요?" ), QDir::toNativeSeparators( RuntimeFolder() ),
                    tr( "HyperCommander 전용 Git과 Git LFS만 지웁니다. 설치된 Git과 저장소는 그대로 둡니다." ),
                    tr( "취소(&C)" ), tr( "지우기(&X)" ), setup::Prompt::Remove ) ) return;
            removeJob_.Run( [Installer = &installer_]( const OperationContext& ) { return Installer->Remove(); },
                [this]( const QString& Problem ) {
                    showProgram();
                    if( !Problem.isEmpty() ) notice( Problem );
                    else refresh();
                } );
            showProgram();
        }

        setup::Lookup find_;
        Latest query_{ this }, probe_{ this }, trustRead_{ this }, trustLookup_{ this }, removeJob_{ this };
        std::optional<bool> closeAfterSave_;
        bool trustLoaded_ = false;
        RuntimeInstaller& installer_ = RuntimeInstaller::Shared();
        setup::ProgramState current_;
        bool writable_ = true;
        QString selected_;
        QStringList original_;
        QHash<QString, QComboBox*> choices_;
        QHash<QString, QCheckBox*> toggles_;
        QComboBox *mode_, *acquire_;
        Label *path_ = new Label( QString{}, Label::Help ), *message_ = new Label( QString{}, Label::Help );
        QLabel *mark_ = new QLabel, *state_ = new QLabel;
        Label *trustStatus_ = new Label( QString{}, Label::Help ), *probeStatus_ = new Label( QString{}, Label::Help );
        Button *download_, *files_, *folder_, *remove_, *stop_, *addFolder_;
        QTreeWidget* trusted_ = new TrustedList;
    };
}

SettingsPage* setup::CreateSettings( QWidget* Parent, Lookup Find ) { return new GitOptions( Parent, std::move( Find ) ); }

SettingsPage* MakeSettingsPage( QWidget* Parent )
{
    return setup::CreateSettings( Parent, []( const QJsonObject& Options, const OperationContext& Context ) {
        return setup::ProgramState{ FindProgram( Options, Context ), InstalledRuntime() };
    } );
}
}
