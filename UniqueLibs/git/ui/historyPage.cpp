#include "stdafx.h"
#include "historyPage.hpp"

/// 모듈

/// UIs
#include "gitErrorText.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/SettingsWidgets.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QClipboard>
#include <QDir>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QScrollBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    using C = CommitModel::Column;

    namespace
    {
        // 처음에 읽는 커밋 수. 보통 저장소는 여기서 끝나고, 더 길면 끝 가까이 스크롤할 때 이어 읽는다.
        constexpr int FirstRows = 20000;

        // 흐름 · 제목 · 작성자 · 날짜 · 커밋, 그리고 파일 · 바뀐 종류 · 바뀐 줄. 0 은 남는 폭을 채운다.
        const QList<int> CommitColumns{ 87, 0, 80, 136, 89 }, FileColumns{ 0, 96, 113 };

        ObjectId parentOf( const Commit& Value, const int At ) { return Value.parents_.value( At ); }
    }

    HistoryPage::HistoryPage( const QString& Path, QWidget* Parent ) : PageBase( Parent ), answer_( this ), branchWork_( new Latest( this ) )
    {
        build();
        openLater( Path, {} );
    }

    void HistoryPage::build()
    {
        auto* Layout = new QVBoxLayout( body() ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 0 );
        // 패널은 240까지 좁아진다. 도구 줄은 자리가 모자라면 다음 줄로 넘긴다.
        auto* Top = new QHBoxLayout; Top->setContentsMargins( 8, 8, 8, 8 ); Top->setSpacing( 8 );
        branch_ = new NamePlate( body() ); branch_->setObjectName( QStringLiteral( "hc.git.history.branch" ) );
        name_ = new fm::ui::Label( QString(), fm::ui::Label::Meta, body() ); name_->setElideMode( Qt::ElideRight ); name_->setTextFormat( Qt::PlainText );
        auto* Menu = new fm::ui::Menu( this );
        auto* More = new fm::ui::Button( body() ); MakeSmall( More ); More->setGlyph( fm::ui::glyph::More ); More->setAccessibleName( tr( "저장소 메뉴" ) ); More->setToolTip( More->accessibleName() ); More->setFixedWidth( 24 );
        auto* Reread = Menu->addAction( fm::ui::glyph::Refresh, tr( "다시 읽기(&R)" ) );
        connect( Reread, &QAction::triggered, this, [this] { Refresh(); } );
        connect( Menu, &QMenu::aboutToShow, Reread, [Reread] { Reread->setShortcut( KeyFor( QStringLiteral( "hc.navigate.refresh" ) ) ); } );
        Menu->addSeparator();
        connect( Menu->addAction( fm::ui::glyph::None, tr( "Git 설정(&O)…" ) ), &QAction::triggered, this, &Page::sigSettings );
        connect( More, &QPushButton::clicked, this, [More, Menu] { Menu->popup( More->mapToGlobal( QPoint( 0, More->height() ) ) ); } );
        Top->addWidget( branch_ ); Top->addWidget( name_, 1 ); Top->addWidget( More );
        Layout->addLayout( Top );

        auto* Filters = WrapRow(); Filters->setContentsMargins( 8, 0, 8, 8 );
        scope_ = new fm::ui::SegmentedControl( { tr( "지금 브랜치" ), tr( "모든 브랜치" ) }, body() );
        scope_->setSegmentSize( fm::ui::SegmentedControl::Compact ); scope_->setSingleTabStop( true ); scope_->setCurrentIndex( 1 ); scope_->setAccessibleName( tr( "볼 브랜치" ) );
        find_ = new fm::ui::SearchField( body() ); find_->setObjectName( QStringLiteral( "hc.git.history.find" ) );
        find_->setPlaceholderText( tr( "제목, 작성자, 커밋 번호로 찾기" ) ); find_->setAccessibleName( find_->placeholderText() ); find_->setClearButtonEnabled( true ); find_->setFixedHeight( 24 ); UseBodyFont( find_ );
        narrowButton_ = new fm::ui::Button( body() ); narrowButton_->setObjectName( QStringLiteral( "hc.git.history.path" ) );
        paths_ = new fm::ui::Menu( this ); MakeSmallMenu( narrowButton_, paths_ );
        connect( paths_, &QMenu::aboutToShow, this, [this] { fillPathMenu(); } );
        Filters->addWidget( scope_, 0, 0 ); Filters->addWidget( find_, 1, 1, 160 ); Filters->addWidget( narrowButton_, 0, 0 );
        Layout->addLayout( Filters );
        strip_ = new StaleStrip( body() ); strip_->setObjectName( QStringLiteral( "hc.git.history.stale" ) ); Layout->addWidget( strip_ );
        connect( strip_, &StaleStrip::sigRetry, this, [this] { Refresh(); } );

        split_ = new QSplitter( Qt::Vertical, body() ); split_->setChildrenCollapsible( false ); split_->setHandleWidth( 1 );
        Layout->addWidget( split_, 1 );
        listStack_ = new QStackedWidget( split_ );
        commits_ = new RowList( 8, listStack_ ); commits_->setObjectName( QStringLiteral( "hc.git.history.commits" ) ); commits_->setAccessibleName( tr( "커밋" ) );
        model_ = new CommitModel( { C::Flow, C::Title, C::Author, C::Date, C::Id }, this );
        commits_->setModel( model_ );
        delegate_ = new CommitDelegate( commits_, model_ ); commits_->setItemDelegate( delegate_ );
        commits_->SetColumns( CommitColumns, 1 ); commits_->SetOptional( { 2, 3, 4 } );
        empty_ = new Notice( listStack_ ); empty_->setObjectName( QStringLiteral( "hc.git.history.empty" ) );
        listStack_->addWidget( commits_ ); listStack_->addWidget( empty_ );

        auto* Lower = new QWidget( split_ );
        auto* LowerLayout = new QVBoxLayout( Lower ); LowerLayout->setContentsMargins( 0, 0, 0, 0 ); LowerLayout->setSpacing( 0 );
        auto* Detail = new Strip( Token::Win, Qt::TopEdge | Qt::BottomEdge, Lower ); Detail->setObjectName( QStringLiteral( "hc.git.history.detail" ) );
        auto* DetailLayout = new QVBoxLayout( Detail ); DetailLayout->setContentsMargins( 16, 9, 16, 7 ); DetailLayout->setSpacing( 3 );
        auto* First = WrapRow();
        subject_ = new fm::ui::Label( QString(), fm::ui::Label::Heading, Detail ); subject_->setElideMode( Qt::ElideRight ); subject_->setTextFormat( Qt::PlainText );
        parents_ = new fm::ui::SegmentedControl( Detail ); parents_->setSegmentSize( fm::ui::SegmentedControl::Compact ); parents_->setSingleTabStop( true ); parents_->setAccessibleName( tr( "비교할 부모" ) );
        parentButton_ = new fm::ui::Button( Detail ); parentButton_->setObjectName( QStringLiteral( "hc.git.history.parent" ) );
        parentMenu_ = new fm::ui::Menu( this ); MakeSmallMenu( parentButton_, parentMenu_ );
        openButton_ = new fm::ui::Button( tr( "이 커밋을 폴더로 열기(&H)" ), Detail ); MakeSmall( openButton_ ); openButton_->setIcon( PictureIcon( Picture::Commit, openButton_ ) );
        openButton_->setObjectName( QStringLiteral( "hc.git.history.open" ) );
        moreButton_ = new fm::ui::Button( tr( "더 보기(&M)" ), Detail ); MakeSmall( moreButton_ ); moreButton_->setGlyph( fm::ui::glyph::More );
        First->addWidget( subject_, 1, 1, 160 ); for( QWidget* Item : std::initializer_list<QWidget*>{ parents_, parentButton_, openButton_, moreButton_ } ) First->addWidget( Item, 0, 0 );
        meta_ = new fm::ui::Label( QString(), fm::ui::Label::Meta, Detail ); meta_->setElideMode( Qt::ElideRight ); meta_->setTextFormat( Qt::PlainText );
        DetailLayout->addLayout( First ); DetailLayout->addWidget( meta_ );
        LowerLayout->addWidget( Detail );
        files_ = new RowList( 16, Lower ); files_->setObjectName( QStringLiteral( "hc.git.history.files" ) ); files_->setAccessibleName( tr( "바뀐 파일" ) );
        changes_ = new ChangeModel( this ); files_->setModel( changes_ ); files_->SetColumns( FileColumns, 0 ); files_->SetOptional( { 2, 1 } );
        LowerLayout->addWidget( files_, 1 );
        split_->addWidget( listStack_ ); split_->addWidget( Lower );
        split_->setStretchFactor( 0, 3 ); split_->setStretchFactor( 1, 2 );
        setTabOrder( { More, scope_, find_, narrowButton_, commits_, parents_, parentButton_, openButton_, moreButton_, files_ } );
        setFocusProxy( commits_ );

        findDelay_.setSingleShot( true ); findDelay_.setInterval( 300 );
        pickDelay_.setSingleShot( true ); pickDelay_.setInterval( 60 );
        connect( &findDelay_, &QTimer::timeout, this, [this] { query( wanted(), false ); } );
        connect( &pickDelay_, &QTimer::timeout, this, [this] { loadChanges(); } );
        connect( find_, &QLineEdit::textChanged, &findDelay_, qOverload<>( &QTimer::start ) );
        connect( find_, &QLineEdit::returnPressed, this, [this] { if( findDelay_.isActive() ) { findDelay_.stop(); query( {}, false ); } commits_->setFocus(); } );
        connect( scope_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this] { if( repo() ) query( wanted(), false ); } );
        model_->chosen_ = [this] { const auto* Now = commit(); return moved_ && Now ? Now->log_.commit_.id_ : keep_; };
        // 읽는 동안 사용자가 다른 줄을 골랐으면 그 줄을 지킨다.
        connect( model_, &CommitModel::sigReplacing, this, [this] {
            const auto* Now = commit();
            if( !moved_ || !Now ) return;
            keep_ = Now->log_.commit_.id_; row_ = commits_->CurrentRow(); offset_ = row_ - commits_->verticalScrollBar()->value(); expect_ = false;
        } );
        connect( model_, &CommitModel::sigReplaced, this, [this] { replaced(); } );
        connect( model_, &CommitModel::sigProgress, this, [this] { progressed(); } );
        connect( commits_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]( const int Value ) {
            if( Value + 4 * commits_->verticalScrollBar()->pageStep() >= commits_->verticalScrollBar()->maximum() ) model_->More();
        } );
        connect( openButton_, &QPushButton::clicked, this, [this] { openFolder( Settings()[ "openIn" ] == "tab" ); } );
        connect( moreButton_, &QPushButton::clicked, this, [this] {
            auto* Items = new fm::ui::Menu( this ); Items->setAttribute( Qt::WA_DeleteOnClose ); fillCommitMenu( Items, false );
            Items->popup( moreButton_->mapToGlobal( QPoint( 0, moreButton_->height() ) ) );
        } );
        connect( parents_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this]( const int Index ) { if( Index >= 0 ) setParent( Index ); } );

        commits_->picked_ = [this]( int ) { if( !placing_ ) { moved_ = true; seeking_ = lost_ = false; } picked(); };
        commits_->opened_ = [this]( int ) { files_->setFocus(); if( files_->CurrentRow() < 0 ) files_->SelectRow( 0 ); };
        commits_->menu_ = [this]( const int Row, const QPoint& At ) {
            commits_->SelectRow( Row );
            auto* Items = new fm::ui::Menu( this ); Items->setAttribute( Qt::WA_DeleteOnClose ); fillCommitMenu( Items, true ); Items->popup( At );
        };
        files_->picked_ = [this]( int ) { if( !placing_ ) emit sigSelectionChanged(); };
        files_->opened_ = [this]( int ) { if( const auto Diff = CurrentDiff() ) emit sigPreview( *Diff ); };
        files_->menu_ = [this]( const int Row, const QPoint& At ) { files_->SelectRow( Row ); fileMenu( At ); };
        refreshPath(); refreshDetail();
    }

    // ---- 읽기
    void HistoryPage::opened()
    {
        name_->setText( repo()->Info().name_ );
        refreshBranch();
        query( keep_, !keep_.isEmpty() );
    }

    void HistoryPage::reload()
    {
        // 고른 커밋이 화면에서 있던 높이를 기억한다. 위에 새 커밋이 생겨도 보던 곳이 움직이지 않는다.
        const auto* Now = commit();
        totals_ = { -1, -1 };
        offset_ = Now && !seeking_ ? commits_->CurrentRow() - commits_->verticalScrollBar()->value() : -1;
        refreshBranch();
        // 바뀐 파일은 커밋이 같으면 달라지지 않는다. 읽지 못했던 것만 다시 읽는다.
        if( answer_.Get() && !answer_.Get()->HasValue() ) { answer_.Drop(); pickDelay_.start(); }
        query( wanted(), expect_ || !seeking_ );
    }

    void HistoryPage::leave()
    {
        if( commit() && !seeking_ ) { keep_ = wanted(); row_ = commits_->CurrentRow(); }
        if( change() ) keepFile_ = PathOf( *change() );
        totals_ = { -1, -1 }; findDelay_.stop(); branchWork_->Cancel();
        // 목록이 비면 고른 것도 없어져 아래 목록과 반대쪽 빠른 보기까지 빈다.
        model_->Clear();
    }

    void HistoryPage::query( const ObjectId& Keep, const bool Expect )
    {
        if( !repo() ) return;
        findDelay_.stop();
        if( const auto* Now = commit(); Now && Now->log_.commit_.id_ == Keep ) row_ = commits_->CurrentRow();
        keep_ = Keep; expect_ = Expect; moved_ = seeking_ = lost_ = false;
        LogQuery Query; Query.allBranches_ = scope_->currentIndex() == 1; Query.text_ = find_->text().trimmed(); Query.path_ = narrow_;
        // 찾는 말이나 경로를 바꾼 때에는 고른 커밋이 결과에 없을 수 있다. 나올 때까지 기다리지 않고, 뒤에 나오면 그때 고른다.
        const bool Narrow = !Query.text_.isEmpty() || !Query.path_.isEmpty();
        model_->Load( repo(), Query, qMax( FirstRows, row_ + FirstRows / 2 ), Narrow && !Expect ? ObjectId() : Keep );
        emit sigChanged();
    }

    void HistoryPage::refreshBranch()
    {
        const auto Folder = repo()->Info().workTree_.isEmpty() ? repo()->Info().gitDirectory_ : repo()->Info().workTree_;
        branchWork_->Run( [Folder]( const OperationContext& ) {
            // 이미 연 저장소이므로 네트워크에 있어도 읽는다. 자동으로 찾을 때의 제한은 여기에 해당하지 않는다.
            const auto Found = FindCandidate( Folder, true ); return Found ? ReadHeadLabel( *Found, true ) : std::optional<HeadLabel>();
        }, [this]( const std::optional<HeadLabel>& Head ) {
            branch_->Set( fm::style::menuIcon( u"branch", branch_ ), !Head ? tr( "브랜치 없음" ) : Head->detached_ ? tr( "%1 (브랜치 아님)" ).arg( Head->text_ ) : Head->text_ );
        } );
    }

    void HistoryPage::noteTotal()
    {
        if( model_->Complete() && !model_->Plain() && !model_->Loading() && !model_->Stale() ) totals_[ size_t( scope_->currentIndex() == 1 ) ] = model_->Count();
    }

    void HistoryPage::place( const int Row, const int Offset )
    {
        const QScopedValueRollback Guard( placing_, true );
        commits_->SelectRow( Row, Offset < 0 );
        if( Offset >= 0 ) commits_->verticalScrollBar()->setValue( Row - Offset );
        else if( Row > 0 ) commits_->scrollTo( model_->index( Row, 0 ), QAbstractItemView::PositionAtCenter );
    }

    void HistoryPage::refreshList()
    {
        const bool Empty = !model_->Count(), Mine = HoldsFocus( listStack_ );
        empty_->ClearButtons();
        if( Empty && model_->Failure() ) {
            const auto Text = Describe( *model_->Failure() );
            empty_->Set( Text.title_, Text.detail_, {}, fm::ui::glyph::Warning );
            connect( empty_->AddButton( tr( "다시 읽기(&R)" ) ), &QPushButton::clicked, this, [this] { Refresh(); } );
        } else if( Empty ) {
            const bool Narrow = model_->Plain();
            empty_->Set( Narrow ? tr( "찾은 커밋이 없습니다" ) : tr( "아직 커밋이 없습니다" ), Narrow ? tr( "찾는 말이나 경로를 바꿔 보세요." ) : QString() );
        }
        listStack_->setCurrentWidget( Empty ? static_cast<QWidget*>( empty_ ) : commits_ );
        if( bodyShown() ) refreshFocus( Mine );
        if( Empty ) strip_->Show( {} );
        else if( model_->Stale() ) strip_->Show( tr( "새로 읽지 못해 앞서 읽은 이력을 보입니다 · %1" ).arg( Describe( *model_->Failure() ).title_ ) );
        else if( model_->Failure() ) strip_->Show( tr( "이력을 끝까지 읽지 못했습니다 · %1" ).arg( Describe( *model_->Failure() ).title_ ) );
        else strip_->Show( lost_ ? tr( "보던 커밋 %1이 이 이력에 없어 맨 위 커밋을 골랐습니다" ).arg( ShortId( keep_ ) ) : QString(), false );
    }

    void HistoryPage::replaced()
    {
        noteTotal();
        if( !fitted_ && model_->Count() ) {
            // 차선이 많은 저장소는 첫 화면을 보고 칸과 간격을 정한다. 읽는 동안 폭이 움직이지 않게 한 번만 한다.
            fitted_ = true;
            const int Lanes = model_->Lanes( 300 );
            delegate_->look_.spacing_ = Lanes > 6 ? 12 : 20;
            if( columns_.isEmpty() ) commits_->SetColumns( { qBound( 87, 32 + ( Lanes - 1 ) * delegate_->look_.spacing_, 260 ), 0, 80, 136, 89 }, 1 );
        }
        const int Kept = model_->Find( keep_ ), Offset = std::exchange( offset_, -1 );
        // 첫 묶음에 없으면 맨 위를 골라 두고, 뒤에 오는 묶음에서 나오면 그때 옮긴다. 읽기를 한도에서 멈춘 것은 이력이 끝난 것이 아니므로 사라졌다고 말하지 않는다.
        seeking_ = Kept < 0 && !keep_.isEmpty() && !model_->Complete();
        lost_ = Kept < 0 && expect_ && !seeking_ && !keep_.isEmpty();
        // 목록이 나타나며 포커스를 받으면 Qt가 첫 줄을 고른다. 사용자가 고른 것이 아니므로 찾기를 멈추지 않는다.
        { const QScopedValueRollback Guard( placing_, true ); refreshList(); }
        if( !model_->Count() ) {
            // 조건을 풀면 보던 커밋으로 돌아갈 수 있게 번호는 남긴다. 결과가 비었으면 아래 목록과 미리 보기도 비운다.
            ask(); return;
        }
        // 되살린 부모와 파일은 그 커밋의 것이다. 다른 줄을 대신 골랐으면 쓰지 않는다.
        if( Kept < 0 ) { parent_ = 0; keepFile_.clear(); }
        place( qMax( 0, Kept ), Kept < 0 ? -1 : Offset );
        picked();
    }

    void HistoryPage::progressed()
    {
        noteTotal();
        if( seeking_ ) {
            if( const int Row = model_->Find( keep_ ); Row >= 0 ) { seeking_ = false; place( Row, -1 ); }
            else if( model_->Complete() ) { seeking_ = false; lost_ = expect_; }
        }
        refreshList();
        // 원격 브랜치가 뒤에 나오면 올렸는지를 그때 안다.
        if( commit() ) refreshDetail();
        emit sigChanged();
        caughtUp();
    }

    void HistoryPage::picked()
    {
        const auto* Now = commit();
        // 되살린 부모 번호는 그 커밋을 처음 고를 때까지만 쓴다.
        if( Now && answer_.Asked() && answer_.Asked()->commit_ != Now->log_.commit_.id_ ) { parent_ = 0; keepFile_.clear(); }
        if( Now && parent_ >= Now->log_.commit_.parents_.size() ) parent_ = 0;
        ask();
    }

    void HistoryPage::ask()
    {
        std::optional<Asked> Wanted;
        if( const auto* Now = commit(); Now && repo() ) Wanted = Asked{ repo()->Info().id_, Now->log_.commit_.id_, parent_ };
        const bool Changed = answer_.Ask( Wanted );
        if( Changed ) {
            changes_->Set( std::nullopt );
            // 화살표를 누른 채 지나가는 커밋마다 읽지 않는다.
            if( Wanted ) pickDelay_.start(); else pickDelay_.stop();
        }
        refreshDetail();
        emit sigChanged();
        if( Changed ) emit sigSelectionChanged();
    }

    void HistoryPage::setParent( const int At )
    {
        if( At == parent_ ) return;
        // 보던 파일을 새 부모와의 목록에서도 찾는다. 부모를 바꾼 뒤에는 지금 목록이 답이 아니게 되므로 먼저 적어 둔다.
        if( change() ) keepFile_ = PathOf( *change() );
        parent_ = At; ask();
    }

    void HistoryPage::loadChanges()
    {
        if( !answer_.Asked() || !repo() ) return;
        answer_.Read( [Repo = repo(), Key = *answer_.Asked()]( const OperationContext& Context ) { return Repo->CommitChanges( Key.commit_, Key.parent_, Context ); }, [this]( Result<QList<Change>> Read ) { answer_.Set( std::move( Read ) ); changesArrived(); } );
    }

    void HistoryPage::changesArrived()
    {
        const auto& Read = *answer_.Get();
        {
            // 줄을 고르는 것까지가 한 번의 변화다. 알림은 아래에서 한 번만 낸다.
            const QScopedValueRollback Guard( placing_, true );
            changes_->Set( Read.HasValue() ? std::optional( Read.Value() ) : std::nullopt );
            const int Row = changes_->Find( std::exchange( keepFile_, RepoPath() ) );
            if( changes_->Count() ) files_->SelectRow( qMax( 0, Row ) );
        }
        refreshDetail();
        emit sigChanged(); emit sigSelectionChanged();
    }

    void HistoryPage::refreshDetail()
    {
        const auto* Now = commit();
        for( auto* Button : { openButton_, moreButton_ } ) Button->setEnabled( Now );
        if( !Now ) { subject_->clear(); meta_->clear(); parents_->hide(); parentButton_->hide(); return; }
        const auto& Value = Now->log_.commit_;
        subject_->setText( Subject( Value ) );
        QStringList Parts{ ShortId( Value.id_ ), Value.author_, FullDate( Value.authored_ ) };
        if( !model_->Plain() && scope_->currentIndex() == 1 && model_->HasRemote() && !Now->pushed_ ) Parts.append( tr( "아직 올리지 않음" ) );
        QStringList Ids; for( const auto& Parent : Value.parents_ ) Ids.append( ShortId( Parent ) );
        Parts.append( Ids.isEmpty() ? tr( "첫 커밋" ) : tr( "부모 %1" ).arg( Ids.join( QStringLiteral( ", " ) ) ) );
        if( const auto* Read = answer_.Get(); Read && !Read->HasValue() ) Parts.append( Describe( Read->Failure() ).title_ );
        meta_->setText( Parts.join( QStringLiteral( " · " ) ) );

        // 병합 커밋은 어느 부모와 견준 것인지 고른다. 부모가 많으면 메뉴로 바꾼다.
        const int Count = int( Ids.size() );
        parents_->setVisible( Count > 1 && Count < 4 ); parentButton_->setVisible( Count >= 4 );
        if( Count > 1 && Count < 4 ) {
            QStringList Items; for( const auto& Id : Ids ) Items.append( tr( "부모 %1" ).arg( Id ) );
            const QSignalBlocker Block( parents_ );
            if( parents_->items() != Items ) parents_->setItems( Items );
            parents_->setCurrentIndex( parent_ );
        }
        else if( Count >= 4 ) {
            SetMenuText( parentButton_, tr( "부모 %1" ).arg( Ids.value( parent_ ) ) );
            parentMenu_->clear();
            for( int At = 0; At < Count; ++At ) {
                auto* Item = parentMenu_->addAction( tr( "부모 %1" ).arg( Ids[ At ] ) ); Item->setCheckable( true ); Item->setChecked( At == parent_ );
                connect( Item, &QAction::triggered, this, [this, At, Commit = Value.id_] { if( commit() && commit()->log_.commit_.id_ == Commit ) setParent( At ); } );
            }
        }
    }

    // ---- 경로로 좁히기
    void HistoryPage::refreshPath()
    {
        const auto Name = DisplayPath( narrow_ );
        SetMenuText( narrowButton_, tr( "경로: %1" ).arg( narrow_.isEmpty() ? tr( "전체" ) : narrowButton_->fontMetrics().elidedText( Name, Qt::ElideMiddle, 220 ).replace( '&', QStringLiteral( "&&" ) ) ) );
        narrowButton_->setToolTip( Name );
    }

    void HistoryPage::setNarrow( const RepoPath& Path )
    {
        if( narrow_ == Path ) return;
        narrow_ = Path; refreshPath();
        query( wanted(), false );
    }

    void HistoryPage::fillPathMenu()
    {
        auto* Menu = paths_; Menu->clear();
        const auto add = [&]( const QString& Text, const RepoPath& Path ) {
            auto* Item = Menu->addAction( Text ); Item->setCheckable( true ); Item->setChecked( Path == narrow_ );
            connect( Item, &QAction::triggered, this, [this, Path] { setNarrow( Path ); } );
        };
        const auto shown = []( const RepoPath& Path ) { return DisplayPath( Path ).replace( '&', QStringLiteral( "&&" ) ); };
        add( tr( "전체(&A)" ), {} );
        // 이력을 연 폴더, 고른 파일과 그 폴더를 바로 고를 수 있게 한다.
        QList<RepoPath> Offered;
        if( !innerFolder().isEmpty() ) Offered.append( innerFolder() );
        if( const auto* File = change() ) {
            const auto Path = PathOf( *File );
            if( const auto Slash = Path.lastIndexOf( '/' ); Slash > 0 && !Offered.contains( Path.left( Slash ) ) ) Offered.append( Path.left( Slash ) );
            Offered.append( Path );
        }
        if( !narrow_.isEmpty() && !Offered.contains( narrow_ ) ) Offered.append( narrow_ );
        if( !Offered.isEmpty() ) Menu->addSeparator();
        for( const auto& Path : Offered ) add( shown( Path ), Path );
        Menu->addSeparator();
        connect( Menu->addAction( tr( "경로 입력(&P)…" ) ), &QAction::triggered, this, [this] {
            bool Ok = false;
            auto Text = hc::ui::InputDialog::getText( this, tr( "경로로 좁히기" ), tr( "저장소 안의 폴더나 파일(&P)" ), QLineEdit::Normal, DisplayPath( narrow_ ), &Ok ).trimmed().replace( '\\', '/' );
            while( Text.startsWith( '/' ) ) Text.remove( 0, 1 );
            while( Text.endsWith( '/' ) ) Text.chop( 1 );
            if( Ok ) setNarrow( Text.toUtf8() );
        } );
    }

    // ---- 고른 것
    const CommitRow* HistoryPage::commit() const
    {
        const int Row = commits_->CurrentRow();
        return Row >= 0 && Row < model_->Count() ? &model_->At( Row ) : nullptr;
    }

    ObjectId HistoryPage::wanted() const { return commit() && !seeking_ ? commit()->log_.commit_.id_ : keep_; }

    const Change* HistoryPage::change() const
    {
        const auto* Now = commit(); const auto* Read = answer_.Get();
        const int Row = files_->CurrentRow();
        // 저장소 · 커밋 · 부모가 모두 지금 고른 것일 때만 아래 목록을 쓴다.
        return Now && repo() && Read && Read->HasValue() && answer_.Asked() == Asked{ repo()->Info().id_, Now->log_.commit_.id_, parent_ } && Row >= 0 && Row < changes_->Count() ? &changes_->At( Row ) : nullptr;
    }

    DiffSide HistoryPage::side( const Change& Value, const bool New ) const
    {
        const auto& Now = commit()->log_;
        DiffSide Result;
        const auto& Path = New ? Value.newPath_ : Value.oldPath_;
        Result.commit_ = New ? Now.commit_.id_ : parentOf( Now.commit_, parent_ );
        if( Path.isEmpty() || Result.commit_.isEmpty() ) { Result.commit_.clear(); return Result; }
        Result.kind_ = DiffSide::Kind::Commit; Result.path_ = Path; Result.label_ = ShortId( Result.commit_ );
        const int Row = New ? commits_->CurrentRow() : model_->Find( Result.commit_ );
        if( Row >= 0 ) for( const auto& Item : model_->At( Row ).log_.refs_ ) if( Item.kind_ == RefKind::Tag ) { Result.label_ = Item.name_; break; }
        return Result;
    }

    std::pair<ObjectId, RepoPath> HistoryPage::content( const Change& Value ) const
    {
        const auto& Now = commit()->log_.commit_;
        return Value.newPath_.isEmpty() ? std::pair{ parentOf( Now, parent_ ), Value.oldPath_ } : std::pair{ Now.id_, Value.newPath_ };
    }

    std::optional<DiffRequest> HistoryPage::CurrentDiff() const
    {
        const auto* File = change();
        if( !File || !repo() ) return {};
        return DiffRequest{ repo()->Info().id_, side( *File, false ), side( *File, true ) };
    }

    void HistoryPage::changeWithCurrent()
    {
        const auto* File = change();
        if( !File ) return;
        const auto [Commit, Path] = content( *File );
        auto Old = side( *File, !File->newPath_.isEmpty() );
        emit sigCompare( { repo()->Info().id_, Old, { DiffSide::Kind::WorkFile, {}, Path, tr( "현재" ) } } );
    }

    bool HistoryPage::filesFocused() const { return files_->hasFocus(); }

    void HistoryPage::openFolder( const bool NewTab )
    {
        const auto* Now = commit();
        if( !Now || !repo() ) return;
        OpenCommitChoice Choice;
        Choice.at_ = { repo()->Info().id_, Now->log_.commit_.id_, {}, true }; Choice.newTab_ = NewTab;
        // 태그는 움직이지 않으므로 이름으로 삼는다. 브랜치는 곧 다른 커밋을 가리킬 수 있어 번호로만 연다.
        for( const auto& Item : Now->log_.refs_ ) if( Item.kind_ == RefKind::Tag ) { Choice.label_ = Item.name_; Choice.ref_ = Item.full_; break; }
        emit sigOpenCommit( Choice );
    }

    void HistoryPage::copyId()
    {
        if( const auto* Now = commit() ) QGuiApplication::clipboard()->setText( QString::fromLatin1( Now->log_.commit_.id_ ) );
    }

    // ---- 메뉴
    void HistoryPage::fillCommitMenu( fm::ui::Menu* Menu, const bool WithOpen )
    {
        if( WithOpen ) connect( Menu->addAction( PictureIcon( Picture::Commit, this ), tr( "이 커밋을 폴더로 열기(&H)" ), KeyFor( QStringLiteral( "hc.git.openCommit" ) ) ), &QAction::triggered, this, [this] { openFolder( Settings()[ "openIn" ] == "tab" ); } );
        const bool Tab = Settings()[ "openIn" ] == "tab";
        connect( Menu->addAction( Tab ? tr( "반대편 패널에 열기(&T)" ) : tr( "이 패널의 새 탭에 열기(&T)" ) ), &QAction::triggered, this, [this, Tab] { openFolder( !Tab ); } );
        Menu->addSeparator();
        connect( Menu->addAction( fm::ui::glyph::Copy, tr( "커밋 번호 복사(&N)" ) ), &QAction::triggered, this, [this] { copyId(); } );
        if( hasWebPage() ) connect( Menu->addAction( tr( "원격 웹 페이지에서 보기(&W)" ) ), &QAction::triggered, this, [this] { if( const auto* Now = commit() ) openWebPage( Now->log_.commit_.id_, {} ); } );
        Menu->addSeparator();
        connect( Menu->addAction( fm::ui::glyph::Refresh, tr( "다시 읽기(&R)" ), KeyFor( QStringLiteral( "hc.navigate.refresh" ) ) ), &QAction::triggered, this, [this] { Refresh(); } );
    }

    void HistoryPage::fileMenu( const QPoint& At )
    {
        const auto* File = change();
        if( !File ) return;
        const bool Work = !repo()->Info().workTree_.isEmpty();
        auto* Menu = new fm::ui::Menu( this ); Menu->setAttribute( Qt::WA_DeleteOnClose );
        const auto add = [&]( QAction* Item, const QString& Command ) { connect( Item, &QAction::triggered, this, [this, Command] { Execute( Command ); } ); };
        add( Menu->addAction( fm::ui::glyph::None, tr( "차이 보기(&D)" ), KeyFor( QStringLiteral( "hc.viewer.quick" ) ) ), QStringLiteral( "hc.viewer.quick" ) );
        add( Menu->addAction( fm::ui::glyph::Eye, tr( "보기(&V)" ), KeyFor( QStringLiteral( "hc.viewer.open" ) ) ), QStringLiteral( "hc.viewer.open" ) );
        add( Menu->addAction( fm::ui::glyph::Clock, tr( "이 파일의 이력(&H)" ) ), QStringLiteral( "hc.git.fileHistory" ) );
        if( Work ) add( Menu->addAction( fm::ui::glyph::None, tr( "현재 파일과 비교(&O)" ), KeyFor( QStringLiteral( "hc.file.compare" ) ) ), QStringLiteral( "hc.file.compare" ) );
        Menu->addSeparator();
        add( Menu->addAction( fm::ui::glyph::Copy, tr( "다른 패널로 복사(&Y)…" ) ), QStringLiteral( "hc.file.copy" ) );
        add( Menu->addAction( tr( "커밋 번호 복사(&N)" ) ), QStringLiteral( "hc.git.copyCommitId" ) );
        if( hasWebPage() && !File->newPath_.isEmpty() ) add( Menu->addAction( tr( "원격 웹 페이지에서 보기(&W)" ) ), QStringLiteral( "hc.git.webPage" ) );
        Menu->popup( At );
    }

    // ---- 명령
    bool HistoryPage::CanExecute( const QString& Command ) const
    {
        if( Command == QStringLiteral( "hc.navigate.refresh" ) || Command == QStringLiteral( "hc.git.settings" ) ) return true;
        if( !repo() || !bodyShown() || !commit() ) return false;
        if( Command == QStringLiteral( "hc.git.openCommit" ) || Command == QStringLiteral( "hc.git.copyCommitId" ) ) return true;
        if( Command == QStringLiteral( "hc.git.webPage" ) ) return hasWebPage();
        if( Command == QStringLiteral( "hc.file.compare" ) ) return change() && !repo()->Info().workTree_.isEmpty();
        static const QStringList Files{ QStringLiteral( "hc.git.fileHistory" ), QStringLiteral( "hc.viewer.quick" ), QStringLiteral( "hc.viewer.open" ), QStringLiteral( "hc.file.view" ), QStringLiteral( "hc.file.copy" ) };
        return Files.contains( Command ) && change();
    }

    bool HistoryPage::Execute( const QString& Command )
    {
        if( !CanExecute( Command ) ) return false;
        if( Command == QStringLiteral( "hc.navigate.refresh" ) ) Refresh();
        else if( Command == QStringLiteral( "hc.git.settings" ) ) emit sigSettings();
        else if( Command == QStringLiteral( "hc.git.openCommit" ) ) openFolder( Settings()[ "openIn" ] == "tab" );
        else if( Command == QStringLiteral( "hc.git.copyCommitId" ) ) copyId();
        else if( Command == QStringLiteral( "hc.git.webPage" ) ) {
            const auto* File = filesFocused() ? change() : nullptr;
            openWebPage( commit()->log_.commit_.id_, File ? File->newPath_ : RepoPath() );
        }
        else if( Command == QStringLiteral( "hc.viewer.quick" ) ) emit sigPreview( *CurrentDiff() );
        else if( Command == QStringLiteral( "hc.file.compare" ) ) changeWithCurrent();
        else {
            const auto [Commit, Path] = content( *change() );
            const auto Id = repo()->Info().id_;
            if( Command == QStringLiteral( "hc.git.fileHistory" ) ) emit sigFileHistory( Id, Commit, Path );
            else if( Command == QStringLiteral( "hc.file.copy" ) ) emit sigCopy( Id, Commit, { Path } );
            else emit sigView( Id, Commit, Path );
        }
        return true;
    }

    // ---- 탭
    QString HistoryPage::Title() const
    {
        const auto Name = repo() ? repo()->Info().name_ : QDir( openPath() ).dirName();
        return Name.isEmpty() ? QStringLiteral( "Git" ) : QStringLiteral( "Git · %1" ).arg( Name );
    }

    QString HistoryPage::ToolTip() const
    {
        const auto Folder = repo() ? repo()->Info().workTree_.isEmpty() ? repo()->Info().gitDirectory_ : repo()->Info().workTree_ : openPath();
        return tr( "이력 · %1" ).arg( QDir::toNativeSeparators( Folder ) );
    }

    QString HistoryPage::StatusLeft() const
    {
        if( !repo() || !bodyShown() ) return {};
        const auto text = []( const int Value ) { return QLocale().toString( Value ); };
        if( model_->Loading() && !model_->Count() ) return tr( "커밋을 읽는 중…" );
        if( !model_->Complete() ) return tr( "커밋 %1개까지 읽음" ).arg( text( model_->Count() ) );
        const int Total = totals_[ size_t( scope_->currentIndex() == 1 ) ];
        if( model_->Plain() ) return Total >= 0 ? tr( "커밋 %1개 · %2개 표시" ).arg( text( Total ), text( model_->Count() ) ) : tr( "%1개 표시" ).arg( text( model_->Count() ) );
        return tr( "커밋 %1개" ).arg( text( model_->Count() ) );
    }

    QString HistoryPage::StatusRight() const
    {
        return repo() && bodyShown() ? tr( "커밋을 두 번 누르면 바뀐 파일을, Ctrl+Alt+H를 누르면 전체 파일을 엽니다" ) : QString();
    }

    bool HistoryPage::reading() const { return model_->Loading(); }

    QWidget* HistoryPage::bodyFocus() const
    {
        if( listStack_->currentWidget() == commits_ ) return commits_;
        // 찾은 것이 없으면 찾는 말을 고치는 일이 다음 일이다. 읽지 못했으면 다시 읽기 단추가 있다.
        auto* First = FirstControl( empty_ );
        return First ? First : find_;
    }

    void HistoryPage::showEvent( QShowEvent* Event )
    {
        PageBase::showEvent( Event );
        // 사용자가 옮긴 자리가 있으면 그것을 쓴다.
        if( !sizes_.isEmpty() ) { split_->setSizes( std::exchange( sizes_, {} ) ); splitFitted_ = true; }
        else QTimer::singleShot( 0, this, [this] { fitSplit(); } );
    }

    void HistoryPage::fitSplit()
    {
        // 시안의 비율( 커밋 11줄과 바뀐 파일 5줄 )로 나누되, 커밋 목록의 마지막 줄이 반쯤 잘리지 않게 줄 높이에 맞춘다. 처음 한 번만 한다.
        if( splitFitted_ || !isVisible() || split_->height() < 200 ) return;
        splitFitted_ = true;
        const int Whole = split_->height() - split_->handleWidth(), Head = commits_->horizontalHeader()->height(), Row = RowHeight( commits_ );
        const int Upper = Head + qMax( 3, int( ( Whole * 0.6 - Head ) / Row + 0.5 ) ) * Row;
        split_->setSizes( { Upper, Whole - Upper } );
    }

    QJsonObject HistoryPage::CaptureState() const
    {
        const auto* Now = commit();
        return { { "version", StateVersion }, { "repository", openId() }, { "root", openRoot() }, { "inner", EncodePath( innerFolder() ) }, { "path", openPath() }, { "all", scope_->currentIndex() == 1 }, { "text", find_->text() }, { "narrow", EncodePath( narrow_ ) },
            { "commit", QString::fromLatin1( wanted() ) }, { "parent", parent_ }, { "row", Now && !seeking_ ? commits_->CurrentRow() : row_ }, { "file", EncodePath( change() ? PathOf( *change() ) : keepFile_ ) },
            { "columns", EncodeNumbers( commits_->Columns() ) }, { "fileColumns", EncodeNumbers( files_->Columns() ) }, { "split", EncodeNumbers( sizes_.isEmpty() ? split_->sizes() : sizes_ ) } };
    }

    void HistoryPage::RestoreState( const QJsonObject& State )
    {
        // 더 새로운 판이 적은 상태는 뜻을 모른다. 바깥에서 받은 저장소만 처음 모습으로 연다.
        const int Version = VersionOf( State );
        if( !Version ) return;
        const QSignalBlocker BlockScope( scope_ ), BlockFind( find_ );
        scope_->setCurrentIndex( State[ "all" ].toBool( true ) ? 1 : 0 );
        find_->setText( State[ "text" ].toString() );
        narrow_ = DecodePath( State[ "narrow" ].toString() ); refreshPath();
        keep_ = DecodeId( State[ "commit" ] ); keepFile_ = DecodePath( State[ "file" ].toString() );
        parent_ = qBound( 0, State[ "parent" ].toInt(), 1000 ); row_ = qBound( 0, State[ "row" ].toInt(), 2000000 );
        if( const auto Saved = DecodeColumns( State[ "columns" ], CommitColumns, 1 ); !Saved.isEmpty() ) { columns_ = Saved; commits_->SetColumns( Saved, 1 ); }
        if( const auto Saved = DecodeColumns( State[ "fileColumns" ], FileColumns, 0 ); !Saved.isEmpty() ) files_->SetColumns( Saved, 0 );
        if( const auto Saved = DecodeSplit( State[ "split" ] ); !Saved.isEmpty() ) { splitFitted_ = true; if( isVisible() ) split_->setSizes( Saved ); else sizes_ = Saved; }
        // 처음 연 하위 폴더만 없어져도 저장소는 다시 열려야 하므로 번호와 맨 위 폴더로 연다. 이전 판은 연 폴더만 적었다.
        const auto Id = State[ "repository" ].toString(), Root = State[ "root" ].toString(), Path = State[ "path" ].toString();
        if( Version >= 2 && !Id.isEmpty() ) { setInnerFolder( DecodePath( State[ "inner" ].toString() ) ); open( Root, Id, Root ); }
        else open( Path.isEmpty() ? openPath() : Path, {} );
    }

    Page* MakeHistoryPage( const QString& Path, QWidget* Parent )
    {
        return new HistoryPage( Path, Parent );
    }
}
