#include "stdafx.h"
#include "openCommitDialog.hpp"

/// 모듈

/// UIs
#include "gitErrorText.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/qtDialogFrame.hpp"
#include "UniqueLibs/qtDialogMnemonics.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/SettingsWidgets.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAccessible>
#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QInputMethod>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QScopedValueRollback>
#include <QScreen>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    using C = CommitModel::Column;
    namespace fs = fm::style;

    namespace
    {
        // 창에 보이는 줄은 열 개쯤이다. 처음에는 조금만 읽고, 스크롤하면 이어 읽는다.
        constexpr int FirstRows = 500;

        /// 둥근 테두리 안에 표를 두는 틀. 표는 네모로 그리므로 모서리를 이 위젯이 마지막에 덮는다.
        class RoundFrame final : public QWidget
        {
        public:
            RoundFrame( QWidget* Content, const Token Around, QWidget* Parent ) : QWidget( Parent ), around_( Around ), cover_( new Cover( this ) )
            {
                auto* Layout = new QVBoxLayout( this ); Layout->setContentsMargins( 1, 1, 1, 1 ); Layout->addWidget( Content );
                cover_->raise();
            }
            std::function<int()> tall_;             // 알맞은 높이. 창의 처음 크기를 정하는 데만 쓴다
            QSize sizeHint() const override { return tall_ ? QSize( QWidget::sizeHint().width(), tall_() ) : QWidget::sizeHint(); }
        protected:
            void resizeEvent( QResizeEvent* ) override { cover_->setGeometry( rect() ); cover_->raise(); }
        private:
            class Cover final : public QWidget
            {
            public:
                explicit Cover( RoundFrame* Owner ) : QWidget( Owner ), owner_( Owner )
                {
                    setAttribute( Qt::WA_TransparentForMouseEvents ); setFocusPolicy( Qt::NoFocus );
                    connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
                }
            protected:
                void paintEvent( QPaintEvent* ) override
                {
                    QPainter Painter( this ); Painter.setRenderHint( QPainter::Antialiasing );
                    const auto& Colors = fs::themeColorsFor( this );
                    QPainterPath Outer; Outer.addRect( rect() );
                    QPainterPath Inner; Inner.addRoundedRect( QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 ), 6, 6 );
                    Painter.fillPath( Outer - Inner, Colors[ owner_->around_ ] );
                    Painter.setPen( Colors[ Token::Line ] ); Painter.drawPath( Inner );
                }
            private:
                RoundFrame* owner_;
            };
            Token               around_;
            Cover*              cover_;
        };

        /// 요약 카드의 바탕.
        class SummaryCard final : public QWidget
        {
        public:
            explicit SummaryCard( QWidget* Parent ) : QWidget( Parent )
            {
                connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
            }
        protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter Painter( this ); Painter.setRenderHint( QPainter::Antialiasing );
                const auto& Colors = fs::themeColorsFor( this );
                Painter.setPen( Colors[ Token::Line ] ); Painter.setBrush( Colors[ Token::Surface ] );
                Painter.drawRoundedRect( QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 ), 6, 6 );
            }
        };

        /// 머리의 커밋 그림. 공용 머리는 정해진 그림만 그리므로 같은 자리에 같은 배지를 덮어 그린다.
        class CommitBadge final : public QWidget
        {
        public:
            explicit CommitBadge( QWidget* Parent ) : QWidget( Parent ) { setGeometry( 0, 0, 32, 32 ); setAttribute( Qt::WA_TransparentForMouseEvents ); }
        protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter Painter( this );
                const auto& Colors = fs::themeColorsFor( this );
                Painter.fillRect( rect(), Colors[ Token::Surface ] );
                fs::paintBadge( &Painter, rect(), fs::Tone::Info, Colors );
                PaintPicture( &Painter, Picture::Commit, QRectF( 8, 8, 16, 16 ), fs::badgeColors( fs::Tone::Info, Colors ).icon );
            }
        };

        /// 하나로 정할 수 없을 때의 선택 목록. 번호로 고르는 것과 브랜치 · 태그로 고르는 것이 첫 칸만 다르다.
        class ChoiceModel final : public QAbstractTableModel
        {
        public:
            using QAbstractTableModel::QAbstractTableModel;
            void Set( const QList<CommitChoice>& Items, const bool Kinds ) { beginResetModel(); items_ = Items; kinds_ = Kinds; endResetModel(); }
            int rowCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : int( items_.size() ); }
            int columnCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : 3; }
            QVariant data( const QModelIndex& Index, const int Role ) const override
            {
                if( !Index.isValid() || ( Role != CellRole && Role != Qt::DisplayRole && Role != Qt::AccessibleTextRole ) ) return {};
                const auto& Item = items_[ Index.row() ];
                Cell Value;
                if( Index.column() == 0 ) {
                    Value.text_ = kinds_ ? Item.ref_ == RefKind::Tag ? QObject::tr( "태그" ) : Item.ref_ == RefKind::RemoteBranch ? QObject::tr( "원격 브랜치" ) : QObject::tr( "브랜치" ) : ShortId( Item.commit_ );
                    Value.mono_ = !kinds_;
                }
                else if( Index.column() == 1 ) {
                    Commit Row; Row.subject_ = Item.subject_;
                    Value.text_ = kinds_ ? QStringLiteral( "%1 · %2" ).arg( Item.label_, ShortId( Item.commit_ ) ) : Subject( Row );
                }
                else { Value.text_ = Item.date_.toLocalTime().toString( QStringLiteral( "yyyy-MM-dd" ) ); Value.tone_ = Token::Fg2; }
                return Role == CellRole ? QVariant::fromValue( Value ) : QVariant( Value.text_ );
            }
        private:
            QList<CommitChoice> items_;
            bool                kinds_ = false;
        };

        /// 앞말의 받침에 맞춘 '로'와 '으로'. 숫자는 읽는 소리( 영 · 삼 · 육 )를 따른다.
        QString toward( const QString& Word )
        {
            if( Word.isEmpty() ) return Word;
            const auto Last = Word.back();
            const bool Rieul = ( Last.unicode() >= 0xAC00 && Last.unicode() <= 0xD7A3 && ( Last.unicode() - 0xAC00 ) % 28 == 8 ) || Last == '1' || Last == '7' || Last == '8' || Last.toLower() == 'l' || Last.toLower() == 'r';
            return Word + ( hc::ui::FinalConsonant( Word ).value_or( false ) && !Rieul ? QObject::tr( "으로" ) : QObject::tr( "로" ) );
        }

        RepoPath parentPath( const RepoPath& Path ) { return Path.left( qMax<qsizetype>( 0, Path.lastIndexOf( '/' ) ) ); }

        QString placeText( const QString& Name, const QString& Folder ) { return QStringLiteral( "%1 · %2" ).arg( Name, QDir::toNativeSeparators( Folder ) ); }
    }

    // ---- 안내 띠
    ProblemBand::ProblemBand( QWidget* Parent ) : QWidget( Parent )
    {
        auto* Layout = new QVBoxLayout( this ); Layout->setContentsMargins( 50, 9, 17, 9 ); Layout->setSpacing( 0 );
        title_ = new fm::ui::Label( QString(), fm::ui::Label::Heading, this ); detail_ = new fm::ui::Label( QString(), fm::ui::Label::Description, this );
        UseBodyFont( detail_ );
        for( auto* Label : { title_, detail_ } ) { Label->setTextFormat( Qt::PlainText ); Label->setWordWrap( true ); Layout->addWidget( Label ); }
        auto Policy = sizePolicy(); Policy.setVerticalPolicy( QSizePolicy::Fixed ); Policy.setHeightForWidth( true ); setSizePolicy( Policy );
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
    }

    void ProblemBand::Set( const Tone Value, const QString& Title, const QString& Detail )
    {
        tone_ = Value; title_->setText( Title ); detail_->setText( Detail ); detail_->setVisible( !Detail.isEmpty() );
        setAccessibleName( Title ); setAccessibleDescription( Detail ); update();
    }

    QString ProblemBand::Title() const { return title_->text(); }
    QString ProblemBand::Detail() const { return detail_->text(); }

    void ProblemBand::paintEvent( QPaintEvent* )
    {
        QPainter Painter( this ); Painter.setRenderHint( QPainter::Antialiasing );
        const auto& Colors = fs::themeColorsFor( this );
        const auto Main = Colors[ tone_ == Tone::Danger ? Token::Danger : tone_ == Tone::Warn ? Token::Warn : Token::Fg2 ];
        auto Edge = tone_ == Tone::Info ? Colors[ Token::Line ] : Main; if( tone_ == Tone::Warn ) Edge.setAlphaF( 0.7f );
        Painter.setPen( Edge ); Painter.setBrush( Colors[ Token::Surface ] );
        Painter.drawRoundedRect( QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 ), 6, 6 );
        const QRectF Icon( 17, 11, 16, 16 );
        if( tone_ == Tone::Danger ) PaintPicture( &Painter, Picture::Wrong, Icon, Main );
        else fs::paintGlyph( &Painter, tone_ == Tone::Warn ? fs::Glyph::Warning : fs::Glyph::Info, Icon, Main );
    }

    // ---- 이름 목록
    void NamedModel::Set( QList<NamedCommit> Items )
    {
        items_ = std::move( Items ); Filter( text_ );
    }

    void NamedModel::Filter( const QString& Text )
    {
        beginResetModel();
        text_ = Text; shown_.clear();
        for( int At = 0; At < items_.size(); ++At ) {
            const auto& Item = items_[ At ];
            if( Text.isEmpty() || Item.name_.contains( Text, Qt::CaseInsensitive ) || Item.choice_.subject_.contains( Text, Qt::CaseInsensitive ) || QString::fromLatin1( Item.choice_.commit_ ).startsWith( Text, Qt::CaseInsensitive ) ) shown_.append( At );
        }
        endResetModel();
    }

    QVariant NamedModel::data( const QModelIndex& Index, const int Role ) const
    {
        if( !Index.isValid() || ( Role != CellRole && Role != Qt::DisplayRole && Role != Qt::AccessibleTextRole ) ) return {};
        const auto& Item = At( Index.row() );
        Cell Value;
        if( Index.column() == 0 ) { Value.text_ = ShortId( Item.choice_.commit_ ); Value.mono_ = true; }
        else if( Index.column() == 1 ) {
            if( !Item.choice_.label_.isEmpty() ) {
                const auto Kind = Item.choice_.ref_.value_or( RefKind::Branch );
                Value.chips_.append( { Kind == RefKind::Tag ? Chip::Kind::Tag : Kind == RefKind::RemoteBranch ? Chip::Kind::Remote : Chip::Kind::Branch, Item.choice_.label_ } );
            }
            Commit Row; Row.subject_ = Item.choice_.subject_;
            // 아직 제목을 모르는 줄은 비워 둔다. 제목이 없는 커밋과 구분해야 한다.
            if( !Item.choice_.subject_.isNull() ) Value.text_ = Subject( Row );
        }
        else { Value.text_ = FullDate( Item.choice_.date_ ); Value.tone_ = Token::Fg2; }
        if( Role == CellRole ) return QVariant::fromValue( Value );
        return Index.column() == 1 && !Value.chips_.isEmpty() ? QStringLiteral( "%1 %2" ).arg( Item.choice_.label_, Value.text_ ) : Value.text_;
    }

    QVariant NamedModel::headerData( const int Section, const Qt::Orientation Direction, const int Role ) const
    {
        if( Direction != Qt::Horizontal || Role != Qt::DisplayRole ) return {};
        return Section == 0 ? tr( "커밋" ) : Section == 1 ? tr( "제목" ) : dateTitle_;
    }

    // ---- 창
    OpenCommitDialog::OpenCommitDialog( const OpenCommitRequest& Request, std::function<void( const OpenCommitChoice& )> Accepted, QWidget* Parent )
        : QDialog( Parent ), request_( Request ), accepted_( std::move( Accepted ) ),
          aim_( this ), open_( new Latest( this ) ), names_( new Latest( this ) ), recent_( new Latest( this ) ), head_( new Latest( this ) ), summary_( new Latest( this ) ), folder_( new Latest( this ) ), trust_( new TrustWatch( this ) )
    {
        setObjectName( QStringLiteral( "hc.git.openCommit" ) ); setWindowTitle( tr( "커밋을 폴더로 열기" ) );
        build();
        typeDelay_.setSingleShot( true ); typeDelay_.setInterval( 250 );
        findDelay_.setSingleShot( true ); findDelay_.setInterval( 300 );
        busyDelay_.setSingleShot( true ); busyDelay_.setInterval( 400 );
        connect( &typeDelay_, &QTimer::timeout, this, [this] { lookup(); } );
        connect( &findDelay_, &QTimer::timeout, this, [this] { blob_.clear(); loadHistory(); } );
        connect( &busyDelay_, &QTimer::timeout, this, [this] {
            if( !aim_.Reading() ) return;
            mark_->SetChecked( false );
            stateText_->setText( tr( "확인하는 중…" ) ); state_->show();
        } );
        connect( &RepositoryRegistry::Shared(), &RepositoryRegistry::sigChanged, this, [this] { if( repo_ ) loadRecent(); } );
        connect( trust_, &TrustWatch::sigChanged, this, [this] { leave(); openRepository(); } );
        openRepository();
    }

    OpenCommitDialog::~OpenCommitDialog() = default;

    void OpenCommitDialog::build()
    {
        auto* Content = new QVBoxLayout( this );
        stack_ = new QStackedWidget( this ); Content->addWidget( stack_ );
        notice_ = new Notice( stack_ ); stack_->addWidget( notice_ );
        form_ = buildForm(); stack_->addWidget( form_ );
        hc::ui::DialogFrameOptions Options; Options.minimize_ = false; Options.subtitle_ = QDir::toNativeSeparators( request_.path_ );
        if( const auto Known = request_.repository_.isEmpty() ? std::nullopt : RepositoryRegistry::Shared().Find( request_.repository_ ) ) Options.subtitle_ = placeText( Known->name_, Known->path_ );
        auto* Row = hc::ui::ApplyDialogFrame( this, Options );
        header_ = findChild<fm::ui::DialogHeader*>( QStringLiteral( "hc.dialog.header" ) );
        if( header_ ) {
            new CommitBadge( header_ );
            // 시안의 부제는 한 줄이다. 긴 경로를 줄바꿈하면 저장소를 연 뒤 머리가 높아지고 목록이 줄어든다. 줄인 글은 도움말이 전체를 보인다.
            header_->setSubtitleWrap( false ); header_->setSubtitleElide( Qt::ElideMiddle );
        }

        footnote_ = new fm::ui::Label( tr( "열린 커밋은 바뀌지 않으며 읽기만 할 수 있습니다" ), fm::ui::Label::Meta, this );
        Row->insertWidget( 0, footnote_ );
        cancel_ = new fm::ui::Button( tr( "취소(&C)" ), this ); tab_ = new fm::ui::Button( tr( "이 패널의 새 탭에 열기(&T)" ), this ); opposite_ = new fm::ui::Button( tr( "반대편 패널에 열기(&O)" ), this );
        cancel_->setObjectName( QStringLiteral( "hc.git.openCommit.cancel" ) ); tab_->setObjectName( QStringLiteral( "hc.git.openCommit.tab" ) ); opposite_->setObjectName( QStringLiteral( "hc.git.openCommit.opposite" ) );
        auto* Main = request_.preferTab_ ? tab_ : opposite_; auto* Other = request_.preferTab_ ? opposite_ : tab_;
        Row->addWidget( cancel_ ); Row->addWidget( Other ); Row->addWidget( Main );
        Main->setRole( fm::ui::Button::Primary );
        // Return 은 keyPressEvent 가 다룬다. 확인이 끝나기 전에 누른 것도 기억해야 하고 Shift 도 함께 본다.
        for( auto* Button : { cancel_, tab_, opposite_ } ) { Button->setAutoDefault( false ); Button->setDefault( false ); }
        Other->setToolTip( QStringLiteral( "Shift+Enter" ) ); Main->setToolTip( QStringLiteral( "Enter" ) );
        connect( cancel_, &QPushButton::clicked, this, &QDialog::reject );
        connect( tab_, &QPushButton::clicked, this, [this] { request( true ); } );
        connect( opposite_, &QPushButton::clicked, this, [this] { request( false ); } );
        setTabOrder( { input_, choices_, tabs_, find_, history_, named_[ 0 ], named_[ 1 ], named_[ 2 ], follow_, cancel_, Other, Main } );
        hc::ui::DialogMnemonics::Install( this );
        // 시안의 높이: 하위 폴더 줄이 있을 때 목록이 아홉 줄이다. 그 줄은 저장소를 연 뒤에 나타날 수 있어 있는 것으로 치고 정한다.
        followRow_->show();
        const int Tall = sizeHint().height();
        followRow_->setVisible( !request_.folder_.isEmpty() );
        setMinimumSize( 720, 600 ); resize( 960, qBound( 600, Tall, qMax( 600, screen()->availableGeometry().height() - 48 ) ) );
        refreshButtons();
    }

    QWidget* OpenCommitDialog::buildForm()
    {
        auto* Form = new QWidget( stack_ );
        auto* Layout = new QVBoxLayout( Form ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 16 );

        // 입력
        auto* InputRow = new QHBoxLayout; InputRow->setSpacing( 0 );
        auto* Caption = new fm::ui::Label( tr( "커밋(&M)" ), fm::ui::Label::Body, Form ); Caption->setTone( fm::ui::Label::Secondary ); Caption->setFixedWidth( 144 ); UseBodyFont( Caption );
        input_ = new QLineEdit( Form ); input_->setObjectName( QStringLiteral( "hc.git.openCommit.input" ) ); input_->setFixedHeight( 32 ); input_->setMaxLength( 1024 );
        Caption->setBuddy( input_ );
        state_ = new QWidget( Form );
        auto* StateRow = new QHBoxLayout( state_ ); StateRow->setContentsMargins( 8, 0, 0, 0 ); StateRow->setSpacing( 8 );
        mark_ = new CheckMark( state_ ); mark_->setObjectName( QStringLiteral( "hc.git.openCommit.mark" ) );
        stateText_ = new fm::ui::Label( QString(), fm::ui::Label::Body, state_ ); stateText_->setObjectName( QStringLiteral( "hc.git.openCommit.state" ) ); UseBodyFont( stateText_ );
        StateRow->addWidget( mark_ ); StateRow->addWidget( stateText_ ); state_->hide();
        InputRow->addWidget( Caption ); InputRow->addWidget( input_, 1 ); InputRow->addWidget( state_ );
        help_ = new fm::ui::Label( tr( "커밋 번호, 브랜치, 태그, HEAD~2처럼 입력하거나 아래에서 고릅니다." ), fm::ui::Label::Help, Form ); help_->setObjectName( QStringLiteral( "hc.git.openCommit.help" ) ); help_->setWordWrap( false ); help_->setIndent( 144 );
        input_->setAccessibleDescription( help_->text() );
        auto* InputBlock = new QVBoxLayout; InputBlock->setSpacing( 8 ); InputBlock->addLayout( InputRow ); InputBlock->addWidget( help_ );
        Layout->addLayout( InputBlock );

        // 하나로 정할 수 없을 때
        trouble_ = new QWidget( Form ); trouble_->setObjectName( QStringLiteral( "hc.git.openCommit.problem" ) );
        auto* TroubleLayout = new QVBoxLayout( trouble_ ); TroubleLayout->setContentsMargins( 0, 0, 0, 0 ); TroubleLayout->setSpacing( 16 );
        banner_ = new ProblemBand( trouble_ ); TroubleLayout->addWidget( banner_ );
        choices_ = new RowList( 16, trouble_ ); choices_->setObjectName( QStringLiteral( "hc.git.openCommit.choices" ) ); choices_->setAccessibleName( tr( "고를 수 있는 커밋" ) );
        choices_->strong_ = true; choices_->pickOnFocus_ = false;
        choiceModel_ = new ChoiceModel( this ); choices_->setModel( choiceModel_ ); choices_->horizontalHeader()->hide(); choices_->SetColumns( { 112, 0, 120 }, 1 );
        choiceCard_ = new RoundFrame( choices_, Token::Win, trouble_ ); TroubleLayout->addWidget( choiceCard_ );
        troubleRow_ = new QWidget( trouble_ ); troubleButtons_ = new QHBoxLayout( troubleRow_ ); troubleButtons_->setContentsMargins( 0, 0, 0, 0 ); troubleButtons_->setSpacing( 8 ); troubleButtons_->addStretch( 1 );
        TroubleLayout->addWidget( troubleRow_ );
        trouble_->hide(); Layout->addWidget( trouble_ );

        // 목록
        auto* Row = new QHBoxLayout; Row->setSpacing( 16 );
        tabs_ = new fm::ui::SegmentedControl( { tr( "이력" ), tr( "브랜치" ), tr( "태그" ), tr( "최근에 연 커밋" ) }, Form ); tabs_->setObjectName( QStringLiteral( "hc.git.openCommit.tabs" ) ); tabs_->setSingleTabStop( true ); tabs_->setCurrentIndex( History ); tabs_->setAccessibleName( tr( "고를 곳" ) );
        find_ = new fm::ui::SearchField( Form ); find_->setObjectName( QStringLiteral( "hc.git.openCommit.find" ) ); find_->setFixedHeight( 32 ); find_->setClearButtonEnabled( true ); UseBodyFont( find_ );
        auto* Finder = new QShortcut( QKeySequence( defaults::AuxiliaryShortcut( "git.findCommit" ) ), this ); connect( Finder, &QShortcut::activated, find_, [this] { find_->setFocus( Qt::ShortcutFocusReason ); find_->selectAll(); } );
        Row->addWidget( tabs_ ); Row->addWidget( find_, 1 ); Layout->addLayout( Row );
        find_->installEventFilter( this );

        auto* Lists = new QWidget( Form );
        auto* ListLayout = new QVBoxLayout( Lists ); ListLayout->setContentsMargins( 0, 0, 0, 0 ); ListLayout->setSpacing( 0 );
        strip_ = new StaleStrip( Lists ); strip_->setObjectName( QStringLiteral( "hc.git.openCommit.stale" ) ); ListLayout->addWidget( strip_ );
        connect( strip_, &StaleStrip::sigRetry, this, [this] { loadHistory(); } );
        lists_ = new QStackedWidget( Lists ); ListLayout->addWidget( lists_, 1 );
        history_ = new RowList( 16, lists_ ); history_->setObjectName( QStringLiteral( "hc.git.openCommit.history" ) ); history_->setAccessibleName( tr( "이력" ) ); history_->strong_ = true; history_->pickOnFocus_ = false;
        model_ = new CommitModel( { C::Id, C::Title, C::Author, C::FullDate }, this ); history_->setModel( model_ ); history_->SetColumns( { 88, 0, 96, 160 }, 1 );
        lists_->addWidget( history_ );
        branchModel_ = new NamedModel( tr( "작성한 날짜" ), this ); tagModel_ = new NamedModel( tr( "작성한 날짜" ), this ); recentModel_ = new NamedModel( tr( "연 날짜" ), this );
        for( const auto& [Model, Name, Text] : { std::tuple{ branchModel_, "branches", tr( "브랜치" ) }, std::tuple{ tagModel_, "tags", tr( "태그" ) }, std::tuple{ recentModel_, "recent", tr( "최근에 연 커밋" ) } } ) {
            auto* List = new RowList( 16, lists_ ); List->setObjectName( QStringLiteral( "hc.git.openCommit.%1" ).arg( QLatin1StringView( Name ) ) ); List->setAccessibleName( Text ); List->strong_ = true; List->pickOnFocus_ = false;
            List->setModel( Model ); List->SetColumns( { 88, 0, 160 }, 1 ); lists_->addWidget( List ); named_.append( List );
        }
        nothing_ = new Notice( lists_ ); nothing_->setObjectName( QStringLiteral( "hc.git.openCommit.nothing" ) ); lists_->addWidget( nothing_ );
        auto* ListCard = new RoundFrame( Lists, Token::Win, Form ); ListCard->setObjectName( QStringLiteral( "hc.git.openCommit.lists" ) );
        ListCard->tall_ = [this] { return 2 + history_->horizontalHeader()->height() + 9 * RowHeight( history_ ); };
        Layout->addWidget( ListCard, 1 );

        // 고른 커밋
        card_ = new SummaryCard( Form ); card_->setObjectName( QStringLiteral( "hc.git.openCommit.summary" ) );
        auto* CardLayout = new QVBoxLayout( card_ ); CardLayout->setContentsMargins( 17, 17, 17, 17 ); CardLayout->setSpacing( 4 );
        summaryTitle_ = new fm::ui::Label( QString(), fm::ui::Label::Heading, card_ ); summaryMeta_ = new fm::ui::Label( QString(), fm::ui::Label::Body, card_ ); summaryMeta_->setTone( fm::ui::Label::Secondary ); UseBodyFont( summaryMeta_ );
        summaryId_ = new fm::ui::Label( QString(), fm::ui::Label::PathMeta, card_ ); summaryId_->setTone( fm::ui::Label::Secondary ); summaryId_->setMonospace( true ); summaryId_->setTextInteractionFlags( Qt::TextSelectableByMouse );
        for( auto* Label : { summaryTitle_, summaryMeta_, summaryId_ } ) { Label->setTextFormat( Qt::PlainText ); Label->setMinimumHeight( 20 ); CardLayout->addWidget( Label ); }
        summaryTitle_->setElideMode( Qt::ElideRight ); summaryMeta_->setElideMode( Qt::ElideRight );
        Layout->addWidget( card_ );

        followRow_ = new QWidget( Form );
        auto* Follow = new QHBoxLayout( followRow_ ); Follow->setContentsMargins( 0, 0, 0, 0 ); Follow->setSpacing( 8 );
        // 시안에서는 글 한 줄 높이다. 줄 바꿈 확인란은 첫 줄에 32 를 쓰고 더 낮추면 글이 잘린다. 창의 최소 폭에서도 한 줄이라 줄 바꿈이 필요 없다.
        follow_ = new QCheckBox( tr( "지금 보고 있는 하위 폴더로 바로 이동(&S)" ), followRow_ ); follow_->setObjectName( QStringLiteral( "hc.git.openCommit.follow" ) ); follow_->setChecked( true );
        folderText_ = new fm::ui::Label( NativePath( request_.folder_ ), fm::ui::Label::Body, followRow_ ); folderText_->setObjectName( QStringLiteral( "hc.git.openCommit.folder" ) );
        folderText_->setTone( fm::ui::Label::Secondary ); folderText_->setElideMode( Qt::ElideMiddle ); folderText_->setTextFormat( Qt::PlainText ); UseBodyFont( folderText_ );
        Follow->addWidget( follow_ ); Follow->addWidget( folderText_, 1 );
        follow_->setFixedHeight( qMax( 20, follow_->fontMetrics().height() ) );
        Layout->addWidget( followRow_ );

        connect( input_, &QLineEdit::textEdited, this, [this] { typed(); } );
        input_->installEventFilter( this );
        connect( tabs_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this]( const int Index ) { showTab( Index ); } );
        connect( find_, &QLineEdit::textChanged, this, [this]( const QString& Text ) {
            for( auto* Model : { branchModel_, tagModel_, recentModel_ } ) Model->Filter( Text.trimmed() );
            if( tabs_->currentIndex() == History ) findDelay_.start();
            showTab( tabs_->currentIndex() );
        } );
        connect( model_, &CommitModel::sigReplaced, this, [this] {
            if( tabs_->currentIndex() == History ) showTab( History );
            // 찾아 달라고 한 결과가 온 뒤에 포커스를 옮긴다. 먼저 옮기면 앞 목록의 줄을 고르게 된다.
            if( std::exchange( focusHistory_, false ) && model_->Count() ) history_->setFocus();
        } );
        connect( model_, &CommitModel::sigProgress, this, [this] { if( tabs_->currentIndex() == History ) showTab( History ); } );
        connect( history_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]( const int Value ) {
            if( Value + 3 * history_->verticalScrollBar()->pageStep() >= history_->verticalScrollBar()->maximum() ) model_->More();
        } );
        for( int At = History; At <= Recent; ++At ) {
            auto* List = list( At );
            List->picked_ = [this, At]( const int Row ) { if( !picking_ ) pickRow( Tab( At ), Row ); };
            List->opened_ = [this, At]( const int Row ) { pickRow( Tab( At ), Row ); enter( QApplication::keyboardModifiers() & Qt::ShiftModifier ); };
        }
        choices_->picked_ = [this]( const int Row ) { if( !picking_ ) pickChoice( Row ); };
        choices_->opened_ = [this]( const int Row ) { pickChoice( Row ); enter( QApplication::keyboardModifiers() & Qt::ShiftModifier ); };
        refreshSummary();
        return Form;
    }

    RowList* OpenCommitDialog::list( const int Index ) const { return Index == History ? history_ : named_.value( Index - 1 ); }
    RowList* OpenCommitDialog::visibleList() const { return !choiceCard_->isHidden() && trouble_->isVisible() ? choices_ : list( tabs_->currentIndex() ); }

    // ---- 저장소
    void OpenCommitDialog::leave()
    {
        // 다시 허용하면 고르던 커밋부터 다시 확인한다.
        if( confirmed() ) request_.current_ = confirmed()->commit_.id_;
        for( auto* Work : { names_, recent_, head_, summary_, folder_ } ) Work->Cancel();
        typeDelay_.stop(); findDelay_.stop(); busyDelay_.stop();
        { const QSignalBlocker BlockInput( input_ ), BlockFind( find_ ); input_->clear(); find_->clear(); }
        aim( std::nullopt ); clearProblem(); blob_.clear(); historyStarted_ = recentRead_ = false;
        for( auto* Model : { branchModel_, tagModel_, recentModel_ } ) { Model->Filter( {} ); Model->Set( {} ); }
        model_->Clear(); repo_.reset();
        stack_->setCurrentWidget( notice_ );
    }

    void OpenCommitDialog::openRepository()
    {
        trust_->Stop();
        notice_->ClearButtons(); notice_->Set( tr( "저장소를 읽는 중…" ), {} );
        if( !setup_ || stack_->currentWidget() != setup_ ) stack_->setCurrentWidget( notice_ );
        struct Found { Result<std::shared_ptr<Repository>> repo_; RepoPath folder_; TrustWatch::Target trust_; };
        values_ = Settings();
        open_->Run( [Request = request_, Values = values_]( const OperationContext& Context ) {
                Found Value{ OpenRepository( Request.path_, Request.repository_, Values, Context ), Request.folder_, {} };
                // 일반 폴더에서 부르면 어느 하위 폴더인지는 저장소를 연 뒤에야 안다.
                if( Value.repo_.HasValue() && Request.repository_.isEmpty() && Value.folder_.isEmpty() ) Value.folder_ = FolderInside( Value.repo_.Value()->Info(), Request.path_ );
                Value.trust_ = TrustWatch::Of( Value.repo_ );
                return Value;
            },
            [this]( const Found& Value ) {
                const auto& Opened = Value.repo_;
                trust_->Start( Value.trust_ );
                if( !Opened.HasValue() ) return explain( Opened.Failure() );
                repo_ = Opened.Value();
                const auto& Info = repo_->Info();
                if( header_ ) header_->setSubtitle( placeText( Info.name_, Info.workTree_.isEmpty() ? Info.gitDirectory_ : Info.workTree_ ) );
                request_.folder_ = Value.folder_;
                folderText_->setText( NativePath( request_.folder_ ) ); followRow_->setVisible( !request_.folder_.isEmpty() );
                stack_->setCurrentWidget( form_ ); input_->setFocus();
                loadNames(); loadRecent();
                // 처음에는 지금 보고 있는 커밋을, 없으면 지금 브랜치의 커밋을 골라 둔다. 바로 Enter 를 누를 수 있다.
                // 이력을 읽기 시작하는 일은 이 조회에만 달려 있다. 그 사이에 글을 적거나 다른 것을 골라도 취소되지 않는다.
                head_->Run( [Repo = repo_, Id = request_.current_]( const OperationContext& Context ) { return Repo->Lookup( Id.isEmpty() ? QStringLiteral( "HEAD" ) : QString::fromLatin1( Id ), Context ); }, [this]( const Result<CommitLookup>& Found ) {
                    if( Found.HasValue() && Found.Value().commit_ && !aim_.Asked() && input_->text().isEmpty() ) {
                        const auto& Id = Found.Value().commit_->id_;
                        aim( Aim{ {}, Id, {} } ); input_->setText( ShortId( Id ) ); input_->selectAll();
                        confirm( { *Found.Value().commit_, {}, {} } );
                    }
                    historyStarted_ = true; loadHistory();
                } );
            } );
    }

    void OpenCommitDialog::explain( const storage::Error& Failure )
    {
        if( !setup_ ) {
            setup_ = MakeSetupPage( stack_ ); stack_->addWidget( setup_ );
            connect( setup_, &SetupPage::sigReady, this, [this] { openRepository(); } );
            connect( setup_, &SetupPage::sigSettings, this, &OpenCommitDialog::sigSettings );
        }
        if( setup_->ShowFor( Failure, request_.path_ ) ) { stack_->setCurrentWidget( setup_ ); setup_->setFocus(); return; }
        const auto Text = Describe( Failure );
        notice_->Set( Text.title_, Text.detail_, {}, fm::ui::glyph::Warning ); stack_->setCurrentWidget( notice_ );
        connect( notice_->AddButton( tr( "다시 읽기(&R)" ) ), &QPushButton::clicked, this, [this] { openRepository(); } );
    }

    void OpenCommitDialog::loadNames()
    {
        names_->Run( [Repo = repo_]( const OperationContext& Context ) { return Repo->Refs( Context ); }, [this]( const Result<QList<Ref>>& Read ) {
            if( !Read.HasValue() ) return;
            QList<NamedCommit> BranchRows, TagRows;
            for( const auto& Item : Read.Value() ) {
                // origin/HEAD 는 다른 원격 브랜치의 별명이다.
                if( Item.kind_ == RefKind::RemoteBranch ) { hasRemote_ = true; if( Item.full_.endsWith( "/HEAD" ) ) continue; }
                NamedCommit Row{ { Item.name_, Item.target_, Item.subject_.isNull() ? QStringLiteral( "" ) : Item.subject_, Item.date_, Item.kind_ }, Item.full_, Item.name_ };
                if( Item.kind_ == RefKind::Tag ) TagRows.append( Row );
                else if( Item.kind_ == RefKind::Branch && Item.current_ ) BranchRows.prepend( Row );
                else BranchRows.append( Row );
            }
            branchModel_->Set( BranchRows ); tagModel_->Set( TagRows );
            refreshTabs(); showTab( tabs_->currentIndex() );
        } );
    }

    void OpenCommitDialog::loadRecent()
    {
        const auto Known = RepositoryRegistry::Shared().Find( repo_->Info().id_ );
        QList<NamedCommit> Rows;
        if( Known ) for( const auto& Item : Known->commits_ ) {
            std::optional<RefKind> Kind;
            if( !Item.ref_.isEmpty() ) Kind = Item.ref_.startsWith( "refs/tags/" ) ? RefKind::Tag : Item.ref_.startsWith( "refs/remotes/" ) ? RefKind::RemoteBranch : RefKind::Branch;
            Rows.append( { { Item.label_, Item.commit_, {}, Item.opened_, Kind }, Item.ref_, Item.label_.isEmpty() ? ShortId( Item.commit_ ) : Item.label_ } );
        }
        recent_->Cancel(); recentRead_ = false;
        recentModel_->Set( Rows ); refreshTabs(); showTab( tabs_->currentIndex() );
    }

    void OpenCommitDialog::readRecent()
    {
        if( recentRead_ || !recentModel_->Total() ) return;
        recentRead_ = true;
        QList<ObjectId> Ids; for( const auto& Row : recentModel_->Items() ) if( !Ids.contains( Row.choice_.commit_ ) ) Ids.append( Row.choice_.commit_ );
        recent_->Run( [Repo = repo_, Ids]( const OperationContext& Context ) { return Repo->ReadMany( Ids, Context ); }, [this]( const Result<QList<Commit>>& Read ) {
            // 읽지 못했으면 날짜와 이름만으로 둔다. 다음에 이 탭을 열 때 다시 읽는다.
            if( !Read.HasValue() ) { recentRead_ = false; return; }
            QHash<ObjectId, QString> Subjects; for( const auto& Item : Read.Value() ) Subjects.insert( Item.id_, Item.subject_ );
            QList<NamedCommit> Kept;
            for( auto Row : recentModel_->Items() ) {
                const auto Found = Subjects.constFind( Row.choice_.commit_ );
                if( Found == Subjects.constEnd() ) continue;        // 이미 없어진 커밋
                Row.choice_.subject_ = Found->isNull() ? QStringLiteral( "" ) : *Found; Kept.append( Row );
            }
            recentModel_->Set( Kept ); refreshTabs(); showTab( tabs_->currentIndex() );
        } );
    }

    LogQuery OpenCommitDialog::historyQuery() const
    {
        LogQuery Query; Query.allBranches_ = true; Query.text_ = find_->text().trimmed(); Query.contains_ = blob_;
        // 내용을 지운 커밋에는 그 내용이 없다. 넣은 커밋만 찾는다.
        Query.addedOnly_ = !blob_.isEmpty();
        return Query;
    }

    void OpenCommitDialog::loadHistory()
    {
        if( !repo_ || !historyStarted_ ) return;
        findDelay_.stop();
        const auto Query = historyQuery();
        const bool Narrow = !Query.text_.isEmpty() || !blob_.isEmpty();
        model_->Load( repo_, Query, FirstRows, !Narrow && aim_.Asked() ? aim_.Asked()->commit_ : ObjectId() );
        if( tabs_->currentIndex() == History ) showTab( History );
    }

    void OpenCommitDialog::refreshTabs()
    {
        const auto named = []( const QString& Name, const int Count ) { return Count ? QStringLiteral( "%1 %2" ).arg( Name ).arg( Count ) : Name; };
        const QStringList Items{ tr( "이력" ), named( tr( "브랜치" ), branchModel_->Total() ), named( tr( "태그" ), tagModel_->Total() ), named( tr( "최근에 연 커밋" ), recentModel_->Total() ) };
        if( tabs_->items() == Items ) return;
        const QSignalBlocker Block( tabs_ );
        const int Now = tabs_->currentIndex(); tabs_->setItems( Items ); tabs_->setCurrentIndex( Now );
    }

    void OpenCommitDialog::showTab( const int Index )
    {
        // 내용으로 좁힌 동안에는 무엇만 보이는지 찾기 칸이 알린다. 새로 찾거나 커밋을 다시 적으면 풀린다.
        find_->setPlaceholderText( Index == History && !blob_.isEmpty() ? tr( "%1 내용이 들어간 커밋" ).arg( ShortId( blob_ ) ) : Index == History ? tr( "제목, 작성자, 경로로 찾기(F)" ) : tr( "이름, 제목, 커밋 번호로 찾기(F)" ) ); find_->setAccessibleName( find_->placeholderText().remove( QStringLiteral( "(F)" ) ) );
        // 다른 탭에서 찾는 말을 바꾸고 돌아왔으면 다시 읽는다. 앞의 결과가 0건이었어도 마찬가지다.
        if( Index == History && historyStarted_ && repo_ && !model_->Asked( *repo_, historyQuery() ) && !findDelay_.isActive() ) findDelay_.start();
        if( Index == Recent ) readRecent();
        auto* List = list( Index );
        const bool Empty = !List->model()->rowCount();
        strip_->Show( Index != History || Empty || !model_->Failure() ? QString() : ( model_->Stale() ? tr( "새로 읽지 못해 앞서 읽은 이력을 보입니다 · %1" ) : tr( "이력을 끝까지 읽지 못했습니다 · %1" ) ).arg( Describe( *model_->Failure() ).title_ ) );
        nothing_->ClearButtons();
        if( Empty ) {
            QString Title, Detail;
            if( Index == History && model_->Loading() ) Title = tr( "커밋을 읽는 중…" );
            else if( Index == History && !historyStarted_ ) Title = tr( "커밋을 읽는 중…" );
            else if( Index == History && model_->Failure() ) {
                const auto Text = Describe( *model_->Failure() ); Title = Text.title_; Detail = Text.detail_;
                connect( nothing_->AddButton( tr( "다시 읽기(&R)" ) ), &QPushButton::clicked, this, [this] { loadHistory(); } );
            }
            else if( !find_->text().trimmed().isEmpty() || ( Index == History && !blob_.isEmpty() ) ) Title = tr( "찾은 것이 없습니다" );
            else Title = Index == History ? tr( "아직 커밋이 없습니다" ) : Index == Branches ? tr( "브랜치가 없습니다" ) : Index == Tags ? tr( "태그가 없습니다" ) : tr( "최근에 연 커밋이 없습니다" );
            nothing_->Set( Title, Detail );
        }
        lists_->setCurrentWidget( Empty ? static_cast<QWidget*>( nothing_ ) : List );
        syncRow( Index );
    }

    void OpenCommitDialog::syncRow( const int Index )
    {
        auto* List = list( Index );
        const auto Id = confirmed() ? confirmed()->commit_.id_ : aim_.Asked() ? aim_.Asked()->commit_ : ObjectId();
        const auto Ref = confirmed() ? confirmed()->ref_ : aim_.Asked() ? aim_.Asked()->ref_ : QByteArray();
        const auto fits = [&]( const int Row ) {
            if( Id.isEmpty() || Row < 0 ) return false;
            if( Index == History ) return model_->At( Row ).log_.commit_.id_ == Id;
            const auto& Item = static_cast<NamedModel*>( List->model() )->At( Row );
            return Item.choice_.commit_ == Id && ( Ref.isEmpty() || Item.ref_ == Ref );
        };
        if( fits( List->CurrentRow() ) ) return;
        int Row = Index == History && !Id.isEmpty() ? model_->Find( Id ) : -1;
        if( Index != History ) for( int At = 0; At < List->model()->rowCount() && Row < 0; ++At ) if( fits( At ) ) Row = At;
        const QScopedValueRollback Guard( picking_, true );
        if( Row >= 0 ) List->SelectRow( Row );
        else if( List->CurrentRow() >= 0 ) { List->clearSelection(); List->setCurrentIndex( {} ); }
    }

    // ---- 확인
    bool OpenCommitDialog::aim( std::optional<Aim> Next )
    {
        if( !aim_.Ask( std::move( Next ) ) ) return false;
        typeDelay_.stop(); busyDelay_.stop(); summary_->Cancel(); folder_->Cancel();
        opening_.reset(); wanted_.reset(); state_->hide(); files_ = changed_ = -1;
        refreshSummary(); refreshButtons();
        return true;
    }

    void OpenCommitDialog::typed()
    {
        const auto Text = input_->text().trimmed();
        aim( Text.isEmpty() ? std::nullopt : std::optional( Aim{ Text, {}, {} } ) );
        clearProblem();
        if( !blob_.isEmpty() ) { blob_.clear(); loadHistory(); }
        syncRow( tabs_->currentIndex() );
        // 앞뒤 빈칸만 바뀌었으면 이미 확인한 것이다.
        if( Text.isEmpty() || confirmed() || aim_.Reading() ) return;
        typeDelay_.start();
    }

    void OpenCommitDialog::lookup()
    {
        typeDelay_.stop();
        if( !repo_ || !aim_.Asked() || aim_.Asked()->text_.isEmpty() ) return;
        busyDelay_.start();
        aim_.Read( [Repo = repo_, Text = aim_.Asked()->text_]( const OperationContext& Context ) { return Repo->Lookup( Text, Context ); }, [this, Text = aim_.Asked()->text_]( const Result<CommitLookup>& Found ) { looked( Text, Found ); } );
    }

    void OpenCommitDialog::looked( const QString& Text, const Result<CommitLookup>& Found )
    {
        busyDelay_.stop(); state_->hide();
        using P = CommitProblem;
        if( Found.HasValue() && Found.Value().problem_ == P::None && Found.Value().commit_ ) { confirm( { *Found.Value().commit_, Found.Value().label_, Found.Value().ref_ } ); return; }
        wanted_.reset();
        if( !Found.HasValue() ) { const auto Why = Describe( Found.Failure() ); problem( ProblemBand::Tone::Danger, Why.title_, Why.detail_ ); return; }
        const auto& Value = Found.Value();
        switch( Value.problem_ ) {
        case P::Ambiguous:
            problem( ProblemBand::Tone::Warn, tr( "%1 시작하는 커밋이 %2개 있습니다" ).arg( toward( Text ) ).arg( Value.choices_.size() ), tr( "열 커밋을 고르거나 번호를 더 입력하세요." ) );
            problemChoices( Value.choices_, false );
            break;
        case P::SameNameRefs: {
            const auto has = [&]( const RefKind Kind ) { return std::ranges::any_of( Value.choices_, [Kind]( const CommitChoice& Item ) { return Item.ref_ == Kind; } ); };
            problem( ProblemBand::Tone::Warn, has( RefKind::Branch ) && has( RefKind::Tag ) ? tr( "이름이 %1인 브랜치와 태그가 모두 있습니다" ).arg( Text ) : tr( "이름이 %1인 것이 여러 개 있습니다" ).arg( Text ), tr( "어느 쪽을 열지 고르세요." ) );
            problemChoices( Value.choices_, true );
            break;
        }
        case P::NotCommit: {
            problem( ProblemBand::Tone::Danger, tr( "%1 커밋이 아니라 파일 내용입니다" ).arg( hc::ui::WithTopic( Text ) ), tr( "이 내용을 담은 커밋을 이력에서 찾아 여세요." ) );
            // 찾으려면 전체 번호가 있어야 한다. 앞부분만 적었으면 엔진이 찾아 준 것을 쓴다.
            const auto Blob = !Value.choices_.isEmpty() ? Value.choices_.first().commit_ : Text.size() == repo_->Info().idLength_ ? Text.toLatin1().toLower() : ObjectId();
            if( !Blob.isEmpty() ) connect( problemButton( tr( "이 내용이 들어간 커밋 찾기(&L)" ) ), &QPushButton::clicked, this, [this, Blob] { findContent( Blob ); } );
            break;
        }
        case P::Empty: break;
        default: {
            const auto Title = tr( "%1 커밋, 브랜치, 태그가 없습니다" ).arg( Called( Text ) );
            auto Detail = hasRemote_ ? tr( "원격에만 있을 수 있습니다." ) : tr( "이름이나 번호를 다시 확인하세요." );
            if( !Value.choices_.isEmpty() ) {
                const auto Near = Value.choices_.first();
                Detail += ' ' + ( Near.ref_ == RefKind::Tag ? tr( "가장 비슷한 태그는 %1입니다." ) : tr( "가장 비슷한 브랜치는 %1입니다." ) ).arg( Near.label_ );
                problem( ProblemBand::Tone::Danger, Title, Detail );
                connect( problemButton( tr( "%1 고르기(&V)" ).arg( QString( Near.label_ ).replace( '&', QStringLiteral( "&&" ) ) ) ), &QPushButton::clicked, this, [this, Near] { input_->setText( Near.label_ ); input_->setFocus(); typed(); lookup(); } );
            }
            else problem( ProblemBand::Tone::Danger, Title, Detail );
        }
        }
    }

    void OpenCommitDialog::confirm( const Confirmed& Value )
    {
        busyDelay_.stop();
        aim_.Set( Value ); files_ = changed_ = -1;
        // 여러 개 가운데 고른 것이면 안내와 목록을 남겨 다른 것으로 바꿀 수 있게 한다.
        if( choiceItems_.isEmpty() ) clearProblem();
        mark_->SetChecked( true );
        stateText_->setText( tr( "%1 확인됨" ).arg( ShortId( Value.commit_.id_ ) ) ); state_->show();
        syncRow( tabs_->currentIndex() );
        refreshSummary(); refreshButtons();
        summary_->Run( [Repo = repo_, Id = Value.commit_.id_]( const OperationContext& Context ) {
            // 화살표로 지나가는 커밋마다 세지 않는다.
            for( int Wait = 0; Wait < 8 && !Context.stopToken_.stop_requested(); ++Wait ) QThread::msleep( 15 );
            std::pair<int, int> Counts{ -1, -1 };
            if( Context.stopToken_.stop_requested() ) return Counts;
            if( const auto Changes = Repo->CommitChanges( Id, 0, Context ); Changes.HasValue() ) Counts.first = int( Changes.Value().size() );
            if( const auto Files = Repo->CountFiles( Id, Context ); Files.HasValue() ) Counts.second = Files.Value();
            return Counts;
        }, [this]( const std::pair<int, int> Counts ) { changed_ = Counts.first; files_ = Counts.second; refreshSummary(); } );
        if( wanted_ ) request( *std::exchange( wanted_, std::nullopt ) );
    }

    void OpenCommitDialog::pickRow( const Tab Which, const int Row )
    {
        if( Row < 0 || Row >= list( Which )->model()->rowCount() ) return;
        if( Which == History ) {
            const auto& Log = model_->At( Row ).log_;
            Confirmed Value{ Log.commit_, {}, {} };
            // 태그는 움직이지 않으므로 이름으로 삼는다. 브랜치는 곧 다른 커밋을 가리킬 수 있어 번호로만 적는다.
            for( const auto& Item : Log.refs_ ) if( Item.kind_ == RefKind::Tag ) { Value.label_ = Item.name_; Value.ref_ = Item.full_; break; }
            // 이미 확인한 줄을 다시 고른 것( 두 번 누르기 )이면 그대로 둔다.
            if( !aim( Aim{ {}, Log.commit_.id_, Value.ref_ } ) && confirmed() ) return;
            input_->setText( Value.label_.isEmpty() ? ShortId( Log.commit_.id_ ) : Value.label_ );
            clearProblem(); confirm( Value );
            return;
        }
        const auto Item = static_cast<NamedModel*>( list( Which )->model() )->At( Row );
        if( !aim( Aim{ {}, Item.choice_.commit_, Item.ref_ } ) && ( confirmed() || aim_.Reading() ) ) return;
        input_->setText( Item.name_ ); clearProblem(); busyDelay_.start();
        aim_.Read( [Repo = repo_, Id = Item.choice_.commit_]( const OperationContext& Context ) { return Repo->Read( Id, Context ); }, [this, Item]( const Result<Commit>& Read ) {
            busyDelay_.stop(); state_->hide();
            if( Read.HasValue() ) confirm( { Read.Value(), Item.choice_.label_, Item.ref_ } );
            else { const auto Why = Describe( Read.Failure() ); wanted_.reset(); problem( ProblemBand::Tone::Danger, Why.title_, Why.detail_ ); }
        } );
    }

    void OpenCommitDialog::pickChoice( const int Row )
    {
        if( Row < 0 || Row >= choiceItems_.size() ) return;
        const auto Item = choiceItems_[ Row ];
        const QByteArray Ref = !Item.ref_ ? QByteArray() : ( *Item.ref_ == RefKind::Tag ? "refs/tags/" : *Item.ref_ == RefKind::RemoteBranch ? "refs/remotes/" : "refs/heads/" ) + Item.label_.toUtf8();
        // 고르는 순간 앞 후보의 확인은 없어진다. 고른 것의 번호로 다시 읽어 확인한다. 이름은 두 가지를 가리키므로 쓰지 않는다.
        if( !aim( Aim{ {}, Item.commit_, Ref } ) && ( confirmed() || aim_.Reading() ) ) return;
        // 앞 후보를 읽지 못한 까닭은 이 후보의 것이 아니다.
        askAgain_();
        syncRow( tabs_->currentIndex() ); busyDelay_.start();
        aim_.Read( [Repo = repo_, Id = Item.commit_]( const OperationContext& Context ) { return Repo->Read( Id, Context ); }, [this, Item, Ref]( const Result<Commit>& Read ) {
            busyDelay_.stop(); state_->hide();
            if( Read.HasValue() ) { confirm( { Read.Value(), Item.ref_ ? Item.label_ : QString(), Ref } ); return; }
            // 다른 후보를 고를 수 있게 목록은 남기고 이유만 바꿔 알린다.
            const auto Why = Describe( Read.Failure() ); wanted_.reset();
            banner_->Set( ProblemBand::Tone::Danger, Why.title_, Why.detail_ );
            QAccessibleEvent Alert( banner_, QAccessible::Alert ); QAccessible::updateAccessibility( &Alert );
        } );
    }

    void OpenCommitDialog::refreshSummary()
    {
        // 안내가 떠 있으면 자리를 내준다. 없을 때는 비어 있어도 자리를 지켜 창이 출렁이지 않는다.
        card_->setVisible( trouble_->isHidden() || confirmed() );
        if( !confirmed() ) { summaryTitle_->clear(); summaryMeta_->clear(); summaryId_->clear(); return; }
        const auto& Value = confirmed()->commit_;
        summaryTitle_->setText( Subject( Value ) );
        QStringList Parts{ Value.author_, FullDate( Value.authored_ ) };
        if( changed_ >= 0 ) Parts.append( tr( "파일 %1개 변경" ).arg( QLocale().toString( changed_ ) ) );
        if( files_ >= 0 ) Parts.append( tr( "이 커밋의 전체 파일 %1개" ).arg( QLocale().toString( files_ ) ) );
        summaryMeta_->setText( Parts.join( QStringLiteral( " · " ) ) );
        summaryId_->setText( QString::fromLatin1( Value.id_ ) );
    }

    void OpenCommitDialog::refreshButtons()
    {
        const bool Ready = confirmed() && !folderAsked_;
        tab_->setEnabled( Ready ); opposite_->setEnabled( Ready );
    }

    // ---- 안내
    void OpenCommitDialog::clearProblem()
    {
        folderAsked_ = false; choiceItems_.clear(); trouble_->hide(); help_->show();
        while( troubleButtons_->count() > 1 ) { auto* Item = troubleButtons_->takeAt( 0 ); if( auto* Widget = Item->widget() ) { Widget->hide(); Widget->deleteLater(); } delete Item; }
        refreshSummary(); refreshButtons();
    }

    void OpenCommitDialog::problem( const ProblemBand::Tone Tone, const QString& Title, const QString& Detail )
    {
        clearProblem();
        askAgain_ = [this, Tone, Title, Detail] { banner_->Set( Tone, Title, Detail ); }; askAgain_();
        choiceCard_->hide(); troubleRow_->hide(); help_->hide(); trouble_->show();
        // 안내가 자리를 차지해 아래 목록이 줄었다. 고른 줄이 가려지지 않게 자리가 정해진 뒤 다시 맞춘다.
        QTimer::singleShot( 0, this, [this] { if( auto* List = list( tabs_->currentIndex() ); List && List->currentIndex().isValid() ) List->scrollTo( List->currentIndex() ); } );
        QAccessibleEvent Alert( banner_, QAccessible::Alert ); QAccessible::updateAccessibility( &Alert );
        refreshSummary(); refreshButtons();
    }

    fm::ui::Button* OpenCommitDialog::problemButton( const QString& Text )
    {
        auto* Button = new fm::ui::Button( Text, troubleRow_ ); Button->setAutoDefault( false );
        troubleButtons_->insertWidget( troubleButtons_->count() - 1, Button ); Button->show(); troubleRow_->show();
        return Button;
    }

    void OpenCommitDialog::problemChoices( const QList<CommitChoice>& Choices, const bool Kinds )
    {
        picking_ = true;
        choiceItems_ = Choices; static_cast<ChoiceModel*>( choiceModel_ )->Set( Choices, Kinds );
        // 다섯 줄까지 바로 보이고 더 있으면 스크롤한다.
        choiceCard_->setFixedHeight( 2 + qMin<int>( 5, int( Choices.size() ) ) * RowHeight( choices_ ) );
        choiceCard_->show();
        picking_ = false;
    }

    void OpenCommitDialog::missingFolder( const RepoPath& Wanted, const RepoPath& Nearest )
    {
        problem( ProblemBand::Tone::Info, tr( "%1에는 %2 폴더가 없습니다" ).arg( called(), NativePath( Wanted ) ), Nearest.isEmpty() ? tr( "맨 위 폴더를 엽니다." ) : tr( "가장 가까운 상위 폴더인 %1 엽니다." ).arg( hc::ui::WithObject( NativePath( Nearest ) ) ) );
        // 안내의 단추가 열기를 대신한다. 아래쪽 열기 단추는 막아 니모닉과 뜻이 겹치지 않게 한다.
        folderAsked_ = true; refreshButtons();
        if( !Nearest.isEmpty() ) {
            auto* Up = problemButton( tr( "%1 열기(&O)" ).arg( NativePath( Nearest ).replace( '&', QStringLiteral( "&&" ) ) ) ); Up->setRole( fm::ui::Button::Primary );
            connect( Up, &QPushButton::clicked, this, [this, Nearest] { finish( Nearest ); } );
        }
        auto* Top = problemButton( tr( "맨 위 폴더 열기(&R)" ) );
        if( Nearest.isEmpty() ) Top->setRole( fm::ui::Button::Primary );
        connect( Top, &QPushButton::clicked, this, [this] { finish( {} ); } );
        troubleButtons_->itemAt( 0 )->widget()->setFocus();
    }

    void OpenCommitDialog::findContent( const ObjectId& Blob )
    {
        clearProblem(); blob_ = Blob;
        { const QSignalBlocker Block( find_ ); find_->clear(); findDelay_.stop(); }
        for( auto* Model : { branchModel_, tagModel_, recentModel_ } ) Model->Filter( {} );
        // 앞 목록은 이 내용과 관계가 없다. 비우고 읽는 중으로 보인다.
        model_->Clear(); focusHistory_ = true; tabs_->setFocus();
        tabs_->setCurrentIndex( History ); historyStarted_ = true; loadHistory();
    }

    QString OpenCommitDialog::called() const
    {
        const auto* Value = opening_ ? &opening_->commit_ : confirmed();
        return !Value ? QString() : Value->label_.isEmpty() ? ShortId( Value->commit_.id_ ) : Value->label_;
    }

    // ---- 열기
    void OpenCommitDialog::request( const bool NewTab )
    {
        if( !repo_ || folderAsked_ ) return;
        if( !confirmed() ) {
            // 다 적고 바로 Enter 를 누른 경우. 확인되면 이어서 연다.
            if( typeDelay_.isActive() ) lookup();
            if( aim_.Reading() ) wanted_ = NewTab;
            return;
        }
        opening_ = Opening{ *confirmed(), follow_->isChecked() ? request_.folder_ : RepoPath(), NewTab };
        if( opening_->folder_.isEmpty() ) { finish( {} ); return; }
        folder_->Run( [Repo = repo_, Id = opening_->commit_.commit_.id_, Wanted = opening_->folder_]( const OperationContext& Context ) -> Result<RepoPath> {
            for( auto Path = Wanted; !Path.isEmpty(); Path = parentPath( Path ) ) {
                const auto Entry = Repo->Entry( Id, Path, Context );
                if( Entry.HasValue() ? Entry.Value().kind_ == TreeKind::Folder : false ) return Path;
                if( !Entry.HasValue() && Entry.Failure().code_ != code::PathMissing ) return Entry.Failure();
            }
            return RepoPath();
        }, [this]( const Result<RepoPath>& Found ) {
            if( !opening_ ) return;
            if( !Found.HasValue() ) { opening_.reset(); const auto Why = Describe( Found.Failure() ); problem( ProblemBand::Tone::Danger, Why.title_, Why.detail_ ); return; }
            if( Found.Value() == opening_->folder_ ) finish( Found.Value() ); else missingFolder( opening_->folder_, Found.Value() );
        } );
    }

    void OpenCommitDialog::finish( const RepoPath& Folder )
    {
        if( !opening_ ) return;
        const auto Which = std::exchange( opening_, std::nullopt );
        OpenCommitChoice Choice; Choice.at_ = { repo_->Info().id_, Which->commit_.commit_.id_, Folder, true };
        Choice.label_ = Which->commit_.label_; Choice.ref_ = Which->commit_.ref_; Choice.newTab_ = Which->newTab_;
        // 최근에 연 커밋은 실제로 연 쪽( 패널 )이 적는다. 여기서 적으면 열지 못한 것도 남는다.
        // 창을 먼저 닫는다. 받는 쪽이 패널에 포커스를 줄 수 있어야 한다.
        const auto Accepted = accepted_;
        accept();
        if( Accepted ) Accepted( Choice );
    }

    void OpenCommitDialog::enter( const bool Shift )
    {
        // 폴더가 없다는 안내에서는 첫 단추가 기본이다.
        if( folderAsked_ ) { if( auto* Button = qobject_cast<QPushButton*>( troubleButtons_->itemAt( 0 )->widget() ) ) Button->click(); return; }
        request( Shift ? !request_.preferTab_ : request_.preferTab_ );
    }

    void OpenCommitDialog::keyPressEvent( QKeyEvent* Event )
    {
        if( Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter ) {
            Event->accept();
            const auto Keys = Event->modifiers() & ~Qt::KeypadModifier;
            if( Keys & ~Qt::ShiftModifier ) return;
            const bool Shift = Keys & Qt::ShiftModifier;
            if( auto* Button = qobject_cast<QPushButton*>( focusWidget() ) ) {
                // Shift 는 어디에 있든 다른 자리에 열기다. 열기 단추에 포커스가 있다고 뜻이 달라지지 않는다.
                if( Shift && ( Button == tab_ || Button == opposite_ ) ) enter( true ); else Button->click();
                return;
            }
            if( stack_->currentWidget() == form_ ) enter( Shift );
            return;
        }
        QDialog::keyPressEvent( Event );
    }

    bool OpenCommitDialog::composing( QEvent* Event )
    {
        if( Event->type() == QEvent::InputMethod ) {
            const bool Now = !static_cast<QInputMethodEvent*>( Event )->preeditString().isEmpty();
            if( std::exchange( preedit_, Now ) && !Now ) committed_.start();
            return false;
        }
        if( Event->type() != QEvent::KeyPress ) return false;
        const auto* Key = static_cast<QKeyEvent*>( Event );
        if( Key->key() != Qt::Key_Return && Key->key() != Qt::Key_Enter ) return false;
        // 한글 입력기는 조합을 끝낸 Return 을 글자 바로 뒤에 한 번 더 보낸다. 그것은 조합을 끝내는 일만 한다.
        if( preedit_ ) { QGuiApplication::inputMethod()->commit(); return true; }
        return committed_.isValid() && std::exchange( committed_, QElapsedTimer() ).elapsed() < 50;
    }

    bool OpenCommitDialog::eventFilter( QObject* Object, QEvent* Event )
    {
        if( ( Object == input_ || Object == find_ ) && composing( Event ) ) return true;
        // 찾기 칸은 Return 을 스스로 받고 끝낸다. 찾으면서 고른 커밋을 바로 열 수 있게 창의 열기로 보낸다.
        if( Object == find_ && Event->type() == QEvent::KeyPress ) {
            auto* Key = static_cast<QKeyEvent*>( Event );
            if( Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter ) { keyPressEvent( Key ); return true; }
        }
        if( Object == input_ && Event->type() == QEvent::KeyPress ) {
            // 입력 칸에 있는 채로 아래 목록을 옮긴다.
            const auto* Key = static_cast<QKeyEvent*>( Event );
            const bool Move = Key->key() == Qt::Key_Down || Key->key() == Qt::Key_Up || Key->key() == Qt::Key_PageDown || Key->key() == Qt::Key_PageUp;
            if( Move && Key->modifiers() == Qt::NoModifier ) {
                auto* List = visibleList();
                const int Count = List ? List->model()->rowCount() : 0;
                if( !Count ) return true;
                if( List->CurrentRow() < 0 ) List->SelectRow( 0 ); else QApplication::sendEvent( List, Event );
                return true;
            }
        }
        return QDialog::eventFilter( Object, Event );
    }

    bool OpenCommitDialog::event( QEvent* Event )
    {
        const bool Result = QDialog::event( Event );
        // 준비 화면의 '설정 열기'로 나갔다가 설정을 바꾸고 돌아왔다. 이력 탭과 같이 스스로 다시 읽는다.
        if( Event->type() == QEvent::WindowActivate && setup_ && stack_->currentWidget() == setup_ && values_ != Settings() ) openRepository();
        return Result;
    }

    void OpenCommitDialog::closeEvent( QCloseEvent* Event ) { QDialog::closeEvent( Event ); }

    void OpenCommitDialog::done( const int Result )
    {
        // 창이 지워질 때까지 기다리지 않고 하던 조회를 모두 멈춘다.
        for( auto* Work : { open_, names_, recent_, head_, summary_, folder_ } ) Work->Cancel();
        trust_->Stop(); aim_.Drop();
        typeDelay_.stop(); findDelay_.stop(); busyDelay_.stop(); model_->Clear();
        QDialog::done( Result );
    }

    void OpenCommit( QWidget* Parent, const OpenCommitRequest& Request, std::function<void( const OpenCommitChoice& )> Accepted, std::function<void()> ShowSettings )
    {
        auto* Dialog = new OpenCommitDialog( Request, std::move( Accepted ), Parent );
        if( ShowSettings ) QObject::connect( Dialog, &OpenCommitDialog::sigSettings, Dialog, std::move( ShowSettings ) );
        Dialog->setAttribute( Qt::WA_DeleteOnClose );
        Dialog->open();
    }
}
