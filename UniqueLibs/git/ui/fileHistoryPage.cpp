#include "stdafx.h"
#include "fileHistoryPage.hpp"

/// 모듈

/// UIs
#include "gitErrorText.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QClipboard>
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
        const QList<int> VersionColumns{ 152, 0, 88, 112, 96 };        // 날짜 · 제목 · 작성자 · 바뀐 줄 · 커밋
    }

    FileHistoryPage::FileHistoryPage( const QString& Repository, const ObjectId& From, const RepoPath& Path, QWidget* Parent )
        : PageBase( Parent ), answer_( this ), from_( From ), file_( Path ), folderWork_( new Latest( this ) )
    {
        build();
        openLater( {}, Repository );
    }

    void FileHistoryPage::build()
    {
        auto* Layout = new QVBoxLayout( body() ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 0 );
        auto* Top = WrapRow(); Top->setContentsMargins( 8, 8, 8, 8 );
        plate_ = new NamePlate( body() ); plate_->setObjectName( QStringLiteral( "hc.git.fileHistory.path" ) ); refreshPlate();
        auto* Follow = new fm::ui::Label( tr( "이름이 바뀌기 전까지 이어서 찾음" ), fm::ui::Label::Meta, body() );
        currentButton_ = new fm::ui::Button( tr( "현재와 비교(&O)" ), body() ); copyButton_ = new fm::ui::Button( tr( "이 버전 복사(&Y)…" ), body() );
        currentButton_->setObjectName( QStringLiteral( "hc.git.fileHistory.current" ) ); copyButton_->setObjectName( QStringLiteral( "hc.git.fileHistory.copy" ) );
        for( auto* Button : { currentButton_, copyButton_ } ) MakeSmall( Button );
        Follow->setElideMode( Qt::ElideRight );
        Top->addWidget( plate_, 0, 1 ); Top->addWidget( Follow, 1, 1, 160 ); Top->addWidget( currentButton_, 0, 0 ); Top->addWidget( copyButton_, 0, 0 );
        Layout->addLayout( Top );
        strip_ = new StaleStrip( body() ); strip_->setObjectName( QStringLiteral( "hc.git.fileHistory.stale" ) ); Layout->addWidget( strip_ );
        connect( strip_, &StaleStrip::sigRetry, this, [this] { Refresh(); } );

        split_ = new QSplitter( Qt::Vertical, body() ); split_->setChildrenCollapsible( false ); split_->setHandleWidth( 1 );
        Layout->addWidget( split_, 1 );
        listStack_ = new QStackedWidget( split_ );
        list_ = new RowList( 16, listStack_ ); list_->setObjectName( QStringLiteral( "hc.git.fileHistory.versions" ) ); list_->setAccessibleName( tr( "이 파일을 바꾼 커밋" ) );
        model_ = new CommitModel( { C::FullDate, C::Title, C::Author, C::Lines, C::Id }, this );
        list_->setModel( model_ ); list_->SetColumns( VersionColumns, 1 ); list_->SetOptional( { 2, 3, 4 } );
        empty_ = new Notice( listStack_ );
        listStack_->addWidget( list_ ); listStack_->addWidget( empty_ );

        auto* Lower = new QWidget( split_ );
        auto* LowerLayout = new QVBoxLayout( Lower ); LowerLayout->setContentsMargins( 0, 0, 0, 0 ); LowerLayout->setSpacing( 0 );
        auto* Detail = new Strip( Token::Head, Qt::TopEdge | Qt::BottomEdge, Lower ); Detail->setObjectName( QStringLiteral( "hc.git.fileHistory.detail" ) );
        auto* Row = WrapRow( Detail ); Row->setContentsMargins( 8, 4, 8, 4 );
        id_ = new fm::ui::Label( QString(), fm::ui::Label::Heading, Detail ); note_ = new fm::ui::Label( QString(), fm::ui::Label::Meta, Detail );
        openButton_ = new fm::ui::Button( tr( "이 커밋을 폴더로 열기(&H)" ), Detail ); MakeSmall( openButton_ ); openButton_->setObjectName( QStringLiteral( "hc.git.fileHistory.open" ) );
        note_->setElideMode( Qt::ElideRight );
        Row->addWidget( id_, 0, 0 ); Row->addWidget( note_, 1, 1, 120 ); Row->addWidget( openButton_, 0, 0 );
        LowerLayout->addWidget( Detail );
        diff_ = MakeDiffView( Lower ); diff_->SetMode( DiffView::Mode::Unified ); diff_->SetToolBarVisible( false );
        LowerLayout->addWidget( diff_, 1 );
        split_->addWidget( listStack_ ); split_->addWidget( Lower ); split_->setStretchFactor( 0, 2 ); split_->setStretchFactor( 1, 5 );
        setTabOrder( { currentButton_, copyButton_, list_, openButton_, diff_ } );
        setFocusProxy( list_ );

        pickDelay_.setSingleShot( true ); pickDelay_.setInterval( 60 );
        connect( &pickDelay_, &QTimer::timeout, this, [this] { showDiff(); } );
        model_->chosen_ = [this] { const auto* Now = version(); return moved_ && Now ? Now->log_.commit_.id_ : keep_; };
        connect( model_, &CommitModel::sigReplacing, this, [this] { if( const auto* Now = version(); moved_ && Now ) { keep_ = Now->log_.commit_.id_; expect_ = false; } } );
        connect( currentButton_, &QPushButton::clicked, this, [this] { Execute( QStringLiteral( "hc.file.compare" ) ); } );
        connect( copyButton_, &QPushButton::clicked, this, [this] { Execute( QStringLiteral( "hc.file.copy" ) ); } );
        connect( openButton_, &QPushButton::clicked, this, [this] { Execute( QStringLiteral( "hc.git.openCommit" ) ); } );
        connect( diff_, &DiffView::sigCompare, this, &Page::sigCompare );
        connect( model_, &CommitModel::sigReplaced, this, [this] { replaced(); } );
        connect( model_, &CommitModel::sigProgress, this, [this] { progressed(); } );
        connect( list_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]( const int Value ) {
            if( Value + 2 * list_->verticalScrollBar()->pageStep() >= list_->verticalScrollBar()->maximum() ) model_->More();
        } );
        list_->picked_ = [this]( int ) { if( !placing_ ) { moved_ = true; seeking_ = lost_ = false; } ask(); };
        list_->opened_ = [this]( int ) { diff_->setFocus(); };
        list_->menu_ = [this]( const int Row, const QPoint& At ) { list_->SelectRow( Row ); menu( At ); };
        refreshDetail();
    }

    void FileHistoryPage::refreshPlate()
    {
        plate_->Set( FileIcon( FileName( file_ ) ), DisplayPath( file_ ) );
    }

    void FileHistoryPage::opened() { query( keep_, !keep_.isEmpty() ); }
    void FileHistoryPage::reload() { query( wanted(), true ); }
    ObjectId FileHistoryPage::wanted() const { return version() && !seeking_ ? version()->log_.commit_.id_ : keep_; }

    void FileHistoryPage::leave()
    {
        if( version() && !seeking_ ) { keep_ = wanted(); row_ = list_->CurrentRow(); }
        model_->Clear();
    }

    void FileHistoryPage::query( const ObjectId& Keep, const bool Expect )
    {
        if( version() && version()->log_.commit_.id_ == Keep ) row_ = list_->CurrentRow();
        keep_ = Keep; expect_ = Expect; moved_ = seeking_ = lost_ = false;
        LogQuery Query; Query.from_ = from_; Query.path_ = file_; Query.follow_ = true;
        model_->Load( repo(), Query, 2000 + row_, Keep );
        emit sigChanged();
    }

    void FileHistoryPage::refreshList()
    {
        const bool Empty = !model_->Count(), Mine = HoldsFocus( listStack_ );
        empty_->ClearButtons();
        if( Empty && model_->Failure() ) {
            const auto Text = Describe( *model_->Failure() );
            empty_->Set( Text.title_, Text.detail_, {}, fm::ui::glyph::Warning );
            connect( empty_->AddButton( tr( "다시 읽기(&R)" ) ), &QPushButton::clicked, this, [this] { Refresh(); } );
        }
        else if( Empty ) empty_->Set( tr( "이 파일의 이력이 없습니다" ), tr( "아직 커밋하지 않은 파일이거나 이 브랜치에 없는 파일입니다." ) );
        listStack_->setCurrentWidget( Empty ? static_cast<QWidget*>( empty_ ) : list_ );
        if( bodyShown() ) refreshFocus( Mine );
        if( Empty ) strip_->Show( {} );
        else if( model_->Stale() ) strip_->Show( tr( "새로 읽지 못해 앞서 읽은 이력을 보입니다 · %1" ).arg( Describe( *model_->Failure() ).title_ ) );
        else if( model_->Failure() ) strip_->Show( tr( "이력을 끝까지 읽지 못했습니다 · %1" ).arg( Describe( *model_->Failure() ).title_ ) );
        else strip_->Show( lost_ ? tr( "보던 버전 %1이 이 이력에 없어 맨 위 버전을 골랐습니다" ).arg( ShortId( keep_ ) ) : QString(), false );
    }

    void FileHistoryPage::place( const int Row )
    {
        const QScopedValueRollback Guard( placing_, true );
        list_->SelectRow( Row );
    }

    void FileHistoryPage::replaced()
    {
        const int Kept = model_->Find( keep_ );
        // 읽기를 한도에서 멈춘 것은 이력이 끝난 것이 아니다. 끝까지 읽은 뒤에만 사라졌다고 말한다.
        seeking_ = Kept < 0 && !keep_.isEmpty() && !model_->Complete();
        lost_ = Kept < 0 && expect_ && !seeking_ && !keep_.isEmpty();
        // 목록이 나타나며 포커스를 받으면 Qt가 첫 줄을 고른다. 사용자가 고른 것이 아니므로 찾기를 멈추지 않는다.
        { const QScopedValueRollback Guard( placing_, true ); refreshList(); }
        if( model_->Count() ) place( qMax( 0, Kept ) );
        fitList();
        // 결과가 비었으면 아래 차이와 창의 미리 보기도 함께 비운다.
        ask();
    }

    void FileHistoryPage::progressed()
    {
        if( seeking_ ) {
            if( const int Row = model_->Find( keep_ ); Row >= 0 ) { seeking_ = false; place( Row ); }
            else if( model_->Complete() ) { seeking_ = false; lost_ = expect_; }
        }
        refreshList(); refreshDetail(); emit sigChanged();
        caughtUp();
    }

    void FileHistoryPage::ask()
    {
        std::optional<Asked> Wanted;
        if( const auto* Now = version(); Now && repo() ) Wanted = Asked{ repo()->Info().id_, Now->log_.commit_.id_, Now->log_.previousCommit_, Now->path_, Now->log_.previousPath_, Now->log_.kind_ };
        const bool Changed = answer_.Ask( Wanted );
        if( Changed ) {
            folderWork_->Cancel(); diff_->Clear();
            if( Wanted ) pickDelay_.start(); else pickDelay_.stop();
        }
        refreshDetail(); emit sigChanged();
        // 반대쪽 빠른 보기도 지금 비운다. 새 차이는 잠시 뒤에 한 번만 알린다.
        if( Changed ) emit sigSelectionChanged();
    }

    void FileHistoryPage::fitList()
    {
        // 버전이 몇 개뿐인 파일이 많다. 처음 한 번 목록을 줄 수에 맞춰 차이를 넓게 보이고, 그 뒤로는 사용자가 옮긴 자리를 지킨다.
        if( fitted_ || !isVisible() || !model_->Count() ) return;
        fitted_ = true;
        const int Whole = split_->height(), Rows = qBound( 3, model_->Count(), 8 );
        const int Wanted = qMin( list_->horizontalHeader()->height() + Rows * RowHeight( list_ ), Whole * 2 / 5 );
        split_->setSizes( { Wanted, Whole - Wanted - split_->handleWidth() } );
    }

    const CommitRow* FileHistoryPage::version() const
    {
        const int Row = list_->CurrentRow();
        return Row >= 0 && Row < model_->Count() ? &model_->At( Row ) : nullptr;
    }

    DiffSide FileHistoryPage::before() const
    {
        const auto* Now = version();
        if( !Now || Now->log_.previousCommit_.isEmpty() ) return {};
        const auto* Known = answer_.Get();
        return { DiffSide::Kind::Commit, Now->log_.previousCommit_, Now->log_.previousPath_, ShortId( Known && !Known->isEmpty() ? *Known : Now->log_.previousCommit_ ) };
    }

    DiffSide FileHistoryPage::after() const
    {
        const auto* Now = version();
        return Now && Now->log_.kind_ != ChangeKind::Deleted ? DiffSide{ DiffSide::Kind::Commit, Now->log_.commit_.id_, Now->path_, ShortId( Now->log_.commit_.id_ ) } : DiffSide{};
    }

    DiffSide FileHistoryPage::content() const
    {
        const auto Now = after();
        return Now.kind_ == DiffSide::Kind::None ? before() : Now;
    }

    std::optional<DiffRequest> FileHistoryPage::CurrentDiff() const { return pickDelay_.isActive() ? std::nullopt : diff(); }

    std::optional<DiffRequest> FileHistoryPage::diff() const
    {
        if( !version() || !repo() ) return {};
        return DiffRequest{ repo()->Info().id_, before(), after() };
    }

    void FileHistoryPage::refreshDetail()
    {
        const auto* Now = version();
        const bool Work = Now && repo() && !repo()->Info().workTree_.isEmpty();
        currentButton_->setEnabled( Work ); copyButton_->setEnabled( Now ); openButton_->setEnabled( Now );
        if( !Now ) { id_->clear(); note_->clear(); return; }
        id_->setText( ShortId( Now->log_.commit_.id_ ) );
        // 앞 버전의 번호를 아직 찾는 중이면 번호 없이 적는다. 비교 기준은 이미 정해져 있으므로 나중에 바뀌지 않는다.
        const auto* Known = answer_.Get();
        const auto Id = Known && !Known->isEmpty() ? tr( "(%1)" ).arg( ShortId( *Known ) ) : QString();
        note_->setText( Now->log_.previousCommit_.isEmpty() ? tr( "이 파일을 처음 추가한 버전" ) : Now->log_.kind_ == ChangeKind::Deleted ? tr( "이 커밋에서 지운 파일 · 앞 버전%1의 내용" ).arg( Id ) : tr( "바로 앞 버전%1과 차이" ).arg( Id ) );
    }

    void FileHistoryPage::showDiff()
    {
        const auto Request = diff();
        if( !Request || !answer_.Asked() ) return;
        diff_->Show( *Request );
        emit sigSelectionChanged();
        if( Request->old_.kind_ == DiffSide::Kind::None ) return;
        // 바로 아래 줄이 부모면 그것이 앞 버전이다. 아니면 부모 쪽 이력에서 이 파일을 마지막으로 바꾼 커밋을 찾는다.
        const int Next = list_->CurrentRow() + 1;
        if( Next < model_->Count() && model_->At( Next ).log_.commit_.id_ == Request->old_.commit_ ) { answer_.Set( Request->old_.commit_ ); refreshDetail(); return; }
        answer_.Read( [Repo = repo(), Old = Request->old_]( const OperationContext& Context ) {
            LogQuery Query; Query.from_ = Old.commit_; Query.path_ = Old.path_; Query.follow_ = true;
            ObjectId Found;
            (void)Repo->Log( Query, [&Found]( const QList<LogRow>& Rows ) { if( !Rows.isEmpty() ) Found = Rows.first().commit_.id_; return Found.isEmpty(); }, Context );
            return Found;
        }, [this]( const ObjectId& Found ) { answer_.Set( Found ); refreshDetail(); } );
    }

    void FileHistoryPage::openFolder( const bool NewTab )
    {
        const auto* Now = version();
        if( !Now || !repo() ) return;
        const auto Id = Now->log_.commit_.id_;
        const auto Folder = Now->path_.left( qMax<qsizetype>( 0, Now->path_.lastIndexOf( '/' ) ) );
        // 파일을 지운 커밋에는 그 폴더가 없을 수 있다. 없으면 맨 위를 연다.
        folderWork_->Run( [Repo = repo(), Id, Folder]( const OperationContext& Context ) {
            if( Folder.isEmpty() ) return Folder;
            const auto Entry = Repo->Entry( Id, Folder, Context );
            return Entry.HasValue() && Entry.Value().kind_ == TreeKind::Folder ? Folder : RepoPath();
        }, [this, Id, NewTab]( const RepoPath& Path ) {
            OpenCommitChoice Choice; Choice.at_ = { repo()->Info().id_, Id, Path, true }; Choice.newTab_ = NewTab;
            emit sigOpenCommit( Choice );
        } );
    }

    void FileHistoryPage::menu( const QPoint& At )
    {
        auto* Menu = new fm::ui::Menu( this ); Menu->setAttribute( Qt::WA_DeleteOnClose );
        const auto add = [&]( QAction* Item, const QString& Command ) { Item->setEnabled( CanExecute( Command ) ); connect( Item, &QAction::triggered, this, [this, Command] { Execute( Command ); } ); };
        add( Menu->addAction( fm::ui::glyph::None, tr( "차이 보기(&D)" ), KeyFor( QStringLiteral( "hc.viewer.quick" ) ) ), QStringLiteral( "hc.viewer.quick" ) );
        add( Menu->addAction( fm::ui::glyph::Eye, tr( "보기(&V)" ), KeyFor( QStringLiteral( "hc.viewer.open" ) ) ), QStringLiteral( "hc.viewer.open" ) );
        if( repo() && !repo()->Info().workTree_.isEmpty() ) add( Menu->addAction( fm::ui::glyph::None, tr( "현재와 비교(&O)" ), KeyFor( QStringLiteral( "hc.file.compare" ) ) ), QStringLiteral( "hc.file.compare" ) );
        Menu->addSeparator();
        add( Menu->addAction( PictureIcon( Picture::Commit, this ), tr( "이 커밋을 폴더로 열기(&H)" ), KeyFor( QStringLiteral( "hc.git.openCommit" ) ) ), QStringLiteral( "hc.git.openCommit" ) );
        add( Menu->addAction( fm::ui::glyph::Copy, tr( "이 버전 복사(&Y)…" ) ), QStringLiteral( "hc.file.copy" ) );
        add( Menu->addAction( tr( "커밋 번호 복사(&N)" ) ), QStringLiteral( "hc.git.copyCommitId" ) );
        if( hasWebPage() ) add( Menu->addAction( tr( "원격 웹 페이지에서 보기(&W)" ) ), QStringLiteral( "hc.git.webPage" ) );
        Menu->popup( At );
    }

    bool FileHistoryPage::CanExecute( const QString& Command ) const
    {
        if( Command == QStringLiteral( "hc.navigate.refresh" ) || Command == QStringLiteral( "hc.git.settings" ) ) return true;
        if( !repo() || !bodyShown() || !version() ) return false;
        if( Command == QStringLiteral( "hc.git.webPage" ) ) return hasWebPage();
        if( Command == QStringLiteral( "hc.file.compare" ) ) return !repo()->Info().workTree_.isEmpty();
        static const QStringList Known{ QStringLiteral( "hc.git.openCommit" ), QStringLiteral( "hc.git.copyCommitId" ), QStringLiteral( "hc.viewer.quick" ), QStringLiteral( "hc.viewer.open" ), QStringLiteral( "hc.file.view" ), QStringLiteral( "hc.file.copy" ) };
        return Known.contains( Command );
    }

    bool FileHistoryPage::Execute( const QString& Command )
    {
        if( !CanExecute( Command ) ) return false;
        if( Command == QStringLiteral( "hc.navigate.refresh" ) ) { Refresh(); return true; }
        if( Command == QStringLiteral( "hc.git.settings" ) ) { emit sigSettings(); return true; }
        const auto& Now = *version();
        const auto Id = repo()->Info().id_;
        const auto Content = content();
        if( Command == QStringLiteral( "hc.git.openCommit" ) ) openFolder( Settings()[ "openIn" ] == "tab" );
        else if( Command == QStringLiteral( "hc.git.copyCommitId" ) ) QGuiApplication::clipboard()->setText( QString::fromLatin1( Now.log_.commit_.id_ ) );
        else if( Command == QStringLiteral( "hc.git.webPage" ) ) openWebPage( Now.log_.commit_.id_, after().path_ );
        else if( Command == QStringLiteral( "hc.viewer.quick" ) ) emit sigPreview( *diff() );
        // 지금 파일은 이력을 연 이름으로 찾는다. 옛 버전의 이름은 지금 없을 수 있다.
        else if( Command == QStringLiteral( "hc.file.compare" ) ) emit sigCompare( { Id, Content, { DiffSide::Kind::WorkFile, {}, file_, tr( "현재" ) } } );
        else if( Command == QStringLiteral( "hc.file.copy" ) ) emit sigCopy( Id, Content.commit_, { Content.path_ } );
        else emit sigView( Id, Content.commit_, Content.path_ );
        return true;
    }

    QString FileHistoryPage::Title() const { return tr( "%1 이력" ).arg( FileName( file_ ) ); }
    QString FileHistoryPage::ToolTip() const { return repo() ? tr( "%1 · %2의 이력" ).arg( repo()->Info().name_, DisplayPath( file_ ) ) : DisplayPath( file_ ); }

    QString FileHistoryPage::StatusLeft() const
    {
        if( !repo() || !bodyShown() ) return {};
        if( model_->Loading() && !model_->Count() ) return tr( "버전을 찾는 중…" );
        const auto Count = QLocale().toString( model_->Count() );
        return model_->Complete() ? tr( "버전 %1개" ).arg( Count ) : tr( "버전 %1개까지 찾음" ).arg( Count );
    }

    QString FileHistoryPage::StatusRight() const { return repo() && bodyShown() ? tr( "이름 바뀜 추적은 비슷한 정도로 판단하므로 놓칠 수 있음" ) : QString(); }
    bool FileHistoryPage::reading() const { return model_->Loading(); }
    QWidget* FileHistoryPage::bodyFocus() const { return listStack_->currentWidget() == list_ ? list_ : FirstControl( empty_ ); }

    void FileHistoryPage::showEvent( QShowEvent* Event )
    {
        PageBase::showEvent( Event );
        if( !sizes_.isEmpty() ) { split_->setSizes( std::exchange( sizes_, {} ) ); fitted_ = true; }
        else QTimer::singleShot( 0, this, [this] { fitList(); } );
    }

    QJsonObject FileHistoryPage::CaptureState() const
    {
        return { { "version", StateVersion }, { "repository", openId() }, { "root", openRoot() }, { "from", QString::fromLatin1( from_ ) }, { "path", EncodePath( file_ ) },
            { "commit", QString::fromLatin1( wanted() ) }, { "row", version() && !seeking_ ? list_->CurrentRow() : row_ },
            { "columns", EncodeNumbers( list_->Columns() ) }, { "split", EncodeNumbers( sizes_.isEmpty() ? split_->sizes() : sizes_ ) } };
    }

    void FileHistoryPage::RestoreState( const QJsonObject& State )
    {
        if( !VersionOf( State ) ) return;
        // 이전 판은 안쪽 상태가 비어 있을 수 있다. 바깥에서 받은 저장소와 파일을 빈 값으로 덮지 않는다.
        const auto Id = State[ "repository" ].toString(), Root = State[ "root" ].toString();
        if( const auto Path = DecodePath( State[ "path" ].toString() ); !Path.isEmpty() ) {
            // 비워 적은 시작 커밋은 '지금 브랜치'라는 뜻이고, 적지 않았거나 망가진 것은 모르는 것이다. 모르면 같은 저장소의 같은 파일일 때 바깥에서 받은 것을 지킨다.
            const auto Saved = State[ "from" ]; const auto From = DecodeId( Saved );
            const bool Known = !From.isEmpty() || ( Saved.isString() && Saved.toString().isEmpty() );
            if( Known || Path != file_ || ( !Id.isEmpty() && Id != openId() ) ) from_ = From;
            file_ = Path; refreshPlate();
        }
        keep_ = DecodeId( State[ "commit" ] ); row_ = qBound( 0, State[ "row" ].toInt(), 2000000 );
        if( const auto Saved = DecodeColumns( State[ "columns" ], VersionColumns, 1 ); !Saved.isEmpty() ) list_->SetColumns( Saved, 1 );
        if( const auto Saved = DecodeSplit( State[ "split" ] ); !Saved.isEmpty() ) { fitted_ = true; if( isVisible() ) split_->setSizes( Saved ); else sizes_ = Saved; }
        if( Id.isEmpty() ) open( openPath(), openId() ); else open( Root, Id, Root );
    }

    Page* MakeFileHistoryPage( const QString& Repository, const ObjectId& From, const RepoPath& Path, QWidget* Parent )
    {
        return new FileHistoryPage( Repository, From, Path, Parent );
    }
}
