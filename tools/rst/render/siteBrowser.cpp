#include "stdafx.h"
#include "siteBrowser.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일
#include "surfaceResize.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLocalSocket>
#include <QShortcut>
#include <QTimer>
#include <QWebEngineDownloadRequest>
#include <QWebEngineHistory>
#include <QWebEngineNewWindowRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineSettings>
#include <QWebEngineView>

namespace {

// 호스트는 한 줄이 4 MiB 를 넘으면 연결을 끊는다.
constexpr qsizetype MaxReport = 3'800'000;
// 주소만 바꾸는 사이트가 새 내용을 그릴 때까지.
constexpr int SettleMs = 700;

/// 시험은 이 컴퓨터의 서버를 쓴다. 그 밖에는 https 만 연다.
bool isWeb( const QUrl& Url )
{
    if( Url.scheme() == QLatin1String( "https" ) ) return !Url.host().isEmpty();
    return Url.scheme() == QLatin1String( "http" ) && Url.host() == QLatin1String( "127.0.0.1" ) && qEnvironmentVariableIsSet( "HC_SITE_BROWSER_LOCAL" );
}

class SitePage final : public QWebEnginePage
{
public:
    using QWebEnginePage::QWebEnginePage;

protected:
    bool acceptNavigationRequest( const QUrl& Url, const NavigationType, const bool Main ) override
    {
        return !Main || isWeb( Url ) || Url.scheme() == QLatin1String( "about" );
    }
};

}  // namespace

int RunSiteBrowser( QApplication& App, const QStringList& Args )
{
    QLocalSocket Socket;
    QByteArray Input;
    QString Reader;
    bool Attached = false, Opened = false;
    auto Send = [ & ]( const QJsonObject& Value ) {
        if( Socket.state() == QLocalSocket::ConnectedState ) Socket.write( QJsonDocument( Value ).toJson( QJsonDocument::Compact ) + '\n' );
    };

    QWebEngineProfile Profile;
    Profile.setHttpCacheType( QWebEngineProfile::MemoryHttpCache );
    Profile.setPersistentCookiesPolicy( QWebEngineProfile::NoPersistentCookies );
    Profile.setHttpAcceptLanguage( QStringLiteral( "ko-KR,ko;q=0.9,en;q=0.8" ) );
    QObject::connect( &Profile, &QWebEngineProfile::downloadRequested, []( QWebEngineDownloadRequest* Download ) { Download->cancel(); } );

    QWebEngineView View;
    View.resize( 800, 600 );
    SurfaceResize Resize( View );
    App.installNativeEventFilter( &Resize );
    View.setWindowFlags( Qt::FramelessWindowHint | Qt::Tool );
    View.setAttribute( Qt::WA_ShowWithoutActivating );
    View.setContextMenuPolicy( Qt::NoContextMenu );
    auto* Escape = new QShortcut( QKeySequence( Qt::Key_Escape ), &View );
    Escape->setContext( Qt::WindowShortcut );
    QObject::connect( Escape, &QShortcut::activated, &App, [ & ] { Send( { { "type", "escape" } } ); } );

    auto* Page = new SitePage( &Profile, &View );
    View.setPage( Page );
    auto* Settings = Page->settings();
    Settings->setAttribute( QWebEngineSettings::FocusOnNavigationEnabled, false );
    Settings->setAttribute( QWebEngineSettings::LocalContentCanAccessFileUrls, false );
    Settings->setAttribute( QWebEngineSettings::JavascriptCanOpenWindows, false );
    Settings->setAttribute( QWebEngineSettings::JavascriptCanAccessClipboard, false );
    Settings->setAttribute( QWebEngineSettings::PluginsEnabled, false );
    Settings->setAttribute( QWebEngineSettings::FullScreenSupportEnabled, false );
    Settings->setAttribute( QWebEngineSettings::ScreenCaptureEnabled, false );

    QTimer Settle;
    Settle.setSingleShot( true );
    Settle.setInterval( SettleMs );
    auto Read = [ & ]( const bool Ok ) {
        const auto Url = Page->url();
        if( !isWeb( Url ) ) return;
        const auto Report = [ &, Url, Ok ]( const QVariant& Result ) {
            // 읽는 동안 다른 페이지로 갔으면 그 페이지가 다시 읽힌다.
            if( Page->url() != Url ) return;
            QJsonObject Out{ { "type", "page" }, { "url", Url.toString( QUrl::FullyEncoded ) }, { "ok", Ok },
                             { "back", Page->history()->canGoBack() }, { "forward", Page->history()->canGoForward() } };
            const auto Values = QJsonDocument::fromJson( Result.toString().toUtf8() );
            Out[ "values" ] = Values.object();
            if( QJsonDocument( Out ).toJson( QJsonDocument::Compact ).size() > MaxReport ) { Out.remove( "values" ); Out[ "large" ] = true; }
            Send( Out );
        };
        // 페이지의 스크립트와 섞이지 않는 세계에서 문서만 읽는다.
        if( Reader.isEmpty() ) Report( {} ); else Page->runJavaScript( Reader, QWebEngineScript::ApplicationWorld, Report );
    };
    QObject::connect( &Settle, &QTimer::timeout, &App, [ & ] { Read( true ); } );
    QObject::connect( Page, &QWebEnginePage::loadStarted, &App, [ & ] { Settle.stop(); if( Opened ) Send( { { "type", "loading" }, { "on", true } } ); } );
    QObject::connect( Page, &QWebEnginePage::urlChanged, &App, [ & ]( const QUrl& Url ) {
        if( !Opened || !isWeb( Url ) ) return;
        Send( { { "type", "url" }, { "url", Url.toString( QUrl::FullyEncoded ) } } );
        if( !Page->isLoading() ) Settle.start();
    } );
    QObject::connect( Page, &QWebEnginePage::newWindowRequested, &App, [ & ]( QWebEngineNewWindowRequest& Request ) {
        // 같은 사이트의 새 창은 이 창에서 연다. 다른 사이트는 호스트가 기본 브라우저에 넘긴다.
        const auto Url = Request.requestedUrl();
        if( !isWeb( Url ) || !Request.isUserInitiated() ) return;
        if( Url.host().section( '.', -2 ) == Page->url().host().section( '.', -2 ) ) Page->load( Url );
        else Send( { { "type", "link" }, { "url", Url.toString( QUrl::FullyEncoded ) } } );
    } );
    QObject::connect( Page, &QWebEnginePage::renderProcessTerminated, &App, [ & ] {
        Send( { { "type", "error" }, { "message", QObject::tr( "페이지를 그리는 프로세스가 종료되었습니다. 새로 고치세요." ) } } );
    } );

    auto Dispatch = [ & ]( const QJsonObject& Message ) {
        const auto Type = Message[ "type" ].toString();
        if( Type == "attached" ) { Attached = true; View.show(); }
        else if( Type == "reader" ) Reader = Message[ "script" ].toString();
        else if( Type == "open" ) { if( const QUrl Url( Message[ "url" ].toString() ); isWeb( Url ) ) { Opened = true; Page->load( Url ); } }
        else if( Type == "back" ) Page->triggerAction( QWebEnginePage::Back );
        else if( Type == "forward" ) Page->triggerAction( QWebEnginePage::Forward );
        else if( Type == "reload" ) Page->triggerAction( QWebEnginePage::Reload );
        else if( Type == "stop" ) Page->triggerAction( QWebEnginePage::Stop );
        else if( Type == "focus" ) { View.activateWindow(); View.setFocus( Qt::OtherFocusReason ); }
    };
    QObject::connect( &Socket, &QLocalSocket::connected, &App, [ & ] {
        Send( { { "type", "ready" }, { "window", QString::number( quintptr( View.winId() ) ) }, { "token", Args[ 2 ] } } );
    } );
    QObject::connect( &Socket, &QLocalSocket::disconnected, &App, &QApplication::quit );
    QObject::connect( &Socket, &QLocalSocket::errorOccurred, &App, [ & ] { App.exit( 3 ); } );
    QObject::connect( &Socket, &QLocalSocket::readyRead, &App, [ & ] {
        Input += Socket.readAll();
        if( Input.size() > 1024 * 1024 ) { App.exit( 4 ); return; }
        while( Input.contains( '\n' ) ) {
            const auto End = Input.indexOf( '\n' );
            const auto Message = QJsonDocument::fromJson( Input.left( End ) ).object();
            Input.remove( 0, End + 1 );
            if( Message[ "type" ] == "close" ) { App.quit(); return; }
            Dispatch( Message );
        }
    } );
    // 창 핸들은 첫 페이지가 뜬 뒤에 알린다( 이유는 main.cpp 의 같은 자리에 있다 ).
    bool Started = false;
    QObject::connect( Page, &QWebEnginePage::loadFinished, &App, [ & ]( const bool Ok ) {
        if( !Started ) { Started = true; Socket.connectToServer( Args[ 1 ] ); return; }
        if( !Opened ) return;
        Send( { { "type", "loading" }, { "on", false }, { "ok", Ok } } );
        Settle.stop();
        Read( Ok );
    } );
    Page->setHtml( QStringLiteral( "<!doctype html><html><head><meta charset=\"utf-8\"></head><body></body></html>" ), QUrl( QStringLiteral( "about:blank" ) ) );
    QTimer::singleShot( 15000, &App, [ & ] { if( !Attached ) App.exit( 5 ); } );
    return App.exec();
}
