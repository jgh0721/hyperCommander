#include "rstTestRunner.hpp"

#include "UniqueLibs/document/markdownDocumentView.hpp"
#include "UniqueLibs/document/previewLimits.hpp"
#include "UniqueLibs/document/rstDocumentView.hpp"
#include "esbonioLspClient.hpp"
#include "pythonEnvManager.hpp"
#include "rstCompletionCoordinator.hpp"
#include "rstCompletionPopup.hpp"
#include "rstEditor.hpp"
#include "rstSettings.hpp"
#include "rstWorkspaceController.hpp"
#include "text/ScintillaQtDirectBackend.h"
#include "text/QTextView.h"
#include "text/TextScale.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <cstdio>
#include <fcntl.h>
#include <io.h>

using namespace hc::rst;
using hc::document::MarkdownDocumentView;
using hc::document::PreviewLimits;
using hc::document::PreviewUpdate;
using hc::document::RstDocumentView;

namespace {

void appendLog( const QByteArray& line )
{
    QFile file( qEnvironmentVariable( "HC_RST_FAKE_PYTHON_LOG" ) );
    if( file.open( QIODevice::WriteOnly | QIODevice::Append ) )
        file.write( line + '\n' );
}

int fakeBuild( const QStringList& arguments )
{
    const auto value = [ & ]( const char* name ) { return arguments.value( arguments.indexOf( QLatin1String( name ) ) + 1 ); };
    const QString source = value( "--primary" ), page = QDir( value( "--out-dir" ) ).filePath( QStringLiteral( "page.html" ) );
    QDir().mkpath( value( "--out-dir" ) );
    QFile html( page ), report( value( "--report" ) );
    if( !html.open( QIODevice::WriteOnly ) || !report.open( QIODevice::WriteOnly ) )
        return 1;
    html.write( "<!DOCTYPE html><title>page</title><p>text</p>" );
    report.write( QJsonDocument( QJsonObject{ { "ok", true }, { "htmlPath", page }, { "primaryDocname", QFileInfo( source ).completeBaseName() },
                                              { "sources", QJsonArray{ source } } } ).toJson() );
    appendLog( "build " + QFileInfo( source ).fileName().toUtf8() );
    return 0;
}

int fakeServer()
{
    _setmode( _fileno( stdin ), _O_BINARY );
    _setmode( _fileno( stdout ), _O_BINARY );
    JsonRpcParser parser;
    JsonRpcWriter writer;
    QByteArray chunk( 1 << 20, Qt::Uninitialized );
    for( int size; ( size = _read( _fileno( stdin ), chunk.data(), unsigned( chunk.size() ) ) ) > 0; )
    {
        parser.append( chunk.left( size ) );
        for( const QJsonObject& message : parser.takeMessages() )
        {
            const QString method = message.value( QStringLiteral( "method" ) ).toString();
            const QJsonObject params = message.value( QStringLiteral( "params" ) ).toObject();
            const QJsonObject document = params.value( QStringLiteral( "textDocument" ) ).toObject();
            const QString name = QFileInfo( QUrl( document.value( QStringLiteral( "uri" ) ).toString() ).path() ).fileName();
            // The size tells a whole text from a single edit.
            const QJsonObject change = params.value( QStringLiteral( "contentChanges" ) ).toArray().at( 0 ).toObject();
            const QString text = ( method.endsWith( QLatin1String( "didOpen" ) ) ? document : change ).value( QStringLiteral( "text" ) ).toString();
            if( method.startsWith( QLatin1String( "textDocument/" ) ) )
                appendLog( QStringLiteral( "%1 %2 %3" ).arg( method.section( '/', 1 ), name ).arg( text.toUtf8().size() ).toUtf8() );
            if( method == QLatin1String( "initialize" ) )
                appendLog( "initialize " + QFileInfo( QUrl( params.value( QStringLiteral( "rootUri" ) ).toString() ).path() ).fileName().toUtf8() );
            if( method == QLatin1String( "exit" ) )
                return 0;
            if( !message.contains( QStringLiteral( "id" ) ) || method.isEmpty() )
                continue;
            QJsonValue result = QJsonArray{};
            if( method == QLatin1String( "initialize" ) )
                result = QJsonObject{ { "capabilities", QJsonObject{ { "positionEncoding", "utf-8" },
                                          { "textDocumentSync", qEnvironmentVariableIntValue( "HC_RST_FAKE_WHOLE_TEXT" ) ? 1 : 2 } } } };
            const QByteArray answer = writer.response( message.value( QStringLiteral( "id" ) ), result );
            std::fwrite( answer.constData(), 1, size_t( answer.size() ), stdout );
            std::fflush( stdout );
        }
    }
    return 0;
}

/// Restores the product's limits.
struct Limits
{
    const hc::text::Scale scale_ = hc::text::Scale::Current();
    const PreviewLimits   preview_ = PreviewLimits::Current();
    ~Limits() { hc::text::Scale::Current() = scale_; PreviewLimits::Current() = preview_; }
};

QString body( const int bytes )
{
    QString text = QStringLiteral( "Title\n=====\n\nPart\n----\n\n" );
    while( text.size() < bytes )
        text += QStringLiteral( "A line of a long document.\n" );
    text.truncate( bytes - 1 );
    return text + QLatin1Char( '\n' );
}

/// An editor tab, or the view of the viewer, without the window around it.
struct Tab
{
    QWidget          window_;
    QTextView*       text_ = nullptr;
    RstDocumentView* view_ = nullptr;

    Tab( const QString& path, const QString& content, const bool editor = true )
    {
        window_.resize( 1000, 600 );
        auto* layout = new QVBoxLayout( &window_ );
        text_ = new QTextView( &window_ );
        text_->LoadContent( content, path, QStringLiteral( "UTF-8" ) );
        view_ = new RstDocumentView( text_, path, editor, &window_ );
        layout->addWidget( view_ );
        window_.show();
    }
    ~Tab() { delete view_; }

    ScintillaQtDirectBackend* backend() const { return static_cast< ScintillaQtDirectBackend* >( text_->Backend() ); }
    void type( const QString& text ) const
    {
        for( const QChar character : text )
            QTest::keyClick( backend()->widget(), character.toLatin1() );
    }
    void replaceAll( const QString& text ) const { text_->ReplaceContent( text ); }
    QJsonObject state() const { return view_->State(); }
    QString mode() const { return state().value( QStringLiteral( "mode" ) ).toString(); }
    QString banner() const { return state().value( QStringLiteral( "banner" ) ).toString(); }
    QPushButton* bannerButton() const { return window_.findChild< QPushButton* >( QStringLiteral( "rstBannerButton0" ) ); }
};

}  // namespace

int hc::rst::tests::fakePython( const int argc, char** argv )
{
    QStringList arguments;
    for( int index = 1; index < argc; ++index )
        arguments << QString::fromLocal8Bit( argv[ index ] );
    if( arguments.contains( QLatin1String( "esbonio.server" ) ) )
        return fakeServer();
    if( arguments.contains( QLatin1String( "--report" ) ) )
        return fakeBuild( arguments );
    std::puts( "8.0" );   // The environment check prints the version of Sphinx.
    return 0;
}

/// Opening and editing a large reST or Markdown document must start nothing that reads all of it: the
/// language server, the outline, automatic previews. The limits are lowered, so small texts count as large.
class TestRstLargeDocuments : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void viewerStartsServerOnlyWhenEdited();
    void largeDocumentReachesServerOnlyWhenTurnedOn();
    void grownDocumentIsClosedOnServer();
    void wholeTextIsNotSentForEveryKey();
    void outlineFollowsStructure();
    void manualPreviewWaitsForUser();
    void previewIsOffForLargerDocuments();
    void previewLimitsAtTheirBorders();
    void largeBufferSubstitutionsArriveLater();
    void referencesAreFoundInLargeBuffers();
    void markdownFollowsTheSameLimits();

private:
    QString file( const QString& name, const QString& project = QStringLiteral( "project" ) ) const;
    QStringList log() const;
    int count( const QString& entry ) const;
    /// What the server was given last for this document: the entry and the size of the text.
    QString lastText( const QString& name ) const;

    QTemporaryDir root_;
    QVariant previousConfig_;
    QByteArray previousPath_;
};

QString TestRstLargeDocuments::file( const QString& name, const QString& project ) const
{
    const QString path = QStringLiteral( "%1/%2/%3" ).arg( root_.path(), project, name );
    QFile created( path );
    if( !created.exists() && created.open( QIODevice::WriteOnly ) )
        created.write( "Title\n=====\n" );
    return QFileInfo( path ).absoluteFilePath();
}

QStringList TestRstLargeDocuments::log() const
{
    QFile file( root_.filePath( QStringLiteral( "log.txt" ) ) );
    return file.open( QIODevice::ReadOnly ) ? QString::fromUtf8( file.readAll() ).split( '\n', Qt::SkipEmptyParts ) : QStringList{};
}

int TestRstLargeDocuments::count( const QString& entry ) const
{
    int result = 0;
    for( const QString& line : log() )
        result += line.startsWith( entry );
    return result;
}

QString TestRstLargeDocuments::lastText( const QString& name ) const
{
    const QStringList lines = log().filter( QRegularExpression( QStringLiteral( "^did(Open|Change) " ) + QRegularExpression::escape( name ) ) );
    return lines.isEmpty() ? QString{} : lines.constLast();
}

void TestRstLargeDocuments::initTestCase()
{
    QVERIFY( root_.isValid() );
    previousConfig_ = qApp->property( "documentViewsConfigDir" );
    previousPath_ = qgetenv( "PATH" );
    qApp->setProperty( "documentViewsConfigDir", root_.path() );
    qputenv( "HC_RST_RUNTIME_DIR", root_.filePath( QStringLiteral( "runtime" ) ).toLocal8Bit() );
    qputenv( "HC_RST_FAKE_PYTHON_LOG", root_.filePath( QStringLiteral( "log.txt" ) ).toLocal8Bit() );
    qputenv( "PATH", QDir::toNativeSeparators( QApplication::applicationDirPath() ).toLocal8Bit() + ';' + previousPath_ );

    for( const QString& project : { QStringLiteral( "project" ), QStringLiteral( "whole" ), QStringLiteral( "viewer" ) } )
    {
        QVERIFY( QDir( root_.path() ).mkpath( project ) );
        QFile conf( root_.filePath( project + QStringLiteral( "/conf.py" ) ) );
        QVERIFY( conf.open( QIODevice::WriteOnly ) );
        conf.write( "project = 'test'\n" );
    }

    const QString scripts = root_.filePath( QStringLiteral( "runtime/.venv/Scripts" ) );
    QVERIFY( QDir().mkpath( scripts ) );
    QVERIFY( QFile::copy( QApplication::applicationFilePath(), scripts + QStringLiteral( "/python.exe" ) ) );
    for( const char* name : { "sphinx-build.exe", "esbonio.exe" } )
    {
        QFile present( QDir( scripts ).filePath( QLatin1String( name ) ) );
        QVERIFY( present.open( QIODevice::WriteOnly ) );
    }
    QCryptographicHash hash( QCryptographicHash::Sha1 );
    for( const char* name : { "pyproject.toml", "uv.lock" } )
    {
        QFile source( QStringLiteral( ":/rst/runtime/" ) + QLatin1String( name ) );
        QVERIFY( source.open( QIODevice::ReadOnly ) );
        hash.addData( QByteArrayView( name, qstrlen( name ) + 1 ) );
        hash.addData( source.readAll() );
    }
    QSettings marker( root_.filePath( QStringLiteral( "runtime/ready.marker" ) ), QSettings::IniFormat );
    marker.setValue( QStringLiteral( "schema" ), PythonEnvManager::RuntimeSchema );
    marker.setValue( QStringLiteral( "manifestHash" ), QString::fromLatin1( hash.result().toHex() ) );
    marker.sync();

    Settings settings;
    settings.setValue( QStringLiteral( "languageServer" ), true );
    settings.setValue( QStringLiteral( "autoPreview" ), true );
    settings.setValue( QStringLiteral( "debounceMs" ), 100 );
    settings.sync();

    // The first shown document has the environment checked once.
    Tab tab( file( QStringLiteral( "first.rst" ) ), body( 200 ) );
    QTRY_VERIFY( RstWorkspace()->pythonEnvironment()->isReady() );
    QTRY_VERIFY( RstWorkspace()->pythonEnvironment()->isBusy() || count( QStringLiteral( "didOpen first.rst" ) ) > 0 );
    QTRY_VERIFY_WITH_TIMEOUT( RstWorkspace()->pythonEnvironment()->isReady() && count( QStringLiteral( "didOpen first.rst" ) ) > 0, 20000 );
    QTRY_VERIFY_WITH_TIMEOUT( tab.state().value( QStringLiteral( "previewShown" ) ).toBool(), 20000 );
}

void TestRstLargeDocuments::cleanupTestCase()
{
    RstWorkspace()->shutdown();
    qApp->setProperty( "documentViewsConfigDir", previousConfig_ );
    qputenv( "PATH", previousPath_ );
    for( const char* name : { "HC_RST_RUNTIME_DIR", "HC_RST_FAKE_PYTHON_LOG", "HC_RST_FAKE_WHOLE_TEXT" } )
        qunsetenv( name );
    // The runner never deletes the test objects. A server may take a moment to end.
    QTRY_VERIFY( root_.remove() );
}

void TestRstLargeDocuments::init()
{
    QFile::remove( root_.filePath( QStringLiteral( "log.txt" ) ) );
}

void TestRstLargeDocuments::viewerStartsServerOnlyWhenEdited()
{
    const QString text = body( 300 ), path = file( QStringLiteral( "read.rst" ), QStringLiteral( "viewer" ) );
    {
        Tab viewer( path, text, false );
        QTRY_VERIFY( viewer.state().value( QStringLiteral( "active" ) ).toBool() );
        QTRY_VERIFY_WITH_TIMEOUT( viewer.state().value( QStringLiteral( "previewShown" ) ).toBool(), 20000 );
        // Reading a changed file again is not an edit.
        viewer.text_->LoadContent( text + QStringLiteral( "more\n" ), path, QStringLiteral( "UTF-8" ) );
        QTest::qWait( 1000 );   // Longer than every delay between a change and a request.
        QCOMPARE( count( QStringLiteral( "didOpen read.rst" ) ), 0 );
        QCOMPARE( count( QStringLiteral( "initialize viewer" ) ), 0 );

        viewer.type( QStringLiteral( "x" ) );
        QTRY_COMPARE( count( QStringLiteral( "didOpen read.rst %1" ).arg( viewer.backend()->documentLength() ) ), 1 );
        QCOMPARE( count( QStringLiteral( "initialize viewer" ) ), 1 );
        viewer.type( QStringLiteral( "y" ) );
        // The edit alone, or all of the text when the server has not answered "initialize" yet.
        QTRY_VERIFY2( count( QStringLiteral( "didChange read.rst" ) ) > 0, qPrintable( log().join( '\n' ) ) );
    }
    Tab editor( file( QStringLiteral( "edited.rst" ) ), text );
    QTRY_COMPARE( count( QStringLiteral( "didOpen edited.rst" ) ), 1 );
    // A build still running at the end keeps its lock file in the folder that is removed.
    QTRY_VERIFY_WITH_TIMEOUT( editor.state().value( QStringLiteral( "previewShown" ) ).toBool(), 20000 );
}

void TestRstLargeDocuments::largeDocumentReachesServerOnlyWhenTurnedOn()
{
    const Limits limits;
    hc::text::Scale::Current().large_ = 4096;
    Tab tab( file( QStringLiteral( "large.rst" ) ), body( 6000 ) );
    QCOMPARE( tab.text_->SizeTier(), hc::text::Tier::Large );
    QTRY_VERIFY( tab.state().value( QStringLiteral( "active" ) ).toBool() );
    auto* turnOn = tab.window_.findChild< QPushButton* >( QStringLiteral( "textEnableServices" ) );
    QVERIFY2( turnOn, "The size notice must offer the language server of a reST document." );
    tab.type( QStringLiteral( ".. ima" ) );
    QTest::qWait( 1000 );   // Longer than every delay between a key and a request.
    QCOMPARE( count( QStringLiteral( "didOpen large.rst" ) ) + count( QStringLiteral( "didChange large.rst" ) ), 0 );
    QCOMPARE( count( QStringLiteral( "completion large.rst" ) ), 0 );

    turnOn->click();
    QTRY_COMPARE( count( QStringLiteral( "didOpen large.rst %1" ).arg( tab.backend()->documentLength() ) ), 1 );
    tab.type( QStringLiteral( "g" ) );
    QTRY_COMPARE( count( QStringLiteral( "didChange large.rst 1" ) ), 1 );

    tab.text_->SetLanguageServicesEnabled( false );
    QTRY_COMPARE( count( QStringLiteral( "didClose large.rst" ) ), 1 );
    const int changes = count( QStringLiteral( "didChange large.rst" ) );
    tab.type( QStringLiteral( "e" ) );
    QTest::qWait( 1000 );
    QCOMPARE( count( QStringLiteral( "didChange large.rst" ) ), changes );
    QCOMPARE( count( QStringLiteral( "didOpen large.rst" ) ), 1 );

    tab.text_->SetLanguageServicesEnabled( true );
    QTRY_COMPARE( count( QStringLiteral( "didOpen large.rst %1" ).arg( tab.backend()->documentLength() ) ), 1 );
    QCOMPARE( count( QStringLiteral( "didOpen large.rst" ) ), 2 );
}

void TestRstLargeDocuments::grownDocumentIsClosedOnServer()
{
    const Limits limits;
    hc::text::Scale::Current().large_ = 4096;
    const QString path = file( QStringLiteral( "grown.rst" ) );
    Tab tab( path, body( 3000 ) );
    QTRY_COMPARE( count( QStringLiteral( "didOpen grown.rst 3000" ) ), 1 );
    tab.type( QStringLiteral( "a" ) );
    QTRY_COMPARE( count( QStringLiteral( "didChange grown.rst 1" ) ), 1 );

    tab.replaceAll( body( 5000 ) );
    QTRY_COMPARE( count( QStringLiteral( "didClose grown.rst" ) ), 1 );
    QTest::qWait( 1000 );
    QCOMPARE( count( QStringLiteral( "didOpen grown.rst" ) ), 1 );
    for( const QString& line : log() )
        QVERIFY2( !line.contains( QStringLiteral( "didChange grown.rst" ) ) || line.section( ' ', 2 ).toInt() < 4096, qPrintable( line ) );

    // Read again from disk, where it is small. The editor is emptied first, and that can open the document.
    tab.text_->LoadContent( body( 2000 ), path, QStringLiteral( "UTF-8" ) );
    QTRY_VERIFY2( lastText( QStringLiteral( "grown.rst" ) ).endsWith( QStringLiteral( " 2000" ) ), qPrintable( log().join( '\n' ) ) );
    QCOMPARE( count( QStringLiteral( "didOpen grown.rst" ) ), 2 );
    // Another text without an edit: the server needs all of it before the next one.
    tab.text_->LoadContent( body( 1500 ), path, QStringLiteral( "UTF-8" ) );
    QTRY_COMPARE( lastText( QStringLiteral( "grown.rst" ) ), QStringLiteral( "didChange grown.rst 1500" ) );
}

void TestRstLargeDocuments::wholeTextIsNotSentForEveryKey()
{
    qputenv( "HC_RST_FAKE_WHOLE_TEXT", "1" );
    const auto restore = qScopeGuard( [] { qunsetenv( "HC_RST_FAKE_WHOLE_TEXT" ); } );
    {
        Tab small( file( QStringLiteral( "small.rst" ), QStringLiteral( "whole" ) ), body( 1000 ) );
        QTRY_COMPARE_WITH_TIMEOUT( count( QStringLiteral( "didOpen small.rst" ) ), 1, 20000 );
        small.type( QStringLiteral( "abc" ) );
        QTRY_VERIFY( count( QStringLiteral( "didChange small.rst 1003" ) ) == 1 );
    }
    const int bytes = 1200 * 1024;
    Tab large( file( QStringLiteral( "megabyte.rst" ), QStringLiteral( "whole" ) ), body( bytes ) );
    QTRY_COMPARE( count( QStringLiteral( "didOpen megabyte.rst" ) ), 1 );
    large.type( QStringLiteral( "abcdefgh" ) );
    QCOMPARE( count( QStringLiteral( "didChange megabyte.rst" ) ), 0 );
    QTRY_COMPARE( count( QStringLiteral( "didChange megabyte.rst %1" ).arg( bytes + 8 ) ), 1 );
    QTest::qWait( 1000 );
    QCOMPARE( count( QStringLiteral( "didChange megabyte.rst" ) ), 1 );
}

void TestRstLargeDocuments::outlineFollowsStructure()
{
    const Limits limits;
    hc::text::Scale::Current().large_ = 4096;
    const auto first = []( const Tab& tab ) { return tab.state().value( QStringLiteral( "outlineFirst" ) ).toString(); };
    const QString explanation = QStringLiteral( "큰 문서" );
    Tab tab( file( QStringLiteral( "outline.rst" ) ), body( 3000 ) );
    QTRY_VERIFY2( first( tab ).startsWith( QStringLiteral( "Title" ) ), qPrintable( first( tab ) ) );

    tab.replaceAll( body( 6000 ) );
    QTRY_VERIFY( first( tab ).startsWith( explanation ) );
    QSignalSpy ready( RstWorkspace(), &WorkspaceController::documentOutlineReady );
    tab.type( QStringLiteral( "a" ) );
    QTest::qWait( 1000 );
    for( const auto& arguments : ready )
        QVERIFY( arguments.at( 1 ).value< QVector< OutlineSymbol > >().isEmpty() );

    tab.text_->setCodeFoldingEnabled( true );
    QTRY_VERIFY2( first( tab ).startsWith( QStringLiteral( "Title" ) ), qPrintable( first( tab ) ) );
    tab.text_->setCodeFoldingEnabled( false );
    QTRY_VERIFY( first( tab ).startsWith( explanation ) );
}

void TestRstLargeDocuments::manualPreviewWaitsForUser()
{
    const Limits limits;
    PreviewLimits::Current() = { 2000, 8000 };
    const auto builds = [ this ] { return count( QStringLiteral( "build manual.rst" ) ); };
    Tab tab( file( QStringLiteral( "manual.rst" ) ), body( 3000 ) );
    // Settled before the window is shown: an empty preview never appears.
    QCOMPARE( tab.mode(), QStringLiteral( "source" ) );
    QVERIFY2( tab.banner().contains( QStringLiteral( "8 MiB" ) ), qPrintable( tab.banner() ) );
    QTRY_VERIFY( tab.state().value( QStringLiteral( "active" ) ).toBool() );
    tab.type( QStringLiteral( "a" ) );
    QTest::qWait( 1000 );
    QCOMPARE( builds(), 0 );

    // Choosing the preview explains instead of building.
    QVERIFY( tab.view_->Run( QStringLiteral( "rst.split" ) ) );
    QTRY_COMPARE( tab.mode(), QStringLiteral( "source" ) );
    QTest::qWait( 500 );
    QCOMPARE( builds(), 0 );

    QVERIFY( tab.bannerButton()->isVisible() );
    tab.bannerButton()->click();
    QCOMPARE( tab.mode(), QStringLiteral( "split" ) );
    QTRY_VERIFY_WITH_TIMEOUT( tab.state().value( QStringLiteral( "previewShown" ) ).toBool(), 20000 );
    QCOMPARE( builds(), 1 );
    QCOMPARE( tab.mode(), QStringLiteral( "split" ) );
    QVERIFY( !tab.state().value( QStringLiteral( "previewStale" ) ).toBool() );
    QVERIFY( !tab.banner().contains( QStringLiteral( "8 MiB" ) ) );

    // An edit leaves the page as it is.
    tab.type( QStringLiteral( "b" ) );
    QTRY_VERIFY( tab.state().value( QStringLiteral( "previewStale" ) ).toBool() );
    QTest::qWait( 1000 );
    QCOMPARE( builds(), 1 );
    QCOMPARE( tab.mode(), QStringLiteral( "split" ) );
    QVERIFY( tab.view_->Run( QStringLiteral( "rst.rebuild" ) ) );
    QTRY_COMPARE_WITH_TIMEOUT( builds(), 2, 20000 );
    QTRY_VERIFY_WITH_TIMEOUT( !tab.state().value( QStringLiteral( "previewStale" ) ).toBool(), 20000 );

    // Small again: edits build by themselves.
    tab.replaceAll( body( 1000 ) );
    QTRY_COMPARE_WITH_TIMEOUT( builds(), 3, 20000 );
    QCOMPARE( tab.state().value( QStringLiteral( "previewUpdate" ) ).toString(), QStringLiteral( "automatic" ) );
}

void TestRstLargeDocuments::previewIsOffForLargerDocuments()
{
    const Limits limits;
    PreviewLimits::Current() = { 2000, 8000 };
    const auto builds = [ this ] { return count( QStringLiteral( "build off.rst" ) ); };
    Tab tab( file( QStringLiteral( "off.rst" ) ), body( 1000 ) );
    QTRY_VERIFY_WITH_TIMEOUT( tab.state().value( QStringLiteral( "previewShown" ) ).toBool(), 20000 );
    QCOMPARE( tab.mode(), QStringLiteral( "split" ) );
    const int before = builds();

    tab.replaceAll( body( 9000 ) );
    QTRY_COMPARE( tab.mode(), QStringLiteral( "source" ) );
    QVERIFY2( tab.banner().contains( QStringLiteral( "16 MiB" ) ), qPrintable( tab.banner() ) );
    QVERIFY( !tab.bannerButton()->isVisible() );
    QCOMPARE( tab.state().value( QStringLiteral( "previewUpdate" ) ).toString(), QStringLiteral( "off" ) );
    // Not even on request.
    (void)tab.view_->Run( QStringLiteral( "rst.rebuild" ) );
    (void)tab.view_->Run( QStringLiteral( "rst.preview" ) );
    QTRY_COMPARE( tab.mode(), QStringLiteral( "source" ) );
    QTest::qWait( 1000 );
    QCOMPARE( builds(), before );

    tab.replaceAll( body( 1000 ) );
    QTRY_VERIFY( tab.banner().isEmpty() );
    QVERIFY( tab.view_->Run( QStringLiteral( "rst.split" ) ) );
    QTRY_COMPARE_WITH_TIMEOUT( builds(), before + 1, 20000 );
    QCOMPARE( tab.mode(), QStringLiteral( "split" ) );
}

void TestRstLargeDocuments::previewLimitsAtTheirBorders()
{
    const PreviewLimits product;
    constexpr qint64 MiB = 1024 * 1024;
    QCOMPARE( product.UpdateOf( 8 * MiB ), PreviewUpdate::Automatic );
    QCOMPARE( product.UpdateOf( 8 * MiB + 1 ), PreviewUpdate::Manual );
    QCOMPARE( product.UpdateOf( 16 * MiB ), PreviewUpdate::Manual );
    QCOMPARE( product.UpdateOf( 16 * MiB + 1 ), PreviewUpdate::Off );
}

void TestRstLargeDocuments::largeBufferSubstitutionsArriveLater()
{
    const QString path = file( QStringLiteral( "substitutions.rst" ) );
    QWidget window;
    auto* layout = new QVBoxLayout( &window );
    auto* text = new QTextView( &window );
    layout->addWidget( text );
    window.resize( 800, 500 );
    text->LoadContent( QStringLiteral( "\n\n" ) + body( 1100 * 1024 ) + QStringLiteral( "\n.. |product| replace:: HyperEditor\n" ), path,
                       QStringLiteral( "UTF-8" ) );
    window.show();
    window.activateWindow();
    QVERIFY( QTest::qWaitForWindowActive( &window ) );
    RstEditor editor( text );
    editor.setFilePath( path );
    QVERIFY( editor.byteLength() > 1024 * 1024 );
    editor.widget()->setFocus();
    CompletionCoordinator coordinator;
    coordinator.attachEditor( &editor );
    coordinator.setActiveEditor( &editor );
    const auto offered = [ & ] {
        QStringList names;
        for( const auto* list : window.findChildren< QListWidget* >() )
            for( int row = 0; row < list->count(); ++row )
                names << list->item( row )->data( Qt::UserRole + 1 ).toString();
        return names.contains( QStringLiteral( "product" ) );
    };

    editor.goToLine( 1, 1 );
    QTest::keyClick( editor.widget(), '|' );
    coordinator.requestExplicit();
    // The names known without the buffer come first.
    QVERIFY( coordinator.isPopupVisible() );
    QVERIFY( !offered() );
    if( QGuiApplication::platformName() == QLatin1String( "offscreen" ) )
    {
        // This platform activates the list, and the editor closes it when it loses the focus.
        const auto ask = [ & ] {
            window.activateWindow();
            editor.widget()->setFocus();
            coordinator.requestExplicit();
            return offered();
        };
        QTRY_VERIFY( ask() );
    }
    else
        QTRY_VERIFY( offered() );
    QVERIFY( coordinator.isPopupVisible() );

    QTest::keyClick( editor.widget(), Qt::Key_Escape );
    QTRY_VERIFY( !coordinator.isPopupVisible() );
    coordinator.requestExplicit();
    QVERIFY( offered() );
    coordinator.hidePopup();
    coordinator.detachEditor( &editor );
}

void TestRstLargeDocuments::referencesAreFoundInLargeBuffers()
{
    const Limits limits;
    PreviewLimits::Current() = { 1000, 2000 };
    hc::text::Scale::Current().large_ = 1024 * 1024;
    // More than one part of the search, with the label in the last.
    QString content = QStringLiteral( "See :ref:`goal`.\n" ) + body( 9 * 1024 * 1024 );
    content.replace( QLatin1Char( '\n' ), QStringLiteral( "\r\n" ) );
    const int line = int( content.count( QLatin1Char( '\n' ) ) ) + 1;
    content += QStringLiteral( ".. _goal:\r\n\r\nGoal\r\n----\r\n" );
    const QString path = file( QStringLiteral( "references.rst" ) );
    Tab tab( path, content );
    QTRY_VERIFY( tab.state().value( QStringLiteral( "active" ) ).toBool() );
    auto* editor = RstWorkspace()->activeDocument();
    QVERIFY( editor );
    editor->goToLine( 1, 12 );
    QSignalSpy found( RstWorkspace(), &WorkspaceController::referenceNavigateRequested );
    RstWorkspace()->requestReferenceNavigation();
    QTRY_COMPARE_WITH_TIMEOUT( found.size(), 1, 10000 );
    QCOMPARE( found.at( 0 ).at( 1 ).toInt(), line );
}

void TestRstLargeDocuments::markdownFollowsTheSameLimits()
{
    const Limits limits;
    PreviewLimits::Current() = { 2000, 8000 };
    const QString path = file( QStringLiteral( "notes.md" ) );
    QWidget window;
    window.resize( 1000, 600 );
    auto* layout = new QVBoxLayout( &window );
    auto* text = new QTextView( &window );
    const auto markdown = []( const int bytes ) { return ( QStringLiteral( "# Title\n\n" ) + QString( bytes, 'x' ) ).left( bytes - 1 ) + '\n'; };
    text->LoadContent( markdown( 3000 ), path, QStringLiteral( "UTF-8" ) );
    auto* view = new MarkdownDocumentView( text, path, true, &window );
    layout->addWidget( view );
    window.show();
    const auto state = [ view ]( const char* key ) { return view->State().value( QLatin1String( key ) ).toString(); };
    QTRY_VERIFY2( state( "error" ).contains( QStringLiteral( "8 MiB" ) ), qPrintable( state( "error" ) ) );
    QCOMPARE( state( "mode" ), QStringLiteral( "source" ) );
    QVERIFY( view->State().value( QStringLiteral( "requestedRevision" ) ).toInteger() < 0 );
    auto* outline = view->findChild< QTreeWidget* >();
    QVERIFY( outline );
    QTest::qWait( 500 );
    QCOMPARE( outline->topLevelItemCount(), 0 );

    text->ReplaceContent( markdown( 9000 ) );
    (void)view->Run( QStringLiteral( "markdown.refresh" ) );
    QTRY_VERIFY2( state( "error" ).contains( QStringLiteral( "16 MiB" ) ), qPrintable( state( "error" ) ) );
    QCOMPARE( state( "mode" ), QStringLiteral( "source" ) );
    QVERIFY( view->State().value( QStringLiteral( "requestedRevision" ) ).toInteger() < 0 );
    delete view;
}

HC_RST_REGISTER_TEST( TestRstLargeDocuments );
#include "tstRstLargeDocuments.moc"
