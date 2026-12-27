#include "stdafx.h"
#include "pageBase.hpp"

/// 모듈

/// UIs
#include "gitErrorText.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDesktopServices>
#include <QEvent>
#include <QPainter>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    PageBase::PageBase( QWidget* Parent )
        : Page( Parent ), open_( new Latest( this ) ), webCheck_( new Latest( this ) ), webOpen_( new Latest( this ) ), watcher_( new RefWatcher( this ) ), trust_( new TrustWatch( this ) )
    {
        // 읽는 동안처럼 조작할 것이 없으면 화면 자신이 포커스를 지킨다. 그러지 않으면 포커스가 옆 패널로 넘어간다.
        setFocusPolicy( Qt::StrongFocus );
        auto* Layout = new QVBoxLayout( this ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 0 );
        stack_ = new QStackedWidget( this ); Layout->addWidget( stack_ );
        body_ = new QWidget( stack_ ); notice_ = new Notice( stack_ ); notice_->setObjectName( QStringLiteral( "hc.git.page.notice" ) );
        stack_->addWidget( body_ ); stack_->addWidget( notice_ );
        connect( watcher_, &RefWatcher::sigChanged, this, [this] {
            if( !repo_ ) return;
            // 읽는 중에 처음부터 다시 읽으면, 자주 바뀌는 저장소에서는 끝까지 읽지 못한다.
            if( reading() ) again_ = true; else reload();
        } );
        // 신뢰를 빼면 이미 연 저장소로도 더 묻지 않는다. 비우고 다시 열면 준비 화면이 되고, 다시 허용하면 이 알림으로 보던 자리가 돌아온다.
        connect( trust_, &TrustWatch::sigChanged, this, [this] {
            if( repo_ ) { watcher_->Stop(); webCheck_->Cancel(); webOpen_->Cancel(); web_ = again_ = false; leave(); repo_.reset(); }
            open( path_, id_, root_ );
        } );
    }

    void PageBase::caughtUp()
    {
        if( !again_ || reading() ) return;
        again_ = false;
        QTimer::singleShot( 0, this, [this] { if( repo_ && bodyShown() && !reading() ) reload(); } );
    }

    namespace
    {
        QString rootOf( const RepositoryInfo& Info ) { return Info.workTree_.isEmpty() ? Info.gitDirectory_ : Info.workTree_; }

        struct Found { Result<std::shared_ptr<Repository>> repo_; RepoPath inner_; TrustWatch::Target trust_; };

        Found findRepository( const QString& Path, const QString& Id, const QString& Root, const QJsonObject& Values, const OperationContext& Context )
        {
            auto Opened = OpenRepository( Path, Id, Values, Context );
            // 등록 목록에 남아 있는 저장소가 그 자리에 없으면 정말 사라진 것이다. 목록이 지워졌을 때만 저장한 자리를 직접 연다.
            if( !Opened.HasValue() && Opened.Failure().code_ == code::RepositoryMissing && !Id.isEmpty() && !Root.isEmpty() && !RepositoryRegistry::Shared().Find( Id ) ) {
                auto Again = OpenRepository( Root, {}, Values, Context );
                // 안쪽 저장소가 사라지고 폴더만 남으면 바깥 저장소가 열린다. 그것은 보던 저장소가 아니다.
                if( !Again.HasValue() || QFileInfo( rootOf( Again.Value()->Info() ) ) == QFileInfo( Root ) ) Opened = std::move( Again );
            }
            auto Inner = Opened.HasValue() && Id.isEmpty() ? FolderInside( Opened.Value()->Info(), Path ) : RepoPath();
            auto Trust = TrustWatch::Of( Opened );
            return { std::move( Opened ), std::move( Inner ), std::move( Trust ) };
        }
    }

    void PageBase::refreshFocus( const bool Mine )
    {
        auto* Shown = stack_->currentWidget();
        // 준비 화면은 단계마다 첫 단추를 스스로 바꾼다.
        auto* Next = Shown == body_ ? bodyFocus() : Shown == setup_ ? static_cast<QWidget*>( setup_ ) : FirstControl( Shown );
        setFocusProxy( Next );
        // 쌓은 화면이 바뀔 때 Qt가 안내 바탕처럼 조작할 것이 없는 곳으로 포커스를 옮겨 두기도 하므로, 이 화면이 받을 때는 정확히 자신인지 본다.
        if( Mine && ( Next ? !HoldsFocus( Next ) : window()->focusWidget() != this ) ) ( Next ? Next : this )->setFocus();
    }

    void PageBase::FocusContent() { setFocus(); }

    void PageBase::open( const QString& Path, const QString& Repository, const QString& Root )
    {
        path_ = Path; id_ = Repository; root_ = Root; values_ = Settings(); started_ = true;
        // 준비 화면에서 허용하면 그 화면도 다시 열기를 부른다. 두 번 열지 않는다.
        trust_->Stop();
        if( !repo_ && ( !setup_ || stack_->currentWidget() != setup_ ) ) {
            const bool Mine = HoldsFocus( this );
            notice_->ClearButtons(); notice_->Set( tr( "저장소를 읽는 중…" ), {} ); stack_->setCurrentWidget( notice_ ); refreshFocus( Mine );
        }
        open_->Run( [Path, Repository, Root, Values = values_]( const OperationContext& Context ) { return findRepository( Path, Repository, Root, Values, Context ); },
            [this]( Found Result ) {
                auto& Opened = Result.repo_;
                trust_->Start( Result.trust_ );
                if( !Opened.HasValue() ) { watcher_->Stop(); repo_.reset(); explain( Opened.Failure() ); emit sigChanged(); return; }
                repo_ = Opened.Value(); root_ = rootOf( repo_->Info() ); again_ = false;
                if( id_.isEmpty() ) inner_ = Result.inner_;
                watcher_->Start( repo_->Info() ); watch();
                showBody(); opened();
                // 웹 주소를 아는 원격이 없으면 메뉴에 넣지 않는다. 원격 주소를 읽기만 하고 접속하지 않는다.
                webCheck_->Run( [Repo = repo_]( const OperationContext& Context ) {
                    const auto Head = Repo->Lookup( QStringLiteral( "HEAD" ), Context );
                    if( !Head.HasValue() || !Head.Value().commit_ ) return false;
                    const auto Address = Repo->WebAddress( Head.Value().commit_->id_, {}, Context );
                    return Address.HasValue() && !Address.Value().isEmpty();
                }, [this]( const bool Known ) { web_ = Known; } );
                emit sigChanged();
            } );
    }

    void PageBase::openLater( const QString& Path, const QString& Repository )
    {
        path_ = Path; id_ = Repository;
        QTimer::singleShot( 0, this, [this] { if( !started_ ) open( path_, id_ ); } );
    }

    void PageBase::explain( const storage::Error& Failure )
    {
        if( !setup_ ) {
            setup_ = MakeSetupPage( stack_ ); stack_->addWidget( setup_ );
            connect( setup_, &SetupPage::sigReady, this, [this] { open( path_, id_, root_ ); } );
            connect( setup_, &SetupPage::sigSettings, this, &Page::sigSettings );
        }
        auto Where = path_;
        if( Where.isEmpty() ) if( const auto Known = RepositoryRegistry::Shared().Find( id_ ) ) Where = Known->path_;
        const bool Mine = HoldsFocus( this );
        if( setup_->ShowFor( Failure, Where ) ) { stack_->setCurrentWidget( setup_ ); refreshFocus( Mine ); return; }
        const auto Text = Describe( Failure );
        notice_->ClearButtons(); notice_->Set( Text.title_, Text.detail_, {}, fm::ui::glyph::Warning );
        connect( notice_->AddButton( tr( "다시 읽기(&R)" ) ), &QPushButton::clicked, this, [this] { open( path_, id_, root_ ); } );
        stack_->setCurrentWidget( notice_ ); refreshFocus( Mine );
    }

    void PageBase::showBody()
    {
        const bool Mine = HoldsFocus( this );
        stack_->setCurrentWidget( body_ );
        refreshFocus( Mine );
    }
    bool PageBase::bodyShown() const { return stack_->currentWidget() == body_; }

    void PageBase::openWebPage( const ObjectId& Commit, const RepoPath& Path )
    {
        if( !repo_ ) return;
        webOpen_->Run( [Repo = repo_, Commit, Path]( const OperationContext& Context ) { return Repo->WebAddress( Commit, Path, Context ); }, []( const Result<QString>& Address ) {
            // 저장소 설정에서 만든 주소다. 웹 페이지가 아닌 것은 열지 않는다.
            const QUrl Url( Address.HasValue() ? Address.Value() : QString() );
            if( Url.isValid() && ( Url.scheme() == QStringLiteral( "https" ) || Url.scheme() == QStringLiteral( "http" ) ) ) QDesktopServices::openUrl( Url );
        } );
    }

    void PageBase::SetPanelActive( const bool Active )
    {
        if( std::exchange( active_, Active ) != Active ) update();
    }

    void PageBase::Refresh()
    {
        if( repo_ && bodyShown() ) return reload();
        open( path_, id_, root_ );
    }

    void PageBase::watch()
    {
        watcher_->SetActive( isVisible() && isActiveWindow() );
    }

    bool PageBase::event( QEvent* Event )
    {
        const bool Result = Page::event( Event );
        if( Event->type() == QEvent::WindowActivate || Event->type() == QEvent::WindowDeactivate ) watch();
        // 준비 화면의 '설정 열기'로 나갔다가 설정을 바꾸고 돌아왔다. 다시 읽기를 누르게 하지 않는다.
        if( Event->type() == QEvent::WindowActivate && setup_ && stack_->currentWidget() == setup_ && values_ != Settings() ) open( path_, id_, root_ );
        return Result;
    }

    void PageBase::showEvent( QShowEvent* Event ) { Page::showEvent( Event ); watch(); }
    void PageBase::hideEvent( QHideEvent* Event ) { Page::hideEvent( Event ); watch(); }

    void PageBase::paintEvent( QPaintEvent* )
    {
        QPainter( this ).fillRect( rect(), fm::style::themeColorsFor( this )[ Token::Surface ] );
    }

    // ---- 이름표
    namespace
    {
        QFont plateFont() { return fm::style::pixelFont( QApplication::font(), 12, QFont::DemiBold ); }
    }

    NamePlate::NamePlate( QWidget* Parent ) : QWidget( Parent )
    {
        setSizePolicy( QSizePolicy::Maximum, QSizePolicy::Fixed );
        connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
        connect( &FileIcons(), &IconSignals::sigReady, this, qOverload<>( &QWidget::update ) );     // 파일 종류의 그림은 나중에 온다
    }

    void NamePlate::Set( const QIcon& Icon, const QString& Text )
    {
        icon_ = Icon; text_ = Text; setToolTip( Text ); setAccessibleName( Text ); updateGeometry(); update();
    }

    QSize NamePlate::sizeHint() const { return QSize( QFontMetrics( plateFont() ).horizontalAdvance( text_ ) + 8 + 16 + 8 + 9, 24 ); }
    QSize NamePlate::minimumSizeHint() const { return QSize( 80, 24 ); }

    void NamePlate::paintEvent( QPaintEvent* )
    {
        QPainter Painter( this );
        const auto& Colors = fm::style::themeColorsFor( this );
        Painter.setRenderHint( QPainter::Antialiasing );
        Painter.setPen( Colors[ Token::Line ] ); Painter.setBrush( Colors[ Token::Surface ] );
        Painter.drawRoundedRect( QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 ), 4, 4 );
        icon_.paint( &Painter, QRect( 9, ( height() - 16 ) / 2, 16, 16 ) );
        Painter.setFont( plateFont() ); Painter.setPen( Colors[ Token::Fg2 ] );
        const QRect Room( 33, 0, width() - 33 - 8, height() );
        Painter.drawText( Room, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, Painter.fontMetrics().elidedText( text_, Qt::ElideMiddle, Room.width() ) );
    }

    QString EncodePath( const RepoPath& Path ) { return QString::fromLatin1( Path.toPercentEncoding( "/" ) ); }
    RepoPath DecodePath( const QString& Text )
    {
        const auto Path = RepoPath::fromPercentEncoding( Text.toLatin1() );
        if( Path.contains( '\0' ) ) return {};
        if( !Path.isEmpty() ) for( const auto& Part : Path.split( '/' ) ) if( Part.isEmpty() || Part == "." || Part == ".." ) return {};
        return Path;
    }

    ObjectId DecodeId( const QJsonValue& Value )
    {
        const auto Id = Value.toString().toLatin1();
        const bool Hex = std::ranges::all_of( Id, []( const char Letter ) { return ( Letter >= '0' && Letter <= '9' ) || ( Letter >= 'a' && Letter <= 'f' ); } );
        return Hex && ( Id.size() == 40 || Id.size() == 64 ) ? Id : ObjectId();
    }

    QJsonArray EncodeNumbers( const QList<int>& Values ) { QJsonArray Result; for( const int Value : Values ) Result.append( Value ); return Result; }

    QList<int> DecodeColumns( const QJsonValue& Value, const QList<int>& Defaults, const int Stretch )
    {
        const auto Saved = Value.toArray();
        if( Saved.size() != Defaults.size() ) return {};
        QList<int> Result;
        for( int At = 0; At < Defaults.size(); ++At ) { const int Width = Saved[ At ].toInt(); Result.append( At == Stretch ? 0 : Width > 0 && Width <= 4000 ? Width : Defaults[ At ] ); }
        return Result;
    }

    QList<int> DecodeSplit( const QJsonValue& Value )
    {
        const auto Saved = Value.toArray();
        const int Upper = Saved.size() == 2 ? Saved[ 0 ].toInt() : 0, Lower = Saved.size() == 2 ? Saved[ 1 ].toInt() : 0;
        return Upper > 0 && Lower > 0 && Upper < 100000 && Lower < 100000 ? QList<int>{ Upper, Lower } : QList<int>();
    }

    int VersionOf( const QJsonObject& State )
    {
        const auto Saved = State[ "version" ];
        const int Version = Saved.isUndefined() ? 1 : Saved.toInt( 0 );
        return Version >= 1 && Version <= StateVersion ? Version : 0;
    }
}
