#include "stdafx.h"
#include "gitFixture.hpp"

/// 모듈
#include "UniqueLibs/git/runtime/gitDistribution.hpp"
#include "UniqueLibs/git/ui/gitErrorText.hpp"
#include "UniqueLibs/git/ui/settingsPage.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "tests/remote/captureBoard.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/DialogHeader.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <QtNetwork>
#include <QtTest>
#include <cstdio>
#include <thread>

using namespace hc::git;
using namespace hc::git::ui;

namespace
{
    runtime::Distribution LocalGit = runtime::MinGit, LocalLfs = runtime::Lfs;
    QJsonObject Options;

    void paintBoard( QWidget& Page, QString Name )
    {
        QTest::qWait( 40 );
        const auto Output = qEnvironmentVariable( "HC_GIT_SETUP_CAPTURE" );
        if( Output.isEmpty() ) return;
        QVERIFY( QDir().mkpath( Output ) );
        auto& Theme = fm::style::ThemeManager::instance();
        const auto Scheme = Theme.scheme() == fm::style::ThemeManager::Scheme::Dark ? "dark" : "light";
        QVERIFY( Page.grab().save( Output + "/setup-" + Name + "-" + Scheme + ".png" ) );
    }

    void keyboard( QWidget* Page )
    {
        if( qobject_cast<SetupPage*>( Page ) )
        {
            for( auto* Line : Page->findChildren<QLabel*>() )
            {
                if( !Line->isVisible() || Line->text().isEmpty() ) continue;
                const auto Bounds = QRect( Line->mapTo( Page, QPoint() ), Line->size() );
                QVERIFY2( Page->rect().contains( Bounds ), qPrintable( Line->objectName() ) );
                if( Line->wordWrap() ) QVERIFY( Line->heightForWidth( Line->width() ) <= Line->height() );
            }
        }
        Page->activateWindow();
        QTest::qWait( 25 );
        QSet<QKeySequence> Keys;
        QSet<QWidget*> Missing;
        for( auto* Item : Page->findChildren<QAbstractButton*>() )
        {
            if( !Item->isVisible() || !Item->isEnabled() ) continue;
            if( Item->text().isEmpty() )
            {
                if( qobject_cast<QCheckBox*>( Item ) ) Missing.insert( Item );
                continue;
            }
            const auto Key = QKeySequence::mnemonic( Item->text() );
            QVERIFY2( !Key.isEmpty(), qPrintable( Item->text() ) );
            QVERIFY2( !Keys.contains( Key ), qPrintable( Item->text() ) );
            Keys.insert( Key );
            Missing.insert( Item );
            const auto Top = Item->mapTo( Page, QPoint() );
            QVERIFY2( Page->rect().contains( QRect( Top, Item->size() ) ), qPrintable( Item->text() ) );
        }
        QVERIFY( !Missing.isEmpty() );
        QWidget* Focus = *Missing.begin();
        Focus->setFocus( Qt::TabFocusReason );
        for( int I = 0; I < 80; ++I )
        {
            auto* Current = Page->focusWidget();
            if( Current ) Missing.remove( Current );
            QTest::keyClick( Current ? Current : Page, Qt::Key_Tab );
        }
        for( auto* Item : Missing ) qWarning() << "Tab:" << Item->objectName();
        QVERIFY( Missing.isEmpty() );
    }

    QPushButton* action( QWidget& Page, const QString& Key )
    {
        return Page.findChild<QPushButton*>( "hc.git.setup." + Key );
    }

    QRectF bounds( const QWidget* Widget, const QWidget* Page )
    {
        return { QPointF( Widget->mapTo( Page, QPoint() ) ), QSizeF( Widget->size() ) };
    }

    qreal firstLine( const QLabel* Line, const QWidget* Page )
    {
        // 여러 줄인 설명은 첫째 줄의 가운데를 잰다. 단추 앞의 여백은 글자 높이에서 뺀다.
        const int Text = Line->heightForWidth( Line->width() ) - Line->contentsMargins().bottom();
        const int Rest = qMax( 0, Text - Line->fontMetrics().height() );
        return bounds( Line, Page ).center().y() - ( Rest + Line->contentsMargins().bottom() ) / 2.0;
    }

    void checkIntro( QWidget* Page, qreal Spacing )
    {
        auto* Title = Page->findChild<QLabel*>( "hc.git.setup.title" );
        auto* Body = Page->findChild<QLabel*>( "hc.git.setup.description" );
        QVERIFY( Title && Body );
        const auto Gap = firstLine( Body, Page ) - bounds( Title, Page ).center().y();
        qInfo() << "title to first line" << Gap;
        QCOMPARE( Gap, Spacing );
    }

    QRect inkBounds( const QImage& Image )
    {
        const auto Background = Image.pixelColor( 0, 0 );
        QRect Ink;
        for( int Y = 0; Y < Image.height(); ++Y )
            for( int X = 0; X < Image.width(); ++X )
            {
                const auto Pixel = Image.pixelColor( X, Y );
                const int Distance = qAbs( Pixel.red() - Background.red() ) + qAbs( Pixel.green() - Background.green() )
                    + qAbs( Pixel.blue() - Background.blue() );
                if( Distance > 18 ) Ink |= QRect( X, Y, 1, 1 );
            }
        return Ink;
    }

    void checkTick( const QImage& Image )
    {
        QCOMPARE( Image.size(), QSize( 16, 16 ) );
        QCOMPARE( inkBounds( Image ), QRect( 1, 1, 14, 14 ) );
        qInfo() << "check" << inkBounds( Image );
        // 원 테두리 안은 비어 있고 가운데에만 체크 획이 있다.
        const auto Background = Image.pixelColor( 0, 0 );
        QCOMPARE( Image.pixelColor( 3, 8 ), Background );
        QCOMPARE( Image.pixelColor( 12, 8 ), Background );
        QVERIFY( Image.pixelColor( 7, 9 ) != Background );
    }

    void checkPackages( QWidget* Page )
    {
        checkIntro( Page, 32.5 );
        auto* Download = action( *Page, "download" );
        QVERIFY( Download && !Download->icon().isNull() );
        QCOMPARE( Download->iconSize(), QSize( 16, 16 ) );
        const auto Button = Download->grab().toImage();
        QCOMPARE( Button.height(), 32 );
        const auto Icon = Download->icon().pixmap( 16 ).toImage();
        QCOMPARE( Icon.size(), QSize( 16, 16 ) );
        // 화살촉과 받침 선이 떨어져 있어야 한다. 세로획의 두 열을 합쳐 선의 두께도 확인한다.
        const auto Stroke = ( Icon.pixelColor( 7, 5 ).alpha() + Icon.pixelColor( 8, 5 ).alpha() ) / 255.0;
        QVERIFY( qAbs( Stroke - 1.25 ) < 0.1 );
        QVERIFY( Icon.pixelColor( 5, 8 ).alpha() && Icon.pixelColor( 10, 8 ).alpha() );
        for( int X = 4; X <= 11; ++X )
        {
            QVERIFY( Icon.pixelColor( X, 12 ).alpha() < 32 );  // 1.2 px 선 가장자리의 안티앨리어싱
            const auto Ink = fm::style::themeColorsFor( Download )[fm::style::Token::OnAccent];
            QCOMPARE( Icon.pixelColor( X, 13 ), Ink );
            QCOMPARE( Button.pixelColor( X + 16, 21 ), Ink );
        }

        auto* Card = Page->findChild<fm::ui::Card*>();
        QVERIFY( Card );
        QList<int> Lines;
        for( auto* Line : Card->findChildren<QLabel*>() )
        {
            const auto Box = bounds( Line, Card );
            // 시안의 두 번째 열은 카드 왼쪽에서 1295 - 1158 = 137 px 떨어져 있다.
            if( Line->isVisible() && Box.x() == 137 )
                Lines.append( qRound( Box.center().y() ) );
        }
        std::sort( Lines.begin(), Lines.end() );
        QVERIFY( !Lines.isEmpty() );
        const auto Start = Lines.first();
        for( auto& Y : Lines ) Y -= Start;
        qInfo() << "package rows" << Lines << "card" << bounds( Card, Page ) << "download" << bounds( Download, Page );
        QCOMPARE( Lines, QList<int>( { 0, 24, 52, 80, 100, 128 } ) );
        QCOMPARE( Card->size(), QSize( 560, 182 ) );
        QCOMPARE( bounds( Card, Page ).left(), 193.0 );
        QVERIFY( qAbs( bounds( Card, Page ).top() - 306.5 ) <= 0.5 );
    }

    void checkDownload( QWidget* Page, QImage& Completed )
    {
        using fm::style::Token;
        checkIntro( Page, 29.5 );
        auto* Body = Page->findChild<QLabel*>( "hc.git.setup.description" );
        auto* Bar = Page->findChild<QProgressBar*>();
        QVERIFY( Body && Bar );
        const auto& Colors = fm::style::themeColorsFor( Bar );
        const auto Track = bounds( Bar, Page );
        QCOMPARE( Bar->size(), QSize( 440, 4 ) );
        QCOMPARE( Track.left(), 110.0 );
        // 투명한 표시만 grab하면 조상 위젯이 칠한 Surface 대신 창 바탕으로 합성된다.
        const auto Shot = Page->grab().toImage();
        // 글자는 줄 상자의 중심, 막대는 시안 측정과 같이 칠한 첫 픽셀과 마지막 픽셀의 중간을 쓴다.
        const auto Area = Track.toRect().adjusted( -1, -1, 1, 1 );
        const auto Ink = inkBounds( Shot.copy( Area ) ).translated( Area.topLeft() );
        QCOMPARE( Ink, QRect( 110, 98, 440, 4 ) );
        const auto Y = ( Ink.top() + Ink.bottom() ) / 2.0;
        const auto Gap = Y - bounds( Body, Page ).center().y();
        qInfo() << "numbers to progress" << Gap << "track" << Ink;
        QCOMPARE( Gap, 27.5 );
        const auto Image = Shot.copy( Track.toRect() );
        QCOMPARE( Image.size(), QSize( 440, 4 ) );
        for( int Row = 0; Row < 4; ++Row )
        {
            QCOMPARE( Image.pixelColor( 100, Row ), Colors[Token::Accent] );
            QCOMPARE( Image.pixelColor( 425, Row ), Colors[Token::Grid] );
        }
        for( int I = 0; I < 4; ++I )
        {
            const auto Number = QString::number( I );
            auto* Step = Page->findChild<QLabel*>( "hc.git.setup.step" + Number );
            auto* Mark = Page->findChild<QWidget*>( "hc.git.setup.mark" + Number );
            QVERIFY( Step && Mark && Step->isVisible() && Mark->isVisible() );
            const auto Line = bounds( Step, Page );
            const auto Box = bounds( Mark, Page );
            if( !I ) qInfo() << "progress to step" << Line.center().y() - Y << "mark" << Box << "text" << Line;
            QCOMPARE( Line.center().y() - Y, 22.5 + 32 * I );
            QCOMPARE( Line.left() - Track.left(), 24.0 );
            QCOMPARE( Box.left(), Track.left() );
            QCOMPARE( Box.center().y(), Line.center().y() );
            const auto Icon = Shot.copy( Box.toRect() );
            if( !I ) Completed = Icon;
            else
            {
                QCOMPARE( inkBounds( Icon ), QRect( 4, 4, 8, 8 ) );
                QCOMPARE( Icon.pixelColor( 8, 8 ), Colors[I == 1 ? Token::Accent : Token::Surface] );
            }
        }
        QCOMPARE( action( *Page, "stop" )->width(), 88 );
    }

    void chooseFile( const QString& Path )
    {
        QTimer::singleShot( 25, qApp, [Path] {
            auto* Dialog = qobject_cast<QFileDialog*>( QApplication::activeModalWidget() );
            QVERIFY( Dialog );
            QTimer::singleShot( 3000, Dialog, &QDialog::reject );
            // 직전 폴더와 같으면 포커스가 있는 파일명 칸을 selectFile이 바꾸지 않는다.
            auto* Name = Dialog->findChild<QLineEdit*>( "fileNameEdit" );
            QVERIFY( Name );
            Name->setText( QDir::toNativeSeparators( Path ) );
            static_cast<QDialog*>( Dialog )->accept();
        } );
    }

    hc::storage::Error failure( const char* Code )
    {
        hc::storage::Error Error;
        Error.code_ = Code;
        return Error;
    }
}

// 이 실행 파일만 루프백 주소를 링크한다. 제품에는 시험 URL을 지정하는 환경 변수나 설정이 없다.
namespace hc::git::runtime
{
    const Distribution& Package( Part Which ) { return Which == Part::Git ? LocalGit : LocalLfs; }
}

class GitSetupUi final : public QObject
{
    Q_OBJECT
    QTcpServer server_;
    QByteArray url_;
    QByteArray response_;
    int requests_ = 0;
    QString repo_;
    RuntimeInstaller& installer_ = RuntimeInstaller::Shared();

private slots:
    void initTestCase()
    {
        hc::test::IsolateGit();
        QVERIFY( QDir::isAbsolutePath( RuntimeFolder() ) );
        repo_ = RuntimeFolder() + "/PhotoNote";
        QVERIFY( QDir().mkpath( repo_ ) );
        hc::test::RunGit( repo_, { "init", "-q" } );
        QVERIFY( server_.listen( QHostAddress::LocalHost ) );
        url_ = "http://127.0.0.1:" + QByteArray::number( server_.serverPort() ) + "/setup";
        LocalGit.part_.url_ = LocalLfs.part_.url_ = url_.constData();
        connect( &server_, &QTcpServer::newConnection, this, [this] {
            auto* Client = server_.nextPendingConnection();
            connect( Client, &QTcpSocket::disconnected, Client, &QObject::deleteLater );
            connect( Client, &QTcpSocket::readyRead, this, [this, Client] {
                Client->readAll();
                ++requests_;
                if( response_ == "stall" )
                {
                    Client->write( "HTTP/1.1 200 OK\r\nContent-Length: 52686313\r\n\r\n" );
                    Client->write( QByteArray( 4 * 1024 * 1024, 'X' ) );
                    return;
                }
                if( response_ == "404" ) Client->write( "HTTP/1.1 404 Missing\r\nContent-Length: 0\r\n\r\n" );
                else Client->write( "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nX" );
                Client->disconnectFromHost();
            }, Qt::SingleShotConnection );
        } );
        SetSettingsSource( [] { return Options; } );
    }
    void init() { Options = hc::defaults::Git(); }

    void cleanup()
    {
        // 중간의 화면 검사가 실패해도 루프백 응답을 기다리는 작업이 앱보다 오래 살아 있으면 안 된다.
        if( !setup::Busy() ) return;
        installer_.Cancel();
        QVERIFY( QTest::qWaitFor( [] { return !setup::Busy(); } ) );
    }

    void errors()
    {
        for( const auto* Code : { code::ProgramMissing, code::ProgramOld, code::Untrusted, code::NotRepository,
                code::RepositoryMissing, code::CommitMissing, code::PathMissing, code::ObjectMissing, code::LfsPointer,
                code::LfsMissing, code::Submodule, code::Locked, code::TimedOut, code::Failed } )
        {
            const auto Text = Describe( failure( Code ) );
            QVERIFY( !Text.title_.isEmpty() && !Text.detail_.isEmpty() );
        }
        QVERIFY( Describe( failure( code::ProgramOld ) ).detail_.contains( MinimumVersion().toString() ) );
        QVERIFY( setup::CheckProgram( hc::test::GitProgram(), {} ).isEmpty() );
        QVERIFY( !setup::CheckProgram( repo_ + "/git.exe", {} ).isEmpty() );
        QVERIFY( setup::SaveProgram( hc::test::GitProgram() ) );
        hc::settings::Repository Fresh( hc::settings::Paths().directory_ );
        const auto Saved = Fresh.Read( hc::settings::Section::General ).toObject()["git"].toObject();
        QCOMPARE( Saved["program"].toString(), "path" );
        QCOMPARE( Saved["programPath"].toString(), hc::test::GitProgram() );
    }
    void screens_data()
    {
        QTest::addColumn<bool>( "dark" );
        QTest::newRow( "light" ) << false;
        QTest::newRow( "dark" ) << true;
    }
    void screens()
    {
        QFETCH( bool, dark );
        using Manager = fm::style::ThemeManager;
        Manager::instance().setScheme( dark ? Manager::Scheme::Dark : Manager::Scheme::Light );
        const auto Initial = requests_;
        std::unique_ptr<SetupPage> Page( MakeSetupPage() );
        Page->resize( 946, 750 );
        QVERIFY( !Page->ShowFor( failure( code::NotRepository ), repo_ ) );
        QVERIFY( Page->ShowFor( failure( code::ProgramMissing ), repo_ ) );
        Page->show();
        paintBoard( *Page, "missing" );
        checkPackages( Page.get() );
        if( QTest::currentTestFailed() ) return;
        auto* Title = Page->findChild<QLabel*>( "hc.git.setup.title" );
        auto* Body = Page->findChild<QLabel*>( "hc.git.setup.description" );
        QVERIFY( Title && Body );
        QCOMPARE( Title->font().weight(), QFont::Normal );
        QCOMPARE( Body->palette().color( QPalette::WindowText ), fm::style::themeColorsFor( Body )[fm::style::Token::Fg2] );
        QCOMPARE( QFontInfo( Body->font() ).pixelSize(), QFontInfo( QApplication::font() ).pixelSize() );
        keyboard( Page.get() );
        Page->resize( 480, 620 );
        paintBoard( *Page, "narrow" );
        keyboard( Page.get() );
        QVERIFY( action( *Page, "download" )->isVisible() );
        Page->resize( 660, 182 );
        // 이 실행 파일의 --version 응답을 실제 탐색기로 읽어 오래된 버전이 안내에 나오는지 확인한다.
        const auto Found = FindProgram( { { "program", "path" }, { "programPath", QCoreApplication::applicationFilePath() } }, {} );
        QCOMPARE( Found.skippedVersion_, QVersionNumber( 2, 30, 0 ) );
        QVERIFY( Page->ShowFor( failure( code::ProgramOld ), repo_ ) );
        QVERIFY( Body->text().startsWith( "2.30.0 · " ) );
        QCOMPARE( Title->font().weight(), QFont::DemiBold );
        paintBoard( *Page, "old" );
        checkIntro( Page.get(), 29.5 );
        keyboard( Page.get() );
        QCOMPARE( requests_, Initial );
        Options["acquire"] = "never";
        QVERIFY( Page->ShowFor( failure( code::ProgramMissing ), repo_ ) );
        QVERIFY( !action( *Page, "download" )->isVisible() );
        QVERIFY( !OfferLfs( Page.get(), "PhotoNote", 6 ) );
        paintBoard( *Page, "never" );
        keyboard( Page.get() );
        QCOMPARE( requests_, Initial );
        Options["acquire"] = "ask";
        Page->resize( 480, 480 );
        QVERIFY( Page->ShowFor( failure( code::Untrusted ), repo_ ) );
        QTRY_VERIFY( action( *Page, "trust" )->isEnabled() );
        paintBoard( *Page, "trust-page" );
        keyboard( Page.get() );
        auto* Path = Page->findChild<QLabel*>( "hc.git.setup.repository" );
        QVERIFY( Path && Path->isVisible() && Path->wordWrap() );
        const auto TextBounds = Path->fontMetrics().boundingRect( Path->rect(), Qt::TextWordWrap, Path->text() );
        QVERIFY( TextBounds.width() <= Path->width() );
        QVERIFY( TextBounds.height() <= Path->height() );
        QSignalSpy Ready( Page.get(), &SetupPage::sigReady );
        action( *Page, "decline" )->click();
        QVERIFY( !RepositoryRegistry::Shared().IsTrusted( repo_ ) );
        action( *Page, "trust" )->click();
        QCOMPARE( Ready.size(), 1 );
        QVERIFY( RepositoryRegistry::Shared().IsTrusted( repo_ ) );
        RepositoryRegistry::Shared().Distrust( repo_ );

        Candidate Example;
        Example.workTree_ = "E:/공유/PhotoNote";
        Example.ownerName_ = "STUDIO\\jiwoo";
        auto Dialog = [&]( const QString& Name, const QString& Default ) {
            QTimer::singleShot( 40, this, [Name, Default] {
                auto* Active = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
                QVERIFY( Active );
                QTimer::singleShot( 2000, Active, &QDialog::reject );
                auto* Primary = Active->findChild<QPushButton*>();
                for( auto* Button : Active->findChildren<QPushButton*>() )
                    if( Button->isDefault() ) Primary = Button;
                QVERIFY( Primary );
                QVERIFY2( Primary->text().contains( Default ), qPrintable( Primary->text() ) );
                paintBoard( *Active, Name );
                keyboard( Active );
                Active->reject();
            } );
        };
        Dialog( "trust", "(&N)" );
        QVERIFY( !ConfirmTrust( Page.get(), Example ) );
        Dialog( "lfs", "(&G)" );
        QVERIFY( !OfferLfs( Page.get(), "PhotoNote", 6 ) );
        QCOMPARE( requests_, Initial );

        const auto Trusted = hc::defaults::GitRepositoriesFile( hc::settings::Paths().directory_ );
        hc::test::WriteFile( Trusted, QJsonDocument( QJsonObject{ { "repositories", QJsonArray{} }, { "trusted", QJsonArray{
            QJsonObject{ { "path", "C:/Projects/PhotoNote" }, { "time", "2026-12-08T09:00:00Z" } },
            QJsonObject{ { "path", "E:/공유/Tools" }, { "time", "2026-12-11T09:00:00Z" } } } } } ).toJson() );
        QImage Installed, Completed;
        for( auto Source : { ProgramSource::Installed, ProgramSource::Downloaded, ProgramSource::None } )
        {
            const auto Name = Source == ProgramSource::None ? "none" : Source == ProgramSource::Downloaded ? "downloaded" : "installed";
            auto Find = [Source]( const QJsonObject&, const OperationContext& ) {
                setup::ProgramState Status;
                if( Source != ProgramSource::None )
                {
                    Status.lookup_.program_ = { Source, "C:/Program Files/Git/cmd/git.exe",
                        Source == ProgramSource::Installed ? QVersionNumber( 2, 55, 0 ) : QVersionNumber( 2, 56, 1 ), "git-lfs.exe" };
                    if( Source == ProgramSource::Downloaded ) Status.local_.git_ = "git.exe";
                }
                return Status;
            };
            std::unique_ptr<SettingsPage> Panel( setup::CreateSettings( nullptr, Find ) );
            Panel->Load( {} );
            Panel->resize( 1017, 702 );
            Panel->show();
            auto* State = Panel->findChild<QLabel*>( "hc.settings.git.state" );
            QVERIFY( State );
            QTRY_VERIFY( State->text().contains( Source == ProgramSource::None ? "찾지 못함" :
                Source == ProgramSource::Downloaded ? "내려받은 Git" : "설치된 Git" ) );
            QTRY_VERIFY( Panel->findChild<QPushButton*>( "hc.settings.git.add" )->isEnabled() );
            paintBoard( *Panel, "settings-" + QString::fromLatin1( Name ) );
            if( Source == ProgramSource::Installed )
            {
                auto* Mark = Panel->findChild<QLabel*>( "hc.settings.git.mark" );
                QVERIFY( Mark && Mark->isVisible() );
                Installed = Panel->grab().toImage().copy( bounds( Mark, Panel.get() ).toRect() );
                QCOMPARE( State->x() - Mark->x(), 24 );
                QCOMPARE( bounds( Mark, Panel.get() ).center().y(), bounds( State, Panel.get() ).center().y() );
            }
            auto* Header = Panel->findChild<fm::ui::DialogHeader*>();
            auto* Trusted = Panel->findChild<QTreeWidget*>( "hc.settings.git.trusted" );
            QVERIFY( Header && Trusted );
            QCOMPARE( Panel->layout()->spacing(), 24 );
            QCOMPARE( Trusted->frameShape(), QFrame::NoFrame );
            QVERIFY( qobject_cast<fm::ui::Card*>( Trusted->parentWidget() ) );
            QCOMPARE( Trusted->geometry(), Trusted->parentWidget()->contentsRect() );
            const auto Selected = Trusted->visualItemRect( Trusted->currentItem() );
            QCOMPARE( Selected.width(), Trusted->viewport()->width() );
            const auto Shot = Trusted->viewport()->grab().toImage();
            const int Y = Selected.center().y();
            QCOMPARE( Shot.pixelColor( 1, Y ), Shot.pixelColor( Shot.width() - 2, Y ) );
            QVERIFY( Shot.pixelColor( 1, Y ) != Shot.pixelColor( 1, 12 ) );
            keyboard( Panel.get() );
            if( Source == ProgramSource::None )
            {
                auto* Choice = Panel->findChild<QComboBox*>( "hc.settings.git.acquire" );
                auto* Download = Panel->findChild<QPushButton*>( "hc.settings.git.download" );
                QVERIFY( Download->isVisible() );
                Choice->setCurrentIndex( Choice->findData( "never" ) );
                QVERIFY( !Download->isVisible() );
            }
        }

        Page->resize( 660, 310 );
        response_ = "stall";
        Options["acquire"] = "auto";
        QVERIFY( Page->ShowFor( failure( code::ProgramMissing ), repo_ ) );
        QTRY_VERIFY( installer_.Received() > 0 );
        // 실제로 멈춘 첫 파일은 중지·재시도 시험에 쓰고, 같은 설치를 보는 두 번째 창은 시안의 수신량으로 고정한다.
        {
            std::unique_ptr<SetupPage> Second( setup::CreatePage( nullptr, []( const RuntimeInstaller& Job ) {
                constexpr qint64 Received = 2200000;
                return setup::Progress{ Job.State(), Job.Parts(), { Part::Git }, Part::Lfs,
                    PartInfo( Part::Git ).bytes_ + Received, Job.Total(), Received };
            } ) );
            Second->resize( Page->size() );
            QVERIFY( Second->ShowFor( failure( code::ProgramMissing ), repo_ ) );
            Second->show();
            paintBoard( *Second, "downloading" );
            checkDownload( Second.get(), Completed );
            if( QTest::currentTestFailed() ) return;
        }
        int Previous = -1;
        for( int I = 0; I < 4; ++I )
        {
            auto* Step = Page->findChild<QLabel*>( "hc.git.setup.step" + QString::number( I ) );
            QVERIFY( Step && Step->isVisible() );
            QCOMPARE( QFontInfo( Step->font() ).pixelSize(), QFontInfo( QApplication::font() ).pixelSize() );
            if( I > 0 ) QCOMPARE( Step->y() - Previous, 32 );
            Previous = Step->y();
        }
        keyboard( Page.get() );
        action( *Page, "stop" )->click();
        QTRY_COMPARE( installer_.Error(), RuntimeError::Cancelled );
        Options["acquire"] = "ask";
        response_ = "404";
        Page->resize( 660, 182 );
        action( *Page, "download" )->click();
        QTRY_COMPARE( installer_.Error(), RuntimeError::Network );
        paintBoard( *Page, "network" );
        checkIntro( Page.get(), 29.5 );
        QVERIFY( Body->width() <= 480 );
        keyboard( Page.get() );
        QVERIFY( action( *Page, "copy" )->isVisible() );
        response_ = "wrong";
        action( *Page, "download" )->click();
        QTRY_COMPARE( installer_.Error(), RuntimeError::Mismatch );
        paintBoard( *Page, "mismatch" );
        checkIntro( Page.get(), 29.5 );
        keyboard( Page.get() );
        QVERIFY( !action( *Page, "copy" )->isVisible() );
        response_ = "stall";
        action( *Page, "download" )->click();
        installer_.Cancel();
        QTRY_COMPARE( installer_.Error(), RuntimeError::Cancelled );
        checkTick( Installed );
        checkTick( Completed );
    }

    void trustListLoading()
    {
        const auto File = hc::defaults::GitRepositoriesFile( hc::settings::Paths().directory_ );
        hc::test::WriteFile( File, R"({"repositories":[],"trusted":[]})" );
        HANDLE Input = INVALID_HANDLE_VALUE;
        QTRY_VERIFY( Input != INVALID_HANDLE_VALUE || ( Input = CreateFileW( qUtf16Printable( QDir::toNativeSeparators( File ) ), GENERIC_READ,
            0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr ) ) != INVALID_HANDLE_VALUE );
        // 호출 스레드에서 읽는 구현도 끝나게 잠금 시간을 제한한다.
        QSemaphore Release;
        std::jthread Unlock( [&] {
            Release.tryAcquire( 1, 1500 );
            CloseHandle( Input );
        } );
        QElapsedTimer Elapsed;
        Elapsed.start();
        std::unique_ptr<SettingsPage> Page( MakeSettingsPage() );
        Page->Load( {} );
        qInfo() << "settings open under registry lock (ms)" << Elapsed.elapsed();
        QVERIFY( Elapsed.elapsed() < 400 );
        auto* Status = Page->findChild<QLabel*>( "hc.settings.git.trustStatus" );
        auto* Add = Page->findChild<QPushButton*>( "hc.settings.git.add" );
        QVERIFY( Status && !Status->isHidden() && Status->text().contains( "읽는 중" ) );
        QVERIFY( Add && !Add->isEnabled() );
        QVERIFY( !Page->DeferSave( false ) );
        auto* Date = Page->findChild<QComboBox*>( "hc.settings.git.extractDate" );
        Date->setCurrentIndex( 2 );
        QJsonObject Draft;
        Page->Store( Draft );
        Page->Commit();
        QCOMPARE( Draft["git"].toObject()["extractDate"].toString(), "now" );
        Release.release();
        QTRY_VERIFY( Add->isEnabled() );
        QVERIFY( Status->text().contains( "없습니다" ) );
        QCOMPARE( Date->currentIndex(), 2 );
    }

    void trustListFailure()
    {
        const auto File = hc::defaults::GitRepositoriesFile( hc::settings::Paths().directory_ );
        const auto Restore = qScopeGuard( [&] { hc::test::WriteFile( File, R"({"repositories":[],"trusted":[]})" ); } );
        hc::test::WriteFile( File, "{" );
        std::unique_ptr<SettingsPage> Page( MakeSettingsPage() );
        Page->Load( {} );
        auto* Status = Page->findChild<QLabel*>( "hc.settings.git.trustStatus" );
        QVERIFY( Status );
        QTRY_VERIFY( Status->text().contains( "읽지 못" ) );
        QVERIFY( !Page->findChild<QPushButton*>( "hc.settings.git.add" )->isEnabled() );
        QVERIFY( !Page->DeferSave( true ) );
        Page->Commit();
        QFile Broken( File );
        QVERIFY( Broken.open( QIODevice::ReadOnly ) );
        QCOMPARE( Broken.readAll(), QByteArray( "{" ) );
        Broken.close();
        QVERIFY( QFile::remove( File ) );
        Page->Load( {} );
        QTRY_VERIFY( Status->text().contains( "없습니다" ) );
        QVERIFY( Page->findChild<QPushButton*>( "hc.settings.git.add" )->isEnabled() );
    }

    void pendingProgram_data()
    {
        QTest::addColumn<QString>( "action" );
        for( const char* Name : { "apply", "ok", "cancel", "invalid", "reload" } ) QTest::newRow( Name ) << QString::fromLatin1( Name );
    }

    void pendingProgram()
    {
        QFETCH( QString, action );
        std::unique_ptr<SettingsPage> Page( MakeSettingsPage() );
        Page->Load( {} );
        auto* Mode = Page->findChild<QComboBox*>( "hc.settings.git.program" );
        const auto Path = action == "invalid" ? QCoreApplication::applicationFilePath() : QDir::fromNativeSeparators( hc::test::GitProgram() );
        QJsonObject Draft;
        QSignalSpy Ready( Page.get(), &SettingsPage::saveReady );
        connect( Page.get(), &SettingsPage::saveReady, Page.get(), [&]( bool ) { Page->Store( Draft ); } );
        chooseFile( Path );
        Mode->activated( 1 );
        QVERIFY( !Mode->isEnabled() );
        auto* Status = Page->findChild<QLabel*>( "hc.settings.git.probeStatus" );
        QVERIFY( Status && !Status->isHidden() && Status->text().contains( "확인하는 중" ) );
        const bool Close = action != "apply";
        QVERIFY( Page->DeferSave( false ) );
        QVERIFY( Page->DeferSave( Close ) );
        QVERIFY( Status->text().contains( "적용" ) );
        QVERIFY( Draft.isEmpty() );
        if( action == "cancel" ) Page->CancelPending();
        if( action == "reload" ) Page->Load( {} );
        QTRY_VERIFY( Mode->isEnabled() );
        QVERIFY( !Page->DeferSave( false ) );
        if( action == "cancel" || action == "reload" || action == "invalid" )
        {
            QTest::qWait( 150 );
            QCOMPARE( Ready.size(), 0 );
            QVERIFY( Draft.isEmpty() );
            QCOMPARE( Mode->currentData().toString(), "auto" );
            if( action == "invalid" ) QVERIFY( !Status->isHidden() && Status->text().contains( "확인하지 못" ) );
            return;
        }
        QCOMPARE( Ready.size(), 1 );
        QCOMPARE( Ready.first().first().toBool(), Close );
        QCOMPARE( Draft["git"].toObject()["program"].toString(), "path" );
        QCOMPARE( Draft["git"].toObject()["programPath"].toString(), Path );
    }

    void pendingFolder()
    {
        std::unique_ptr<SettingsPage> Page( MakeSettingsPage() );
        Page->Load( {} );
        auto* Add = Page->findChild<QPushButton*>( "hc.settings.git.add" );
        QTRY_VERIFY( Add->isEnabled() );
        chooseFile( repo_ );
        Add->click();
        auto* Status = Page->findChild<QLabel*>( "hc.settings.git.trustStatus" );
        QVERIFY( Status && !Status->isHidden() && Status->text().contains( "찾는 중" ) );
        QVERIFY( !Page->DeferSave( false ) );
        Page->Load( {} );
        QTRY_VERIFY( Add->isEnabled() );
        QVERIFY( !Status->text().contains( "찾는 중" ) );
    }

    void trustWriteFailure()
    {
        auto& Registry = RepositoryRegistry::Shared();
        const auto Existing = repo_ + "/existing";
        QVERIFY( Registry.Distrust( repo_ ) );
        QVERIFY( Registry.Trust( Existing ) );
        std::unique_ptr<SettingsPage> Settings( MakeSettingsPage() );
        Settings->Load( {} );
        auto* List = Settings->findChild<QTreeWidget*>( "hc.settings.git.trusted" );
        QTRY_VERIFY( Settings->findChild<QPushButton*>( "hc.settings.git.add" )->isEnabled() );
        auto* Pending = new QTreeWidgetItem( List, { QDir::toNativeSeparators( repo_ ) } );
        Pending->setData( 0, Qt::UserRole, repo_ );
        std::unique_ptr<SetupPage> Page( MakeSetupPage() );
        Page->resize( 480, 480 );
        Page->show();
        QSignalSpy Ready( Page.get(), &SetupPage::sigReady );
        QVERIFY( Page->ShowFor( failure( code::Untrusted ), repo_ ) );
        auto* Allow = action( *Page, "trust" );
        QTRY_VERIFY( Allow->isEnabled() );

        // 읽기는 허용하고 저장 시의 이름 교체만 막아 실제 등록부의 실패 반환을 검사한다.
        const auto File = QDir::toNativeSeparators( hc::defaults::GitRepositoriesFile( hc::settings::Paths().directory_ ) );
        const auto Handle = CreateFileW( qUtf16Printable( File ), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
        QVERIFY( Handle != INVALID_HANDLE_VALUE );
        QStringList Warnings;
        int Prompts = 0;
        QTimer Answers;
        connect( &Answers, &QTimer::timeout, this, [&] {
            auto* Dialog = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
            if( !Dialog ) return;
            if( auto* Box = qobject_cast<QMessageBox*>( Dialog ) ) Warnings.append( Box->text() );
            else ++Prompts;
            Dialog->accept();
        } );
        Answers.start( 20 );
        {
            const auto Unlock = qScopeGuard( [Handle] { CloseHandle( Handle ); } );
            Candidate Info;
            Info.workTree_ = repo_;
            QVERIFY( !ConfirmTrust( Page.get(), Info ) );
            QCOMPARE( Prompts, 1 );
            QCOMPARE( Warnings.size(), 1 );
            QVERIFY( Warnings.last().contains( "추가하지 못했습니다" ) );

            Allow->click();
            QCOMPARE( Ready.size(), 0 );
            auto* Message = Page->findChild<QLabel*>( "hc.git.setup.description" );
            QVERIFY( Message && Message->isVisible() && Message->text().contains( "저장하지 못했습니다" ) );
            QVERIFY( !Registry.IsTrusted( repo_ ) );

            Settings->Commit();
            QCOMPARE( Warnings.size(), 2 );
            QVERIFY( Warnings.last().contains( "추가하지 못했습니다" ) );
            const auto Rows = List->findItems( QDir::toNativeSeparators( Existing ), Qt::MatchExactly );
            QCOMPARE( Rows.size(), 1 );
            delete Rows.first();
            Settings->Commit();
            QCOMPARE( Warnings.size(), 3 );
            QVERIFY( Warnings.last().contains( "빼지 못했습니다" ) );
            QVERIFY( Registry.IsTrusted( Existing ) && !Registry.IsTrusted( repo_ ) );
        }
        Settings->Commit();
        QCOMPARE( Warnings.size(), 3 );
        QVERIFY( !Registry.IsTrusted( Existing ) && Registry.IsTrusted( repo_ ) );
        Allow->click();
        QCOMPARE( Ready.size(), 1 );
    }

    void appliedSettings()
    {
        auto& Registry = RepositoryRegistry::Shared();
        Registry.Trust( repo_ );
        QVERIFY( Registry.IsTrusted( repo_ ) );
        std::unique_ptr<SettingsPage> Page( MakeSettingsPage() );
        QJsonObject General{ { "git", QJsonObject{ { "unknown", 7 } } } };
        Page->Load( General );
        auto* Drop = Page->findChild<QPushButton*>( "hc.settings.git.drop" );
        auto* List = Page->findChild<QTreeWidget*>( "hc.settings.git.trusted" );
        auto Remove = [&] {
            QTRY_VERIFY( Page->findChild<QPushButton*>( "hc.settings.git.add" )->isEnabled() );
            const auto Found = List->findItems( QDir::toNativeSeparators( repo_ ), Qt::MatchExactly );
            QVERIFY( !Found.isEmpty() );
            List->setCurrentItem( Found.first() );
            Drop->click();
        };
        Remove();
        QVERIFY( Registry.IsTrusted( repo_ ) );
        // 다른 페이지의 저장 실패 뒤 취소한 경우. Store만 호출하고 편집 내용을 버린다.
        auto Discarded = General;
        Page->Store( Discarded );
        QVERIFY( Registry.IsTrusted( repo_ ) );
        Page->Load( General );
        Remove();
        QSignalSpy Edits( Page.get(), &SettingsPage::edited );
        Page->findChild<QComboBox*>( "hc.settings.git.networkDrives" )->setCurrentIndex( 1 );
        Page->findChild<QComboBox*>( "hc.settings.git.extractDate" )->setCurrentIndex( 2 );
        Page->findChild<QComboBox*>( "hc.settings.git.extractContent" )->setCurrentIndex( 1 );
        Page->findChild<QComboBox*>( "hc.settings.git.openIn" )->setCurrentIndex( 1 );
        Page->findChild<QCheckBox*>( "hc.settings.git.branchButton" )->click();
        Page->findChild<QCheckBox*>( "hc.settings.git.lastChange" )->click();
        QCOMPARE( Edits.size(), 6 );
        // 폴더 선택을 마치고 적용을 기다리는 새 항목도 같은 경계에서 저장해야 한다.
        const auto Pending = repo_ + "/pending";
        auto* NewItem = new QTreeWidgetItem( List, { QDir::toNativeSeparators( Pending ) } );
        NewItem->setData( 0, Qt::UserRole, Pending );
        const auto Added = repo_ + "/other";
        Registry.Trust( Added );
        Page->Store( General );
        QVERIFY( Registry.IsTrusted( repo_ ) );
        QVERIFY( !Registry.IsTrusted( Pending ) );
        Page->Commit();
        QVERIFY( !Registry.IsTrusted( repo_ ) );
        QVERIFY( Registry.IsTrusted( Pending ) );
        QVERIFY( Registry.IsTrusted( Added ) );
        // 적용 후 다른 창에서 다시 허용한 항목을 다음 적용이 지우면 안 된다.
        Registry.Trust( repo_ );
        Page->Store( General );
        Page->Commit();
        QVERIFY( Registry.IsTrusted( repo_ ) );
        const auto Git = General["git"].toObject();
        QCOMPARE( Git["networkDrives"].toString(), "auto" );
        QCOMPARE( Git["extractDate"].toString(), "now" );
        QCOMPARE( Git["extractContent"].toString(), "filtered" );
        QCOMPARE( Git["openIn"].toString(), "tab" );
        QVERIFY( !Git["branchButton"].toBool() );
        QVERIFY( !Git["lastChange"].toBool() );
        QCOMPARE( Git["unknown"].toInt(), 7 );
        General["git"] = QJsonObject{ { "version", 2 } };
        Page->Load( General );
        Page->Store( General );
        QCOMPARE( General["git"].toObject().size(), 1 );
        QVERIFY( !Page->isEnabled() );
    }
};

int main( int Argc, char** Argv )
{
    if( Argc == 2 && QByteArray( Argv[1] ) == "--version" )
    {
        std::puts( "git version 2.30.0" );
        return 0;
    }
    QTemporaryDir Profile( QDir::current().filePath( "hc-setup-ui-XXXXXX" ) );
    if( !Profile.isValid() ) return 1;
    qputenv( "QT_QPA_PLATFORM", "offscreen" );
    qputenv( "QT_QPA_FONTDIR", "C:/Windows/Fonts" );
    qputenv( "HC_GIT_RUNTIME_DIR", Profile.filePath( "runtime" ).toUtf8() );
    QStandardPaths::setTestModeEnabled( true );
    auto Switch = "--config-dir=" + Profile.path().toLocal8Bit();
    QList<char*> Args{ Argv[0], Switch.data(), nullptr };
    int Count = 2;
    QCoreApplication::setAttribute( Qt::AA_DontUseNativeDialogs );
    QApplication App( Count, Args.data() );
    if( hc::settings::Paths().directory_ != Profile.path() ) return 2;
    fm::style::ThemeManager::instance().install( App );
    hc::tests::CaptureFonts Fonts( true, 15 );
    GitSetupUi Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstGitSetupUi.moc"
