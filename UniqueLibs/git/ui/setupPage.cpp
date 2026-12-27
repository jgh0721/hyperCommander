#include "stdafx.h"
#include "setupPage.hpp"

/// 모듈
#include "gitErrorText.hpp"
#include "gitParts.hpp"
#include "trustDialog.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/FlowLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/ScrollPanel.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
using fm::ui::Button;
using fm::ui::Label;

QString setup::Megabytes( qint64 Bytes ) { return QString::number( Bytes / 1e6, 'f', 1 ); }

QString setup::DownloadText()
{
    return QObject::tr( "내려받기(&G) · %1 MB" ).arg( qRound( ( PartInfo( Part::Git ).bytes_ + PartInfo( Part::Lfs ).bytes_ ) / 1e6 ) );
}

bool setup::Busy()
{
    const auto State = RuntimeInstaller::Shared().State();
    return State == RuntimeState::Downloading || State == RuntimeState::Verifying || State == RuntimeState::Unpacking;
}

void setup::ChooseFiles( QWidget* Parent )
{
    const auto Files = QFileDialog::getOpenFileNames( Parent, QObject::tr( "받은 파일로 설치" ), {}, QObject::tr( "ZIP 파일 (*.zip);;모든 파일 (*)" ) );
    if( !Files.isEmpty() ) RuntimeInstaller::Shared().InstallFiles( Files );
}

QString setup::ChooseProgram( QWidget* Parent )
{
    return QFileDialog::getOpenFileName( Parent, QObject::tr( "git.exe 고르기" ), {}, QObject::tr( "Git 프로그램 (git.exe)" ) );
}

QString setup::CheckProgram( const QString& File, const OperationContext& Context )
{
    // FindProgram은 이름이 틀려도 설치된 다른 Git을 찾아 준다. 여기서는 고른 파일 자체를 확인해야 한다.
    if( !QFileInfo( File ).fileName().compare( "git.exe", Qt::CaseInsensitive ) && QDir::isAbsolutePath( File ) )
    {
        Program Chosen{ ProgramSource::Chosen, File };
        Invocation Probe{ { "--version" }, QFileInfo( File ).absolutePath() };
        Probe.outputLimit_ = 4096;
        const auto Result = RunGit( Chosen, Probe, Context );
        if( Result.HasValue() && Result.Value().startsWith( "git version " ) )
        {
            const auto Version = QVersionNumber::fromString( QString::fromLatin1( Result.Value().mid( 12 ) ) );
            if( Version >= MinimumVersion() ) return {};
            if( !Version.isNull() ) return QObject::tr( "Git %1은 오래되었습니다. %2 이상을 고르세요." )
                .arg( Version.toString(), MinimumVersion().toString() );
        }
    }
    return QObject::tr( "고른 파일에서 Git 버전을 확인하지 못했습니다. git.exe를 다시 고르세요." );
}

bool setup::SaveProgram( const QString& File )
{
    auto& Store = settings::AppSettings();
    auto General = Store.Read( settings::Section::General ).toObject();
    auto Values = General["git"].toObject();
    Values["program"] = "path";
    Values["programPath"] = File;
    General["git"] = Values;
    if( Values["version"].toInt( 1 ) != 1 || !Store.Put( settings::Section::General, General ) ) return false;
    ForgetProgram();
    return true;
}

namespace
{
    using setup::Megabytes;
    QString partTitle( Part Which )
    {
        const auto& Info = PartInfo( Which );
        return QString::fromLatin1( Info.name_ ) + " " + Info.version_;
    }

    // 설정 카드와 달리 안내 바탕이 Surface이므로, 내려받기 정보는 창 바탕색으로 구분한다.
    class PackageCard final : public fm::ui::Card
    {
    protected:
        void paintEvent( QPaintEvent* ) override
        {
            const auto& Colors = fm::style::themeColorsFor( this );
            QPainter Painter( this );
            Painter.setRenderHint( QPainter::Antialiasing );
            Painter.setPen( Colors[Token::Line] );
            Painter.setBrush( Colors[Token::Win] );
            const int Radius = fm::style::squareCorners( Colors ) ? 0 : 8;
            Painter.drawRoundedRect( QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 ), Radius, Radius );
        }
    };

    QWidget* details()
    {
        auto* Group = new QWidget;
        auto* Layout = new QVBoxLayout( Group );
        Layout->setContentsMargins( 0, 12, 0, 12 );
        auto* Card = new PackageCard;
        Layout->addWidget( Card );
        auto* Grid = new QGridLayout( Card );
        Grid->setContentsMargins( 16, 16, 16, 16 );
        Grid->setHorizontalSpacing( 12 );
        // 두 배포본 사이는 4, 항목 사이는 8, 저장 위치와 용량은 한 문단이다.
        Grid->setVerticalSpacing( 0 );
        Grid->setRowMinimumHeight( 1, 4 );
        for( int Row : { 3, 5, 7 } ) Grid->setRowMinimumHeight( Row, 8 );
        Grid->setColumnStretch( 1, 1 );
        const auto Secondary = [Card]( const QString& Text ) {
            auto* Line = new Label( Text, Card );
            Line->setTone( Label::Secondary );
            UseBodyFont( Line );
            return Line;
        };
        const auto Caption = [&]( int Row, const QString& Text ) {
            auto* Name = Secondary( Text );
            Name->setMinimumWidth( 108 );
            Grid->addWidget( Name, Row, 0, Qt::AlignTop );
        };
        Caption( 0, QObject::tr( "받을 것" ) );
        auto* Git = new QHBoxLayout;
        Git->setSpacing( 0 );
        Git->addWidget( new QLabel( partTitle( Part::Git ) ) );
        Git->addWidget( Secondary( " (MinGit)" ) );
        Git->addStretch();
        Grid->addLayout( Git, 0, 1 );
        Grid->addWidget( new QLabel( partTitle( Part::Lfs ) ), 2, 1 );
        for( auto Which : { Part::Git, Part::Lfs } )
        {
            const auto Size = QObject::tr( "%1 MB" ).arg( Megabytes( PartInfo( Which ).bytes_ ) );
            Grid->addWidget( Secondary( Size ), Which == Part::Git ? 0 : 2, 2, Qt::AlignRight );
        }
        Caption( 4, QObject::tr( "받는 곳" ) );
        Grid->addWidget( new QLabel( QObject::tr( "GitHub의 공식 배포 페이지" ) ), 4, 1, 1, 2 );
        Caption( 6, QObject::tr( "저장 위치" ) );
        auto* Folder = new QVBoxLayout;
        Folder->setSpacing( 0 );
        Folder->addWidget( new QLabel( QStringLiteral( "%LOCALAPPDATA%\\HyperCommander\\Git" ) ) );
        Folder->addWidget( Secondary( QObject::tr( "약 %1 MB 사용" ).arg( qRound( InstalledBytes() / 1e6 ) ) ) );
        Grid->addLayout( Folder, 6, 1, 1, 2 );
        Caption( 8, QObject::tr( "로그인" ) );
        auto* Login = new QLabel( QObject::tr( "이 PC에 저장된 Git 로그인이 있으면 그대로 사용" ) );
        Login->setWordWrap( true );
        Grid->addWidget( Login, 8, 1, 1, 2 );
        return Group;
    }

    // 공용 진행 막대의 홈에는 테두리가 있다. 이 화면은 4 px 모두를 진행량으로 쓴다.
    class DownloadBar final : public fm::ui::ProgressBar
    {
    protected:
        void paintEvent( QPaintEvent* Event ) override
        {
            // 오프라인 파일을 확인하는 동안에는 전체 크기를 모르는 공용 애니메이션을 쓴다.
            if( maximum() == minimum() ) return ProgressBar::paintEvent( Event );
            const auto& Colors = fm::style::themeColorsFor( this );
            QPainter Painter( this );
            Painter.setRenderHint( QPainter::Antialiasing );
            Painter.setPen( Qt::NoPen );
            Painter.setBrush( Colors[Token::Grid] );
            Painter.drawRoundedRect( rect(), 2, 2 );
            const auto Length = width() * ( double( value() ) - minimum() ) / ( maximum() - minimum() );
            Painter.setClipRect( QRectF( 0, 0, Length, height() ) );
            Painter.setBrush( Colors[Token::Accent] );
            Painter.drawRoundedRect( rect(), 2, 2 );
        }
    };

    class StepMark final : public QWidget
    {
    public:
        StepMark() { setFixedSize( 16, 16 ); }
        void Set( bool Done, bool Active )
        {
            done_ = Done;
            active_ = Active;
            update();
        }

    protected:
        void paintEvent( QPaintEvent* ) override
        {
            const auto& Colors = fm::style::themeColorsFor( this );
            QPainter Painter( this );
            if( done_ ) return PaintCheck( &Painter, rect(), Colors[Token::Fg] );
            Painter.setRenderHint( QPainter::Antialiasing );
            if( active_ )
            {
                Painter.setPen( Qt::NoPen );
                Painter.setBrush( Colors[Token::Accent] );
                Painter.drawEllipse( QRectF( 4, 4, 8, 8 ) );
            }
            else
            {
                Painter.setPen( Colors[Token::BtnLine] );
                Painter.drawEllipse( QRectF( 4.5, 4.5, 7, 7 ) );
            }
        }

    private:
        bool done_ = false, active_ = false;
    };

    class Preparation final : public SetupPage
    {
    public:
        Preparation( QWidget* Parent, setup::ReadProgress Read ) : SetupPage( Parent ), read_( Read )
        {
            auto* Root = new QVBoxLayout( this );
            Root->setContentsMargins( 0, 0, 0, 0 );
            auto* Scroll = new fm::ui::ScrollPanel;
            Scroll->setFocusPolicy( Qt::NoFocus );
            Root->addWidget( Scroll );
            auto* Surface = new Strip( Token::Surface, {}, nullptr );
            Scroll->setContentWidget( Surface );
            auto* Center = new QHBoxLayout( Surface );
            Center->setContentsMargins( 12, 16, 12, 16 );
            content_->setMaximumWidth( 560 );
            content_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Preferred );
            Center->addStretch();
            Center->addWidget( content_, 1000 );
            Center->addStretch();
            auto* Rows = new QVBoxLayout( content_ );
            Rows->setContentsMargins( 0, 0, 0, 0 );
            Rows->setSpacing( 12 );
            Rows->addStretch();
            auto* Heading = new QVBoxLayout;
            Heading->setSpacing( 9 );
            Rows->addLayout( Heading );
            for( auto* Line : QList<QLabel*>{ title_, subtitle_, description_ } )
            {
                Line->setTextFormat( Qt::PlainText );
                Line->setAlignment( Qt::AlignCenter );
                Line->setWordWrap( true );
                auto Policy = Line->sizePolicy();
                Policy.setHorizontalPolicy( QSizePolicy::Ignored );
                Line->setSizePolicy( Policy );
                Heading->addWidget( Line );
            }
            title_->setObjectName( "hc.git.setup.title" );
            subtitle_->setObjectName( "hc.git.setup.repository" );
            description_->setObjectName( "hc.git.setup.description" );
            description_->setTone( Label::Secondary );
            description_->setWordWrap( true );
            UseBodyFont( description_ );
            connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this] { updateTitleFont(); } );
            Rows->addWidget( details_ );
            Rows->addWidget( progress_ );
            auto* Steps = new QGridLayout( progress_ );
            Steps->setContentsMargins( 0, 4, 0, 0 );
            Steps->setHorizontalSpacing( 8 );
            Steps->setRowMinimumHeight( 1, 4 );
            Steps->setVerticalSpacing( 0 );
            Steps->setColumnStretch( 1, 1 );
            progress_->setFixedWidth( 440 );
            Rows->setAlignment( progress_, Qt::AlignHCenter );
            bar_->setThickness( fm::ui::ProgressBar::ThinBar );
            bar_->setFixedHeight( 4 );
            Steps->addWidget( bar_, 0, 0, 1, 3 );
            for( int I = 0; I < 4; ++I )
            {
                Steps->addWidget( marks_[I] = new StepMark, I + 2, 0, Qt::AlignCenter );
                Steps->addWidget( steps_[I] = new Label, I + 2, 1 );
                Steps->addWidget( sizes_[I] = new Label, I + 2, 2, Qt::AlignRight );
                marks_[I]->setObjectName( "hc.git.setup.mark" + QString::number( I ) );
                steps_[I]->setObjectName( "hc.git.setup.step" + QString::number( I ) );
                steps_[I]->setMinimumHeight( 32 );
                sizes_[I]->setTone( Label::Secondary );
                UseBodyFont( sizes_[I] );
            }
            auto* Flow = new fm::ui::FlowLayout( 8, 8 );
            Flow->setLineAlignment( Qt::AlignHCenter | Qt::AlignVCenter );
            Rows->addLayout( Flow );
            Rows->addStretch();
            const auto Add = [&]( const QString& Name, const QString& Text, auto Action ) {
                auto* Item = new Button( Text );
                Item->setObjectName( "hc.git.setup." + Name );
                Item->setAutoDefault( false );
                Flow->addWidget( Item );
                connect( Item, &QPushButton::clicked, this, Action );
                return Item;
            };
            download_ = Add( "download", {}, [this] { start(); } );
            download_->setRole( Button::Primary );
            download_->setIconSize( QSize( 16, 16 ) );
            choose_ = Add( "choose", tr( "git.exe 고르기(&F)…" ), [this] { choose(); } );
            web_ = Add( "web", tr( "설치 페이지 열기(&W)" ), [] {
                QDesktopServices::openUrl( QUrl( "https://git-scm.com/downloads/win" ) );
            } );
            offline_ = Add( "offline", tr( "받은 파일로 설치(&F)…" ), [this] { setup::ChooseFiles( this ); } );
            copy_ = Add( "copy", tr( "받을 주소 복사(&L)" ), [] {
                QStringList Urls;
                for( auto Which : { Part::Git, Part::Lfs } ) Urls.append( QString::fromLatin1( PartInfo( Which ).url_ ) );
                QApplication::clipboard()->setText( Urls.join( '\n' ) );
            } );
            stop_ = Add( "stop", tr( "중지(&S)" ), [this] { installer_.Cancel(); } );
            settings_ = Add( "settings", tr( "설정 열기(&E)…" ), [this] { emit sigSettings(); } );
            no_ = Add( "decline", tr( "신뢰 안 함(&N)" ), [this] { declined_ = true; refresh(); } );
            no_->setRole( Button::Primary );
            trust_ = Add( "trust", tr( "이 저장소 신뢰(&T)" ), [this] { allow(); } );
            connect( &installer_, &RuntimeInstaller::sigChanged, this, [this] {
                if( !active_ || untrusted_ ) return;
                if( setup::Busy() ) watching_ = true;
                refresh();
            } );
            connect( &installer_, &RuntimeInstaller::sigReady, this, [this] {
                if( !active_ || untrusted_ || !watching_ ) return;
                watching_ = false;
                if( installer_.Parts().contains( Part::Git ) || installer_.Parts().isEmpty() ) ready();
                else refresh();
            } );
        }

        bool ShowFor( const storage::Error& Failure, const QString& Path ) override
        {
            lookup_.Cancel();
            untrusted_ = Failure.code_ == code::Untrusted;
            old_ = Failure.code_ == code::ProgramOld;
            active_ = untrusted_ || old_ || Failure.code_ == code::ProgramMissing;
            if( !active_ ) return false;
            declined_ = false;
            candidate_.reset();
            warning_.clear();
            text_ = Describe( Failure );
            watching_ = setup::Busy() || installer_.State() == RuntimeState::Failed;
            const auto Policy = Settings()["acquire"].toString();
            never_ = Policy == "never";
            if( untrusted_ )
            {
                const auto Location = Failure.nativePath_.empty() ? Path : QString::fromStdString( Failure.nativePath_ );
                lookup_.Run( [Location]( const OperationContext& ) { return FindCandidate( Location, true ); },
                    [this]( std::optional<Candidate> Info ) {
                        candidate_ = Info;
                        if( !Info ) warning_ = tr( "저장소 위치를 확인한 뒤 다시 시도하세요." );
                        refresh();
                    } );
            }
            else if( Policy == "auto" && !watching_ ) start();
            refresh();
            return true;
        }

    private:
        void ready()
        {
            active_ = false;
            emit sigReady();
        }
        void start()
        {
            if( never_ ) return;
            warning_.clear();
            installer_.Install( { Part::Git, Part::Lfs } );
        }
        void allow()
        {
            if( !candidate_ ) return;
            const auto Path = candidate_->bare_ ? candidate_->gitDirectory_ : candidate_->workTree_;
            if( RepositoryRegistry::Shared().Trust( Path ) ) return ready();
            warning_ = tr( "신뢰 목록을 저장하지 못했습니다. 설정 폴더의 쓰기 권한을 확인하세요." );
            refresh();
        }
        void choose()
        {
            const auto File = setup::ChooseProgram( this );
            if( File.isEmpty() ) return;
            choose_->setEnabled( false );
            lookup_.Run( [File]( const OperationContext& Context ) { return setup::CheckProgram( File, Context ); },
                [this, File]( const QString& Problem ) {
                    choose_->setEnabled( true );
                    warning_ = Problem;
                    if( warning_.isEmpty() )
                    {
                        if( setup::SaveProgram( File ) ) return ready();
                        warning_ = tr( "Git 프로그램 경로를 설정에 저장하지 못했습니다." );
                    }
                    refresh();
                }, std::chrono::seconds( 10 ) );
        }

        void progress()
        {
            const auto Status = read_( installer_ );
            const auto Total = Status.total_;
            const auto Received = Status.received_;
            const auto State = Status.state_;
            description_->setText( Total ? tr( "%1 / %2 MB" ).arg( Megabytes( Received ), Megabytes( Total ) ) : tr( "원본과 같은지 확인" ) );
            bar_->setRange( 0, int( Total ) );
            bar_->setValue( int( Received ) );
            const auto& Parts = Status.parts_;
            for( int I = 0; I < 4; ++I )
            {
                const bool Visible = I >= 2 || I < Parts.size();
                marks_[I]->setVisible( Visible );
                steps_[I]->setVisible( Visible );
                sizes_[I]->setVisible( Visible );
                if( !Visible ) continue;
                bool Done, Active;
                if( I < 2 )
                {
                    const auto Which = Parts.at( I );
                    const bool Current = Which == Status.current_;
                    Active = Current && State == RuntimeState::Downloading;
                    Done = Status.finished_.contains( Which ) || ( Current && !Active );
                    steps_[I]->setText( partTitle( Which ) + ( Active ? tr( " 받는 중" ) : QString{} ) );
                    sizes_[I]->setText( ( Active ? Megabytes( Status.partReceived_ ) + " / " : QString{} )
                                        + tr( "%1 MB" ).arg( Megabytes( PartInfo( Which ).bytes_ ) ) );
                }
                else
                {
                    steps_[I]->setText( I == 2 ? tr( "원본과 같은지 확인" ) : tr( "전용 폴더에 풀기" ) );
                    Active = State == ( I == 2 ? RuntimeState::Verifying : RuntimeState::Unpacking );
                    Done = I == 2 && State == RuntimeState::Unpacking;
                }
                marks_[I]->Set( Done, Active );
                steps_[I]->setTone( Done || Active ? Label::Default : Label::Secondary );
                steps_[I]->setTextRole( Active ? Label::Heading : Label::Body );
                if( !Active ) steps_[I]->setFont( QApplication::font() );
            }
        }
        void updateTitleFont()
        {
            const bool Full = !details_->isHidden();
            title_->setFont( fm::style::pixelFont( QApplication::font(), Full ? 20 : 16, Full ? QFont::Normal : QFont::DemiBold ) );
        }
        void refresh()
        {
            const bool Running = !untrusted_ && setup::Busy();
            const bool Failed = !untrusted_ && watching_ && installer_.State() == RuntimeState::Failed;
            const bool Idle = !untrusted_ && !Running && !Failed;
            const bool Mismatch = installer_.Error() == RuntimeError::Mismatch;
            auto Text = text_;
            if( Running )
            {
                Text.title_ = tr( "Git을 준비하는 중" );
                progress();
            }
            else if( Failed )
            {
                Text.title_ = Mismatch ? tr( "받은 파일이 원본과 달라 지웠습니다" ) :
                    installer_.Error() == RuntimeError::Network ? tr( "Git을 내려받지 못했습니다" ) : tr( "Git을 설치하지 못했습니다" );
                Text.detail_ = installer_.ErrorText();
            }
            else if( never_ && !untrusted_ )
                Text.detail_ = tr( "설정 › 도구 › Git에서 ‘내려받지 않음’을 선택했습니다. 설치된 git.exe를 고르세요." );
            else if( untrusted_ && declined_ )
                Text.detail_ = tr( "신뢰하지 않아도 파일은 볼 수 있습니다. Git 표시와 커밋 폴더만 쓰지 못합니다." );
            const bool Full = Idle && !old_ && !never_;
            content_->setMaximumWidth( Failed && installer_.Error() == RuntimeError::Network ? 464 : 560 );
            description_->setContentsMargins( 0, 0, 0, Full || Running ? 0 : 4 );
            title_->setText( Text.title_ );
            if( !Running ) description_->setText( setup::WrapPath( warning_.isEmpty() || Failed ? Text.detail_ : warning_ ) );
            subtitle_->setVisible( untrusted_ && candidate_.has_value() );
            if( candidate_ ) subtitle_->setText( setup::WrapPath( setup::TrustSubtitle( *candidate_ ) ) );
            details_->setVisible( Full );
            updateTitleFont();
            progress_->setVisible( Running );
            download_->setVisible( !untrusted_ && !Running && !never_ );
            if( Full == download_->icon().isNull() )
                download_->setIcon( Full ? PictureIcon( Picture::Download, download_ ) : QIcon{} );
            download_->setText( Failed ? ( Mismatch ? tr( "다시 받기(&R)" ) : tr( "다시 시도(&R)" ) )
                                       : old_ ? tr( "전용 Git 내려받기(&G)" ) : setup::DownloadText() );
            choose_->setVisible( Idle );
            choose_->setEnabled( !lookup_.Running() );
            web_->setVisible( Full );
            settings_->setVisible( !untrusted_ && !Running && never_ );
            offline_->setVisible( Failed );
            copy_->setVisible( Failed && !never_ && installer_.Error() == RuntimeError::Network );
            stop_->setVisible( Running );
            no_->setVisible( untrusted_ && !declined_ );
            trust_->setVisible( untrusted_ );
            trust_->setEnabled( candidate_.has_value() );
            setFocusProxy( untrusted_ ? ( declined_ ? trust_ : no_ ) : Running ? stop_ : never_ ? ( Idle ? choose_ : offline_ ) : download_ );
        }

        setup::ReadProgress read_;
        Latest lookup_{ this };
        RuntimeInstaller& installer_ = RuntimeInstaller::Shared();
        std::optional<Candidate> candidate_;
        bool active_ = false, old_ = false, untrusted_ = false, watching_ = false, never_ = false, declined_ = false;
        ErrorText text_;
        QString warning_;
        QWidget* content_ = new QWidget;
        QLabel *title_ = new QLabel, *subtitle_ = new QLabel;
        Label* description_ = new Label;
        QWidget *details_ = details(), *progress_ = new QWidget;
        DownloadBar* bar_ = new DownloadBar;
        StepMark* marks_[4];
        Label *steps_[4], *sizes_[4];
        Button *download_, *choose_, *web_, *offline_, *copy_, *stop_, *settings_, *no_, *trust_;
    };
}

SetupPage* setup::CreatePage( QWidget* Parent, ReadProgress Read ) { return new Preparation( Parent, Read ); }

SetupPage* MakeSetupPage( QWidget* Parent )
{
    return setup::CreatePage( Parent, []( const RuntimeInstaller& Installer ) {
        return setup::Progress{ Installer.State(), Installer.Parts(), Installer.Finished(), Installer.CurrentPart(),
            Installer.Received(), Installer.Total(), Installer.PartReceived() };
    } );
}
}
