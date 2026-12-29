#include "stdafx.h"
#include "cmpPanel.hpp"
#include "cmpPanelGit.hpp"
#include "cmpPanelBooks.hpp"
#include "UniqueLibs/workspace/ui/workspaceMarks.hpp"
#include "panelSet.hpp"
#include "tabTransfer.hpp"

/// 모듈

/// UIs
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpEnvironmentView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "Components/cmpRegistryView.hpp"
#include "Components/cmpSystemView.hpp"
#include "Components/cmpView.hpp"
#include "Components/terminalPage.hpp"
#include "Components/documentPage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/git/core/gitLocation.hpp"
#include "UniqueLibs/gitDisplay.hpp"
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/recycle/recycleProvider.hpp"
#include "UniqueLibs/recycle/recycleView.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"
#include "UniqueLibs/tag/tagView.hpp"

/// 공통 라이브러리
#include "commonLibs/columns/columnProfileStorage.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QPainter>
#include <QStatusBar>
#include <QTabBar>
#include <QTimer>
#include <QUuid>

// 탭 관리: 이름과 색, 잠금, 복제, 이동, 닫기 묶음. 탭을 만들고 닫는 기본 동작은 cmpPanel.cpp 에 있다.

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
namespace RemotePanel = hc::remote::panel;
using hc::storage::Locator;
using hc::storage::LocatorKind;
using hc::workspace::TabLockKind;
using hc::workspace::TabState;

QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}

QString SystemKind( const TabState& Tab )
{
    return Tab.view_.value( "system" ).toObject().value( "kind" ).toString();
}

// 시스템 도구는 도구 메뉴와 같은 그림을 쓴다. 아직 열지 않은 탭도 열었을 때와 같은 그림이다.
QString ToolIconKey( const QString& Kind )
{
    const char* Id = Kind == "registry" ? "hc.system.registry.open" : Kind == "environment" ? "hc.navigate.systemEnvironment"
        : Kind == "services" ? "hc.system.services.open" : Kind == "processes" ? "hc.system.processes.open" : nullptr;
    if( BookPanel::IsBook(Kind) ) return Kind == "books.info" ? "info" : "book";
    if( Kind == "git" ) return QStringLiteral( "branch" );
    return Id ? hc::ui::MenuIconKey( QString::fromLatin1( Id ) ) : QString{};
}

// 잠긴 탭을 닫으려 할 때 탭 줄 아래에 잠깐 보이는 띠. 5초가 지나거나 다른 일을 시작하면 사라진다.
class LockNotice final : public QWidget
{
public:
    LockNotice( const QString& Text, std::function<void()> Unlock, QWidget* Parent ) : QWidget( Parent )
    {
        setObjectName( "hc.tabLockNotice" );
        setAccessibleName( Text );
        auto* Layout = new QHBoxLayout( this );
        Layout->setContentsMargins( 57, 17, 24, 17 );
        Layout->setSpacing( 16 );
        auto* Label = new QLabel( Text, this );
        Label->setTextFormat( Qt::PlainText );
        Label->setMinimumWidth( 1 );
        auto* Button = new fm::ui::Button( QCoreApplication::translate( "CmpPanel", "잠금 풀고 닫기" ), this );
        Button->setObjectName( "hc.tabLockNotice.close" );
        Button->setCompact( true );
        Button->setAutoDefault( false );
        auto Small = Button->font();
        Small.setPixelSize( 12 );
        Button->setFont( Small );
        Button->setFixedSize( QFontMetrics( Small ).horizontalAdvance( Button->text() ) + 18, 24 );
        auto* Close = new fm::ui::Button( this );
        Close->setIcon( fm::style::glyphIcon( fm::style::Glyph::Close, fm::style::themeColorsFor( this )[fm::style::Token::Fg], 8 ) );
        Close->setIconSize( { 8, 8 } );
        Close->setRole( fm::ui::Button::Subtle );
        Close->setCompact( true );
        Close->setFixedSize( 24, 24 );
        Close->setToolTip( QCoreApplication::translate( "CmpPanel", "닫기" ) );
        Close->setAccessibleName( QCoreApplication::translate( "CmpPanel", "알림 닫기" ) );
        for( auto* Item : { Button, Close } ) Item->setFocusPolicy( Qt::TabFocus );
        QObject::connect( Button, &QPushButton::clicked, this, [this, Unlock = std::move( Unlock )] { hide(); deleteLater(); Unlock(); } );
        QObject::connect( Close, &QPushButton::clicked, this, [this] { dismiss(); } );
        Layout->addWidget( Label, 1 );
        Layout->addWidget( Button );
        Layout->addWidget( Close );
        QTimer::singleShot( 5000, this, [this] { dismiss(); } );
        // 알림을 띄운 키의 나머지 신호( 떼기 )가 지나간 뒤부터 본다.
        QTimer::singleShot( 0, this, [this] { qApp->installEventFilter( this ); } );
    }

protected:
    void paintEvent( QPaintEvent* ) override
    {
        const auto& Colors = fm::style::themeColorsFor( this );
        // 종이색은 시안의 경고 상자 색을 쓴다.
        const bool  Paper = Colors.isPaperFluent();
        const auto  Tone = Paper ? ( Colors.isDark() ? QColor( 0xE8, 0xB4, 0x5A ) : QColor( 0x9A, 0x65, 0x00 ) ) : fm::style::toneColors( fm::style::Tone::Warn, Colors ).foreground;
        QPainter    Painter( this );
        Painter.setRenderHint( QPainter::Antialiasing );
        Painter.setPen( Paper ? QColor( 0xB9, 0x8A, 0x2E ) : Tone );
        Painter.setBrush( Colors[fm::style::Token::Surface] );
        Painter.drawRoundedRect( QRectF( rect() ).adjusted( 8.5, 8.5, -8.5, -8.5 ), 8, 8 );
        fm::style::paintTabLock( &Painter, QRectF( 26, ( height() - 14 ) / 2, 14, 14 ), fm::style::TabLock::Closed, Tone );
    }
    bool eventFilter( QObject* Object, QEvent* Event ) override
    {
        const bool Key = Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>( Event )->key() != Qt::Key_Control
            && static_cast<QKeyEvent*>( Event )->key() != Qt::Key_Shift && static_cast<QKeyEvent*>( Event )->key() != Qt::Key_Alt;
        if( ( Key || Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::Wheel ) && Object->isWidgetType() )
        {
            auto* Widget = static_cast<QWidget*>( Object );
            if( Widget != this && !isAncestorOf( Widget ) ) dismiss();
        }
        return false;
    }

private:
    void dismiss()
    {
        qApp->removeEventFilter( this );
        hide();
        deleteLater();
    }
};
}

// ---------------------------------------------------------------- 이름 · 위치

QString CmpPanel::ToolTitle( const TabState& Tab )
{
    if (Tab.provider_ == "hc.document" && !Tab.view_["hc.book.title"].toString().isEmpty()) return Tab.view_["hc.book.caption"].toString(Tab.view_["hc.book.title"].toString());
    if( Tab.provider_ == "hc.document" ) return QFileInfo( QString::fromStdString( Tab.location_.root_ ) ).fileName();
    if( const auto Shell = hc::workspace::TerminalOf( Tab ) )
    {
        // 저장한 뒤에 연결의 이름을 바꿨을 수 있다. 지운 연결이면 그때의 이름이다.
        const auto Name = RemotePanel::Describe( Shell->connection_, ConnectionProfiles() ).name_;
        return !Name.isEmpty() ? Name : Shell->profile_.isEmpty() ? tr( "터미널" ) : Shell->profile_;
    }
    const auto Kind = SystemKind( Tab );
    return Kind == "processes" ? tr( "프로세스" ) : Kind == "services" ? tr( "서비스" ) : Kind == "environment" ? tr( "환경 변수" )
        : BookPanel::IsBook(Kind) ? BookPanel::Label(Kind) : Kind == "registry" ? tr( "레지스트리" ) : Kind == "git" ? Tab.view_.value( "system" ).toObject()["title"].toString( tr( "Git 이력" ) ) : QString{};
}

QString CmpPanel::PlaceTitle( const TabState& Tab )
{
    if( const auto Tool = ToolTitle( Tab ); !Tool.isEmpty() ) return Tool;
    const auto& At = Tab.location_;
    if( RemotePanel::IsRemote( At ) ) return RemotePanel::TabText( At, ConnectionProfiles() );
    if( hc::git::IsGit( At ) ) return GitPanel::PlaceTitle( Tab );
    if( const auto Bin = hc::recycle::StoredTitle( At ); !Bin.isEmpty() ) return Bin;
    // 셸 위치는 이름이 아니라 CLSID로 저장된다. 열었을 때처럼 맨 위 위치로 적는다.
    const auto Path = At.kind_ == LocatorKind::Shell ? QStringLiteral( "\\" ) : QString::fromStdString( At.root_ );
    if( const auto Mounted = hc::wfx::Mounts::Shared().Find( Path ) )
    {
        const auto Leaf = hc::wfx::RemotePath( Path ).section( '\\', -1 );
        return hc::wfx::PlainLabel( Leaf.isEmpty() ? Mounted->Name() : Leaf );
    }
    auto Label = QDir::cleanPath( QDir::fromNativeSeparators( Path ) ).section( '/', -1 );
    // 압축 파일 안이면 가장 안쪽 폴더의 이름이다. 압축 파일의 맨 위는 그 압축 파일의 이름이다.
    for( const auto& Hop : At.nesting_ )
        if( const auto Inner = QString::fromStdString( Hop.entry_ ).split( '/', Qt::SkipEmptyParts ); !Inner.isEmpty() ) Label = Inner.last();
    return Label.isEmpty() ? QDir::toNativeSeparators( Path ) : Label;
}

// 명령 줄에서만 쓰는 위치다. 문서 탭 아래의 파일 목록은 다른 폴더일 수 있다.
// 상대 경로 cd도 같은 폴더를 기준으로 삼도록 호출자가 가진 문서 위치를 부모 위치로 바꾼다.
QString CmpPanel::CommandLinePath( hc::storage::Locator* Location ) const
{
    const int Index = CurrentTabIndex();
    return isDocument( Index ) ? documentFolder( Index, Location ) : CurrentPath();
}

QString CmpPanel::documentFolder( int Index, Locator* Location ) const
{
    const auto* Page = Document( Index );
    auto At = Page ? Page->Document()->Location() : vecTabStates[Index]->workspace_.location_;
    QString Folder;
    if( RemotePanel::IsRemote( At ) )
    {
        const auto Parent = RemotePanel::Up( At );
        if( !Parent ) return {};
        At = *Parent;
        Folder = RemotePanel::Path( At );
    }
    else if( At.kind_ == LocatorKind::Archive && !At.nesting_.empty() )
    {
        auto& Member = At.nesting_.back().entry_;
        const auto End = Member.rfind( '/' );
        Member = End == std::string::npos || End == 0 ? "/" : Member.substr( 0, End );
        TabState Parent;
        Parent.location_ = At;
        Folder = PlaceText( Parent );
    }
    else if( At.nesting_.empty() && ( At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb ) )
    {
        const auto File = QDir::fromNativeSeparators( QString::fromStdString( At.root_ ) );
        if( !QDir::isAbsolutePath( File ) ) return {};
        Folder = QDir::toNativeSeparators( QFileInfo( File ).absolutePath() );
        At.root_ = Folder.toStdString();
    }
    if( Location ) *Location = std::move( At );
    return Folder;
}

TabState CmpPanel::CopyAsFolder( int Index ) const
{
    auto Saved = CaptureWorkspace( Index ).tabs_.value( 0 );
    if( !isDocument( Index ) )
    {
        hc::workspace::SetDetail( Saved, {} );
        hc::workspace::SetViewerSession( Saved, {} );
        return Saved;
    }
    // 문서 탭에는 그것이 덮은 화면( Git 이력 · 태그 )과 문서의 세션이 함께 들어 있다. 폴더의 것만 골라 담는다.
    TabState Result;
    Result.id_ = Saved.id_;
    if( documentFolder( Index, &Result.location_ ).isEmpty() )
        Result.location_ = { LocatorKind::Local, QDir::toNativeSeparators( QDir::homePath() ).toStdString() };
    for( const auto* Key : { "columnOrderV2", "groupingLevelsV1", "groupingBySetV1", "groupingV1", "listPresentation", "mode", "hiddenSystem", hc::columns::WorkspaceKey } )
        if( const auto Value = std::as_const( Saved.view_ )[Key]; !Value.isUndefined() ) Result.view_[Key] = Value;
    return Result;
}

QString CmpPanel::PlaceText( const TabState& Tab )
{
    if( !ToolTitle( Tab ).isEmpty() ) return tr( "도구" );
    const auto& At = Tab.location_;
    if( RemotePanel::IsRemote( At ) ) return RemotePanel::Label( At, ConnectionProfiles() );
    if( hc::git::IsGit( At ) ) return hc::ui::GitDisplay( QString::fromStdString( At.root_ ) );
    if( const auto Bin = hc::recycle::StoredTitle( At ); !Bin.isEmpty() ) return Bin;
    if( At.kind_ == LocatorKind::Shell ) return tr( "내 PC" );
    auto Path = hc::wfx::Shown( QString::fromStdString( At.root_ ) );
    for( const auto& Hop : At.nesting_ )
        for( const auto& Part : QString::fromStdString( Hop.entry_ ).split( '/', Qt::SkipEmptyParts ) ) Path += '\\' + Part;
    return QDir::toNativeSeparators( Path );
}

fm::style::Glyph CmpPanel::PlaceGlyph( const TabState& Tab )
{
    using fm::style::Glyph;
    if( const auto Kind = SystemKind( Tab ); Kind == "tag" ) return Glyph::Tag;
    if( Tab.provider_ == "hc.document" ) return Glyph::File;
    if( hc::workspace::TerminalOf( Tab ) ) return Glyph::Terminal;
    if( !ToolTitle( Tab ).isEmpty() ) return Glyph::None;
    const auto& At = Tab.location_;
    const auto Root = QString::fromStdString( At.root_ );
    if( hc::recycle::IsShellBin( At ) || ( At.kind_ == LocatorKind::Local && hc::recycle::Locate( Root ).kind_ != hc::recycle::Place::Kind::None ) )
        return Glyph::Trash;
    if( RemotePanel::IsPeer( At ) ) return Glyph::Computer;
    if( RemotePanel::IsRemote( At ) || hc::wfx::IsWfx( At ) ) return Glyph::Server;
    const bool Unc = Root.startsWith( QStringLiteral( "\\\\?\\UNC\\" ), Qt::CaseInsensitive )
        || ( ( Root.startsWith( QStringLiteral( "\\\\" ) ) || Root.startsWith( QStringLiteral( "//" ) ) ) && !Root.startsWith( QStringLiteral( "\\\\?\\" ) ) );
    if( At.kind_ == LocatorKind::Smb || Unc ) return Glyph::Network;
    const bool DriveRoot = Root.size() >= 2 && Root.size() <= 3 && Root.at( 1 ) == u':' && Root.at( 0 ).isLetter()
        && ( Root.size() == 2 || Root.at( 2 ) == u'\\' || Root.at( 2 ) == u'/' );
    return At.kind_ == LocatorKind::Local && DriveRoot ? Glyph::Drive : Glyph::Folder;
}

QIcon CmpPanel::PlaceIcon( const TabState& Tab, const QWidget* Widget )
{
    const auto Key = hc::git::IsGit( Tab.location_ ) && SystemKind( Tab ).isEmpty() ? QStringLiteral( "commit" ) : ToolIconKey( SystemKind( Tab ) );
    if (Key == "book" || Tab.view_.contains("hc.book.volumeId")) return BookPanel::Icon(Tab.view_,Widget);
    return Key.isEmpty() ? fm::style::tabGlyphIcon( PlaceGlyph( Tab ), Widget ) : fm::style::menuIcon( Key, Widget );
}

QString CmpPanel::toolIcon( int Index ) const
{
    const auto& State = *vecTabStates[Index];
    if (State.workspace_.view_.contains("hc.book.volumeId")) return "book";
    if( qobject_cast<const CQuickView*>( State.QuickView ) ) return {};
    if( const auto Pending = ToolIconKey( pendingSystemKind( Index ) ); !Pending.isEmpty() ) return Pending;
    if( qobject_cast<const CRegistryView*>( State.SystemView ) || qobject_cast<const CRegistryDetailView*>( State.QuickView ) ) return ToolIconKey( "registry" );
    if( qobject_cast<const CEnvironmentView*>( State.SystemView ) || qobject_cast<const CEnvironmentDetailView*>( State.QuickView ) ) return ToolIconKey( "environment" );
    if (auto* Books = BookPanel::Page(State.SystemView); Books && !State.QuickView) return ToolIconKey(Books->Kind());
    if( GitPanel::Page( State.SystemView ) && !State.QuickView ) return ToolIconKey( "git" );
    if( hc::git::IsGit( State.workspace_.location_ ) && !State.SystemView && !State.QuickView && !State.tool_ && pendingSystemKind( Index ).isEmpty() ) return QStringLiteral( "commit" );
    const auto* System = qobject_cast<const CSystemView*>( State.SystemView );
    return !System ? QString{} : ToolIconKey( System->ViewKind() == CSystemView::Kind::Services ? "services" : "processes" );
}

// 탭의 위치 종류 아이콘(시안3). 경로 글자만 보고 정한다(UI 스레드에서 볼륨을 조회하지 않는다).
fm::style::Glyph CmpPanel::tabGlyph( int Index ) const
{
    using fm::style::Glyph;
    const auto& State = *vecTabStates[Index];
    if( const auto* Quick = qobject_cast<const CQuickView*>( State.QuickView ); Quick && !Quick->Title().isEmpty() )
        return Quick->IsModified() || Quick->IsDocument() ? Glyph::File : Glyph::Eye;
    if( State.QuickView && State.QuickView->objectName() == QLatin1String( "hc.git.preview" ) ) return Glyph::Eye;
    if( Document( Index ) || State.workspace_.provider_ == "hc.document" ) return Glyph::File;
    if( Terminal( Index ) || hc::workspace::TerminalOf( State.workspace_ ) ) return Glyph::Terminal;
    const auto Pending = pendingSystemKind( Index );
    if( State.tool_ || TagEditor( Index ) || Pending == "tag" ) return Glyph::Tag;
    if( State.SystemView || !Pending.isEmpty() || qobject_cast<const CRegistryDetailView*>( State.QuickView ) || qobject_cast<const CEnvironmentDetailView*>( State.QuickView ) )
        return Glyph::None;
    const auto* Model = static_cast<const CFSModel*>( State.Model );
    if( State.searchOrigin_ && !( Model && Model->IsFlatListing() ) ) return Glyph::Search;
    if( Model && hc::wfx::IsWfx( Model->WorkspaceLocation() ) ) return Glyph::Server;
    TabState Place;
    Place.location_ = State.workspace_.location_;
    return PlaceGlyph( Place );
}

// 탭에 보이는 이름. 잠근 폴더를 떠나 있으면 Note 에 지금 폴더를 돌려준다.
QString CmpPanel::tabCaption( int Index, QString* Note ) const
{
    const auto State = vecTabStates.value( Index );
    if( !State ) return {};
    if( const auto* Page = Document( Index ) ) {
        if (!Page->book_ && !Page->bookTitle_.isEmpty()) return ToolTitle(State->workspace_);
        return Page->Header();
    }
    if (State->QuickView && State->QuickView->objectName() == "books.error")
        return State->workspace_.view_["hc.book.caption"].toString(ui.tabWidget->tabText(Index));
    if( State->workspace_.provider_ == "hc.document" ) return ToolTitle( State->workspace_ );
    const auto Folder = ui.tabWidget->tabText( Index );
    const auto& Tab = State->workspace_;
    if( !State->tool_ && !State->SystemView && !State->QuickView && awayFromLock( State ) )
    {
        if( Note ) *Note = QStringLiteral( "› " ) + Folder;
        if( !Tab.name_.isEmpty() ) return Tab.name_;
        TabState Place;
        Place.location_ = Tab.lock_.location_;
        return PlaceTitle( Place );
    }
    // 표시는 보일 때만 붙인다. 탭 이름을 저장하거나 고칠 때 섞이지 않게 한다.
    return ( Tab.name_.isEmpty() ? Folder : Tab.name_ ) + ( draftTitle( Index ) ? QStringLiteral( " •" ) : QString{} );
}

std::optional<QString> CmpPanel::draftTitle( int Index ) const
{
    const auto State = vecTabStates.value( Index );
    if( !State ) return {};
    std::optional<hc::workspace::Draft> Item;
    if( const auto* Registry = qobject_cast<const CRegistryDetailView*>( State->QuickView ) ) Item = Registry->CaptureDraft();
    else if( const auto* Environment = qobject_cast<const CEnvironmentDetailView*>( State->QuickView ) ) Item = Environment->CaptureDraft();
    return Item ? std::optional( Item->title_ ) : std::nullopt;
}

QString CmpPanel::tabTip( int Index ) const
{
    const auto State = vecTabStates.value( Index );
    const auto Path = ui.tabWidget->tabToolTip( Index );
    if( !State || ( State->workspace_.name_.isEmpty() && State->workspace_.lock_.kind_ == TabLockKind::None ) || qobject_cast<const CQuickView*>( State->QuickView ) ) return Path;
    const auto& Lock = State->workspace_.lock_;
    const bool Tool = State->tool_ || State->SystemView || !pendingSystemKind( Index ).isEmpty();
    auto Place = Path;
    if( Lock.kind_ != TabLockKind::None && !Tool )
    {
        TabState Locked;
        Locked.location_ = Lock.location_;
        Place = PlaceText( Locked );
    }
    const auto Suffix = Lock.kind_ == TabLockKind::None ? QString{} : Tool ? tr( " · 닫히지 않게 잠금" )
        : Lock.kind_ == TabLockKind::Open ? tr( " · 이동 허용" ) : tr( " · 폴더 고정" );
    return QStringLiteral( "<div style='white-space:pre'><b>%1</b>%2<br>%3</div>" )
        .arg( tabCaption( Index ).toHtmlEscaped(), Suffix.toHtmlEscaped(), Place.toHtmlEscaped() );
}

CmpPanel::TabInfo CmpPanel::DescribeTab( int Index ) const
{
    TabInfo Info;
    const auto State = vecTabStates.value( Index );
    if( !State ) return Info;
    const auto* Quick = qobject_cast<const CQuickView*>( State->QuickView );
    Info.id_ = State->workspace_.id_;
    for (const auto& Key : {"hc.book.volumeId","hc.book.title","hc.book.page","hc.book.kind"})
        if (State->workspace_.view_.contains(Key)) Info.bookView_[Key] = State->workspace_.view_.value(Key);
    // 두 버전의 차이도 빠른 보기 자리에 뜬다. 닫으면 원래 탭이 나온다.
    Info.preview_ = Quick || ( State->QuickView && State->QuickView->objectName() == QLatin1String( "hc.git.preview" ) );
    Info.tool_ = !Info.preview_ && ( State->tool_ || State->SystemView || !pendingSystemKind( Index ).isEmpty() || State->QuickView );
    Info.title_ = Quick && !Quick->Title().isEmpty() ? Quick->Title() : tabCaption( Index, &Info.note_ );
    const auto Tool = toolIcon( Index );
    Info.icon_ = Tool == "book" ? BookPanel::Icon(Info.bookView_,this) : Tool.isEmpty() ? fm::style::tabGlyphIcon( tabGlyph( Index ), this ) : fm::style::menuIcon( Tool, this );
    Info.color_ = State->workspace_.color_;
    Info.lock_ = State->workspace_.lock_.kind_;
    Info.away_ = !Info.tool_ && !Info.preview_ && awayFromLock( State );
    if( Document( Index ) || State->workspace_.provider_ == "hc.document" ) Info.place_ = tr( "문서" );
    else if( Info.tool_ ) Info.place_ = tr( "도구" );
    else
    {
        TabState Place;
        Place.location_ = placeOf( State );
        Info.place_ = PlaceText( Place );
    }
    return Info;
}

std::pair<QString, QString> CmpPanel::DescribeName( int Index ) const
{
    const auto State = vecTabStates.value( Index );
    if( !State ) return {};
    TabState Locked;
    Locked.location_ = State->workspace_.lock_.location_;
    const bool Away = !State->SystemView && !State->QuickView && awayFromLock( State );
    return { State->workspace_.name_, Away ? PlaceTitle( Locked ) : ui.tabWidget->tabText( Index ) };
}

void CmpPanel::ActivateTab( int Index )
{
    if( Index < 0 || Index >= vecTabStates.size() ) return;
    // 처음 보는 탭은 화면을 새로 만든다. 그 사이에 목록을 떠난 포커스가 다른 패널로 넘어가지 않게 되찾는다.
    const auto* Focus = QApplication::focusWidget();
    const bool Held = Focus && ui.tabWidget->isAncestorOf( Focus );
    ui.tabWidget->setCurrentIndex( Index );
    if( Held ) SetFocusView( CurrentTabIndex() );
}

int CmpPanel::FindTab( const QString& Id ) const
{
    for( int Index = 0; !Id.isEmpty() && Index < vecTabStates.size(); ++Index )
        if( vecTabStates[Index]->workspace_.id_ == Id ) return Index;
    return -1;
}

QStringList CmpPanel::TabIds() const
{
    QStringList Result;
    for( const auto& State : vecTabStates ) Result.append( State->workspace_.id_ );
    return Result;
}

QStringList CmpPanel::RecentTabs() const
{
    const auto All = TabIds();
    QStringList Result;
    if( const auto Current = vecTabStates.value( CurrentTabIndex() ) ) Result.append( Current->workspace_.id_ );
    for( const auto& Id : recent_ ) if( All.contains( Id ) && !Result.contains( Id ) ) Result.append( Id );
    for( const auto& Id : All ) if( !Result.contains( Id ) ) Result.append( Id );
    return Result;
}

QStringList CmpPanel::SwitchOrder() const
{
    return hc::tabs::CurrentSettings().order_ == "recent" ? RecentTabs() : TabIds();
}

void CmpPanel::markRecent( const QString& Id )
{
    recent_.removeAll( Id );
    recent_.prepend( Id );
    if( recent_.size() > MaxTabs * 2 ) recent_.resize( MaxTabs * 2 );
}

void CmpPanel::stepTab( int Delta )
{
    const auto Order = SwitchOrder();
    const auto Current = vecTabStates.value( CurrentTabIndex() );
    if( Order.size() <= 1 || !Current ) return;
    const auto At = Order.indexOf( Current->workspace_.id_ );
    ActivateTab( FindTab( Order[( At + Delta + Order.size() ) % Order.size()] ) );
}

// ---------------------------------------------------------------- 닫기

bool CmpPanel::CanCloseTab( int Index ) const
{
    if( Index < 0 || Index >= vecTabStates.size() ) return false;
    return vecTabStates[Index]->tool_ || fileTabCount() > 1;
}

int CmpPanel::tabAfterClose( int Closed ) const
{
    const auto Rule = hc::tabs::CurrentSettings().afterClose_;
    const int Right = std::min( Closed, int( vecTabStates.size() ) - 1 );
    if( Rule == "left" ) return std::max( 0, Closed - 1 );
    if( Rule == "previous" )
        for( const auto& Id : recent_ ) if( const int Index = FindTab( Id ); Index >= 0 ) return Index;
    return Right;
}

void CmpPanel::RequestCloseTab( int Index )
{
    if( !CanCloseTab( Index ) ) return;
    if( vecTabStates[Index]->workspace_.lock_.kind_ != TabLockKind::None && hc::tabs::CurrentSettings().lockedClose_ != "close" ) showLockNotice( Index );
    else closeTabAt( Index );
}

void CmpPanel::showLockNotice( int Index )
{
    ClearLockNotice();
    const auto Id = vecTabStates[Index]->workspace_.id_;
    lockNotice_ = new LockNotice( tr( "‘%1’ 탭은 잠겨 있습니다" ).arg( tabCaption( Index ) ), [this, Id] {
        if( const int Now = FindTab( Id ); Now >= 0 ) closeTabAt( Now );
    }, this );
    auto* Row = ui.verticalLayout->findChild<QHBoxLayout*>("hc.books.row",Qt::FindDirectChildrenOnly);
    const int Tabs = Row ? ui.verticalLayout->indexOf(Row) : ui.verticalLayout->indexOf(tabs_);
    ui.verticalLayout->insertWidget(Tabs + 1, lockNotice_);
}

void CmpPanel::ClearLockNotice()
{
    if( !lockNotice_ ) return;
    lockNotice_->hide();
    lockNotice_->deleteLater();
    lockNotice_.clear();
}

int CmpPanel::CloseTabs( const QStringList& Ids, const hc::ui::UnsavedItems* Confirmed )
{
    hc::ui::UnsavedItems Approved;
    if( !Confirmed && !ConfirmDocuments( { { this, Ids } }, Approved ) ) return 0;
    int Closed = 0;
    setUpdatesEnabled( false );
    for( const auto& Id : Ids )
        if( const int Index = FindTab( Id ); Index >= 0 && vecTabStates[Index]->workspace_.lock_.kind_ == TabLockKind::None && closeTabAt( Index, Confirmed ? Confirmed : &Approved ) ) ++Closed;
    setUpdatesEnabled( true );
    return Closed;
}

QStringList CmpPanel::DuplicatePlaces() const
{
    QStringList Result;
    QList<bool> Seen( vecTabStates.size(), false );
    const auto Plain = [this]( int Index ) {
        const auto& State = vecTabStates[Index];
        return !State->tool_ && !State->SystemView && !State->QuickView && !State->searchOrigin_ && pendingSystemKind( Index ).isEmpty();
    };
    for( int First = 0; First < vecTabStates.size(); ++First )
    {
        if( Seen[First] || !Plain( First ) ) continue;
        QList<int> Same{ First };
        for( int Other = First + 1; Other < vecTabStates.size(); ++Other )
            if( !Seen[Other] && Plain( Other ) && hc::workspace::SamePlace( placeOf( vecTabStates[First] ), placeOf( vecTabStates[Other] ) ) )
            {
                Seen[Other] = true;
                Same.append( Other );
            }
        if( Same.size() == 1 ) continue;
        const auto Locked = [this]( int Index ) { return vecTabStates[Index]->workspace_.lock_.kind_ != TabLockKind::None; };
        const bool AnyLocked = std::ranges::any_of( Same, Locked );
        const int Keep = AnyLocked ? -1 : Same.contains( CurrentTabIndex() ) ? CurrentTabIndex() : First;
        for( const int Index : Same ) if( Index != Keep && !Locked( Index ) ) Result.append( vecTabStates[Index]->workspace_.id_ );
    }
    return Result;
}

// ---------------------------------------------------------------- 새 탭

int CmpPanel::NewTabIndex( int From ) const
{
    const auto Rule = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject()["newTabPosition"]
        .toString( hc::defaults::DefaultValue( "general/newTabPosition" ).toString() );
    const int Count = int( vecTabStates.size() );
    return Rule == "first" ? 0 : Rule == "left" ? qBound( 0, From, Count ) : Rule == "right" ? qBound( 0, From + 1, Count ) : Count;
}

void CmpPanel::renumberTabs()
{
    for( int Index = 0; Index < vecTabStates.size(); ++Index ) vecTabStates[Index]->Index = Index;
}

void CmpPanel::moveTab( int From, int To )
{
    if( From == To ) return;
    QSignalBlocker Blocker( ui.tabWidget );
    ui.tabWidget->tabBar()->moveTab( From, To );
    vecTabStates.move( From, To );
    renumberTabs();
}

int CmpPanel::InsertTab( TabState Tab, int At, bool Show )
{
    if( vecTabStates.size() >= TabLimit() ) return -1;
    const int Count = int( vecTabStates.size() );
    At = At < 0 ? Count : std::min( At, Count );
    // 화면과 목록은 탭을 처음 볼 때 만든다. 다시 켰을 때 되살린 탭과 같다.
    auto State = std::make_shared<TyTabState>();
    State->workspace_ = std::move( Tab );
    State->workspace_.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
    State->pending_ = State->restoreSelection_ = true;
    prepareTerminal( State );
    prepareDocument( State );
    {
        QSignalBlocker Blocker( ui.tabWidget );
        ui.tabWidget->insertTab( At, new QWidget( this ), QString{} );
        vecTabStates.insert( At, State );
        renumberTabs();
        applyPendingTitle( At );
        if( Show ) ui.tabWidget->setCurrentIndex( At );
    }
    if( Show ) on_tabWidget_currentChanged( At ); else syncPanelChrome();
    emit sigViewSettingsChanged();
    return FindTab( State->workspace_.id_ );
}

void CmpPanel::DuplicateTab( int Index )
{
    if( Index < 0 || Index >= vecTabStates.size() ) return;
    if( Index == CurrentTabIndex() ) { AddTab(); return; }
    auto Copy = CopyAsFolder( Index );
    Copy.name_.clear(); Copy.color_ = 0; Copy.lock_ = {};
    // 새 탭과 같다. 보기 방식은 패널의 기본값을 쓴다.
    Copy.view_ = {};
    InsertTab( Copy, NewTabIndex( Index ), true );
}

// 목록( 정렬 · 거르기 )의 항목을 이 패널 모델의 항목으로 바꾼다. 폴더가 아니면 빈 값.
static nsHC::TySpFileSource FolderEntry( const CFSModel* Model, QModelIndex Item )
{
    while( const auto* Proxy = qobject_cast<const QAbstractProxyModel*>( Item.model() ) ) Item = Proxy->mapToSource( Item );
    if( !Item.isValid() || !Model || Item.model() != Model ) return {};
    const auto Entry = Model->GetFileInfo( Item );
    return Entry && ( Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ) ? Entry : nsHC::TySpFileSource{};
}

bool CmpPanel::IsFolder( const QModelIndex& SrcIndex ) const
{
    const auto State = vecTabStates.value( CurrentTabIndex() );
    if( !State || State->tool_ || State->SystemView || State->pending_ ) return false;
    const auto Entry = FolderEntry( static_cast<const CFSModel*>( State->Model ), SrcIndex );
    return Entry && ( Entry->Name_ == ".." ? ParentPlace( CurrentTabIndex() ).has_value() : bool( Entry->storageEntry_ ) );
}

std::optional<TabState> CmpPanel::FolderTab( const QModelIndex& SrcIndex ) const
{
    const int Index = CurrentTabIndex();
    if( !IsFolder( SrcIndex ) ) return {};
    const auto State = vecTabStates[Index];
    const auto Entry = FolderEntry( static_cast<const CFSModel*>( State->Model ), SrcIndex );
    if( Entry->Name_ == ".." ) return ParentTab( Index );
    auto At = Entry->storageEntry_->locator_;
    auto Next = freshTab( Index );
    if( At.kind_ == LocatorKind::Plugin && !RemotePanel::IsRemote( At ) ) At.root_ = hc::workspace::PluginPath( At ).toStdString();
    if( RemotePanel::IsRemote( At ) || ( At.kind_ != LocatorKind::Plugin && At.kind_ != LocatorKind::Archive ) ) { Next.provider_.clear(); Next.nativeRoot_.clear(); }
    Next.location_ = At;
    return Next;
}

TabState CmpPanel::freshTab( int Index ) const
{
    auto Next = CaptureWorkspace( Index ).tabs_.value( 0 );
    Next.name_.clear(); Next.color_ = 0; Next.lock_ = {};
    Next.selection_.clear(); Next.focus_.clear(); Next.view_ = {};
    return Next;
}

std::optional<Locator> CmpPanel::ParentPlace( int Index ) const
{
    const auto State = vecTabStates.value( Index );
    if( !State || State->tool_ || State->SystemView || !pendingSystemKind( Index ).isEmpty() ) return {};
    const auto Here = placeOf( State );
    auto At = Here;
    if( const auto Commit = hc::git::ParseLocation( At ) )
    {
        // 커밋 안의 압축 파일을 보고 있으면 그 압축 파일이 있는 폴더로 나간다.
        const auto* Model = static_cast<const CFSModel*>( State->Model );
        if( Model && !State->pending_ && Model->GetRoot() && Model->GetRoot()->property( "hc.git.mount" ).isValid() ) return At;
        const auto Up = hc::git::ParentOf( *Commit );
        return Up ? std::optional( hc::git::ToLocator( *Up ) ) : std::nullopt;
    }
    if( RemotePanel::IsRemote( At ) ) return RemotePanel::UpVisible( At );
    if( !At.nesting_.empty() )
    {
        const auto Up = []( std::string Entry ) {
            while( Entry.size() > 1 && Entry.ends_with( '/' ) ) Entry.pop_back();
            const auto Cut = Entry.rfind( '/' );
            return Cut == std::string::npos || Cut == 0 ? std::string( "/" ) : Entry.substr( 0, Cut );
        };
        auto& Entry = At.nesting_.back().entry_;
        if( !Entry.empty() && Entry != "/" ) { Entry = Up( Entry ); return At; }
        // 압축 파일의 맨 위다. 그 압축 파일이 있는 폴더로 나간다.
        if( At.nesting_.size() > 1 )
        {
            At.nesting_.pop_back();
            At.nesting_.back().entry_ = Up( At.nesting_.back().entry_ );
            return At;
        }
        At = { At.root_.starts_with( "\\\\" ) || At.root_.starts_with( "//" ) ? LocatorKind::Smb : LocatorKind::Local, At.root_ };
    }
    if( At.kind_ == LocatorKind::Plugin )
    {
        auto Path = hc::workspace::PluginPath( At );
        while( Path.size() > 1 && Path.endsWith( '\\' ) ) Path.chop( 1 );
        if( Path.size() <= 1 ) return {};
        const auto Cut = Path.lastIndexOf( '\\' );
        At.root_ = ( Cut <= 0 ? QStringLiteral( "\\" ) : Path.left( Cut ) ).toStdString();
        return At;
    }
    At = hc::workspace::RecoveryParentLocation( At );
    // 드라이브의 맨 위에는 상위 폴더가 없다.
    if( At.kind_ == LocatorKind::Shell || hc::workspace::SamePlace( At, Here ) ) return {};
    return At;
}

std::optional<TabState> CmpPanel::ParentTab( int Index ) const
{
    const auto At = ParentPlace( Index );
    if( !At ) return {};
    auto Next = freshTab( Index );
    if( At->kind_ == LocatorKind::Local || At->kind_ == LocatorKind::Smb ) { Next.provider_.clear(); Next.nativeRoot_.clear(); }
    Next.location_ = *At;
    return Next;
}

int CmpPanel::FindPlace( const Locator& Place ) const
{
    for( int Index = 0; Index < vecTabStates.size(); ++Index )
    {
        const auto& State = vecTabStates[Index];
        if( !State->tool_ && !State->SystemView && !State->QuickView && !State->searchOrigin_ && pendingSystemKind( Index ).isEmpty()
            && hc::workspace::SamePlace( placeOf( State ), Place ) ) return Index;
    }
    return -1;
}

int CmpPanel::OpenFolderTab( const TabState& Tab, int From )
{
    if( hc::tabs::CurrentSettings().openExisting_ )
        if( const int Found = FindPlace( Tab.location_ ); Found >= 0 )
        {
            ui.tabWidget->setCurrentIndex( Found );
            return Found;
        }
    const auto Origin = placeOf( vecTabStates.value( From ) );
    const int Index = InsertTab( Tab, NewTabIndex( From ), true );
    // 상위 폴더로 갔으면 떠나온 폴더에 커서를 둔다.
    if( const auto State = vecTabStates.value( Index ); State && Origin.nesting_.empty() )
    {
        const auto Commit = hc::git::ParseLocation( Origin );
        auto Up = RemotePanel::IsRemote( Origin ) ? RemotePanel::UpVisible( Origin ) : std::optional( hc::workspace::RecoveryParentLocation( Origin ) );
        if( Commit )
        {
            const auto Parent = hc::git::ParentOf( *Commit );
            Up = Parent ? std::optional( hc::git::ToLocator( *Parent ) ) : std::nullopt;
        }
        if( Up && hc::workspace::SamePlace( *Up, Tab.location_ ) )
        {
            const bool Remote = RemotePanel::IsRemote( Origin );
            State->revealName_ = Remote ? RemotePanel::Path( Origin ) : Commit ? hc::git::DisplayPath( Commit->path_ ).section( '/', -1 ) : QDir::cleanPath( QDir::fromNativeSeparators( QString::fromStdString( Origin.root_ ) ) ).section( '/', -1 );
            State->revealFolder_ = Remote ? RemotePanel::Path( Tab.location_ ) : QString::fromStdString( Tab.location_.root_ );
        }
    }
    return Index;
}

// ---------------------------------------------------------------- 이름 · 색 · 잠금

void CmpPanel::RenameTab( int Index, const QString& Name, int Color )
{
    const auto State = vecTabStates.value( Index );
    if( !State ) return;
    State->workspace_.name_ = Name.simplified().left( hc::workspace::MaxTabName );
    State->workspace_.color_ = Color > 0 && Color <= hc::workspace::MaxTabColor ? Color : 0;
    syncPanelChrome();
    emit sigViewSettingsChanged();
}

void CmpPanel::SetTabColor( int Index, int Color )
{
    if( const auto State = vecTabStates.value( Index ) ) RenameTab( Index, State->workspace_.name_, Color );
}

void CmpPanel::SetTabLock( int Index, TabLockKind Kind )
{
    const auto State = vecTabStates.value( Index );
    if( !State ) return;
    auto& Lock = State->workspace_.lock_;
    // 떠나 있는 탭을 폴더 고정으로 바꾸면 지금 보고 있는 폴더에 고정한다.
    if( Kind == TabLockKind::None ) { Lock = {}; State->lockKept_.reset(); }
    else if( Lock.kind_ == TabLockKind::None || ( Kind == TabLockKind::Closed && awayFromLock( State ) ) )
    {
        const auto Now = CaptureWorkspace( Index ).tabs_.value( 0 );
        Lock = { Kind, placeOf( State ), Now.provider_, Now.nativeRoot_, Now.focus_ };
        State->lockKept_.reset();
    }
    else Lock.kind_ = Kind;
    State->lockSettling_ = false;
    syncPanelChrome();
    emit sigViewSettingsChanged();
}

Locator CmpPanel::placeOf( const TySpTabState& State ) const
{
    if( !State ) return {};
    if( State->searchOrigin_ ) return State->searchOrigin_->location_;
    const auto* Model = static_cast<const CFSModel*>( State->Model );
    if( !Model || State->pending_ ) return State->workspace_.location_;
    // 커밋 안의 압축 파일은 임시 사본으로 연다. 저장할 때처럼 원래 커밋 폴더를 위치로 삼는다.
    if( const auto Root = Model->GetRoot(); Root && Root->property( "hc.git.mount" ).isValid() )
        return { LocatorKind::Plugin, Root->property( "hc.git.mount" ).toString().toStdString() };
    auto At = Model->WorkspaceLocation();
    if( At.root_.empty() && At.nesting_.empty() ) return State->workspace_.location_;
    if( At.kind_ == LocatorKind::Plugin ) At.root_ = hc::workspace::PluginPath( At ).toStdString();
    return At;
}

bool CmpPanel::awayFromLock( const TySpTabState& State ) const
{
    const auto& Lock = State->workspace_.lock_;
    if( Lock.kind_ == TabLockKind::None || State->tool_ ) return false;
    // 커밋 폴더 안의 압축 파일로 들어간 것도 떠난 것이다. 위치는 그 압축 파일이 있는 커밋 폴더로 적는다.
    const auto* Model = static_cast<const CFSModel*>( State->Model );
    if( Model && !State->pending_ && Model->GetRoot() && Model->GetRoot()->property( "hc.git.mount" ).isValid() ) return true;
    return !hc::workspace::SamePlace( placeOf( State ), Lock.location_ );
}

void CmpPanel::keepLocked( const TySpTabState& State )
{
    if( !State || State->workspace_.lock_.kind_ == TabLockKind::None || State->tool_ || State->pending_ || State->lockKept_ || !State->Model
        || static_cast<const CFSModel*>( State->Model )->HasPlaceholder() || awayFromLock( State ) ) return;
    State->lockKept_ = CaptureWorkspace( int( vecTabStates.indexOf( State ) ) ).tabs_.value( 0 );
}

TabState CmpPanel::lockedState( const TySpTabState& State ) const
{
    const auto& Now = State->workspace_;
    auto Result = State->lockKept_ ? *State->lockKept_ : Now;
    if( !State->lockKept_ )
    {
        Result.location_ = Now.lock_.location_;
        Result.provider_ = Now.lock_.provider_;
        Result.nativeRoot_ = Now.lock_.nativeRoot_;
        Result.focus_ = Now.lock_.focus_;
        Result.selection_.clear();
        if( const auto* View = qobject_cast<const CGridView*>( State->View ) ) Result.view_ = View->CaptureWorkspaceView();
    }
    Result.id_ = Now.id_;
    Result.name_ = Now.name_; Result.color_ = Now.color_; Result.lock_ = Now.lock_;
    return Result;
}

void CmpPanel::splitLockedTab( const TySpTabState& State )
{
    int Index = int( vecTabStates.indexOf( State ) );
    if( Index < 0 || vecTabStates.size() >= TabLimit() ) return;
    auto Holder = std::make_shared<TyTabState>();
    // 잠근 탭이 제자리와 id 를 지킨다. 떠난 목록이 새 탭이다.
    Holder->workspace_ = lockedState( State );
    Holder->pending_ = Holder->restoreSelection_ = true;
    auto& Moved = State->workspace_;
    Moved.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
    State->Model->setProperty( "hc.tabId", Moved.id_ );
    Moved.name_.clear(); Moved.color_ = 0; Moved.lock_ = {};
    State->lockKept_.reset();
    State->lockSettling_ = false;

    // 잠기지 않은 탭을 다시 쓰는 설정이면 가장 가까운 탭의 자리와 이름을 이어받는다.
    int Reused = -1;
    if( hc::tabs::CurrentSettings().lockedNavigate_ == "reuse" )
        for( int Other = 0; Other < vecTabStates.size(); ++Other )
        {
            const auto& Tab = vecTabStates[Other];
            if( Other == Index || Tab->tool_ || Tab->SystemView || Tab->QuickView || Tab->searchOrigin_ || Tab->workspace_.lock_.kind_ != TabLockKind::None || !pendingSystemKind( Other ).isEmpty() ) continue;
            if( Reused < 0 || std::abs( Other - Index ) < std::abs( Reused - Index ) || ( std::abs( Other - Index ) == std::abs( Reused - Index ) && Other > Index ) ) Reused = Other;
        }
    QWidget* Retired = nullptr;
    {
        QSignalBlocker Blocker( ui.tabWidget );
        if( Reused >= 0 )
        {
            const auto Victim = vecTabStates[Reused];
            Moved.name_ = Victim->workspace_.name_; Moved.color_ = Victim->workspace_.color_;
            Moved.history_ = Victim->workspace_.history_; Moved.historyIndex_ = Victim->workspace_.historyIndex_;
            Moved.historyConnections_ = Victim->workspace_.historyConnections_;
            State->Model->setProperty( "hc.historyTarget", {} );
            Retired = ui.tabWidget->widget( Reused );
            ui.tabWidget->removeTab( Reused );
            vecTabStates.removeAt( Reused );
            if( Reused < Index ) --Index;
        }
        ui.tabWidget->insertTab( Index, new QWidget( this ), QString{} );
        vecTabStates.insert( Index, Holder );
        renumberTabs();
        applyPendingTitle( Index );
    }
    // 도착한 목록은 지금 잠근 탭의 바로 오른쪽에 있다.
    const int Live = Index + 1;
    if( Reused >= 0 ) moveTab( Live, Reused < Live ? Reused : std::min( Reused, int( vecTabStates.size() ) - 1 ) );
    else moveTab( Live, std::min( NewTabIndex( Index ), int( vecTabStates.size() ) - 1 ) );
    delete Retired;
    // 방금 떠난 잠긴 탭이 직전에 보던 탭이다.
    recent_.removeAll( Holder->workspace_.id_ );
    if( State == vecTabStates.value( CurrentTabIndex() ) ) recent_ = QStringList{ Moved.id_, Holder->workspace_.id_ } + recent_;
    else { recent_.append( Holder->workspace_.id_ ); recent_.append( Moved.id_ ); }
    emit sigViewSettingsChanged();
}

void CmpPanel::rewindLocked( int Index )
{
    const auto State = vecTabStates.value( Index );
    if( !State || State->tool_ || State->pending_ || !State->Model || State->QuickView || State->SystemView || !awayFromLock( State ) ) return;
    if( State->searchOrigin_ ) stopEverythingSearch( Index, false );
    auto* Model = static_cast<CFSModel*>( State->Model );
    auto Next = lockedState( State );
    Next.history_ = State->workspace_.history_; Next.historyIndex_ = State->workspace_.historyIndex_;
    Next.historyConnections_ = State->workspace_.historyConnections_;
    Next.view_ = static_cast<CGridView*>( State->View )->CaptureWorkspaceView();
    State->workspace_ = Next;
    State->pending_ = State->restoreSelection_ = true;
    State->lockKept_.reset();
    State->revealName_.clear();
    // 늦게 오는 응답이 되돌린 탭을 다시 옮기지 않게 한다.
    Model->setProperty( "hc.restoreTicket", QUuid::createUuid().toString() );
    Model->setProperty( "hc.restorePending", false );
    Model->setProperty( "hc.historyTarget", {} );
    Model->SetPlaceholder( Next.location_, {}, true );
    restoreFileTitle( Index );
}

void CmpPanel::ReturnToLock( int Index )
{
    const auto State = vecTabStates.value( Index );
    if( !State || State->tool_ || !State->Model || State->pending_ || !awayFromLock( State ) ) return;
    if( State->QuickView && !CloseQuickView( Index ) ) return;
    if( State->SystemView && !HideSystemView( Index ) ) return;
    rewindLocked( Index );
    if( Index == CurrentTabIndex() )
    {
        restoreTab( Index );
        updateWorkspaceStatus();
    }
    syncPanelChrome();
}

void CmpPanel::RelockHere( int Index )
{
    const auto State = vecTabStates.value( Index );
    if( !State || State->workspace_.lock_.kind_ == TabLockKind::None ) return;
    const auto Kind = State->workspace_.lock_.kind_;
    State->workspace_.lock_ = {};
    SetTabLock( Index, Kind );
}

// ---------------------------------------------------------------- 패널 사이

bool CmpPanel::MoveCurrentTabTo( CmpPanel* Target )
{
    return CTabTransfer::Move( this, Target, CurrentTabIndex(), -1 ).isEmpty();
}

bool CmpPanel::MoveTabTo( CmpPanel* Target, int Index, int At )
{
    return CTabTransfer::Move( this, Target, Index, At, true ).isEmpty();
}

bool CmpPanel::AddTabOrTell( bool Navigate )
{
    if( AddTab( Navigate ) ) return true;
    const auto* Set = CPanelSet::Owner( this );
    if( const auto* Window = qobject_cast<QMainWindow*>( window() ) )
        Window->statusBar()->showMessage( tr( "%1에는 탭을 %2개까지 열 수 있습니다." ).arg( Set ? Set->DisplayName( this ) : QString{} ).arg( MaxTabs ), 8000 );
    return false;
}

bool CmpPanel::CopyTabTo( CmpPanel* Target, int Index, int At )
{
    return CTabTransfer::Copy( this, Target, Index, At ).isEmpty();
}

void CmpPanel::SetTabEmphasis( int Index, fm::style::TabEmphasis Emphasis )
{
    if( !tabs_ || Index < 0 || Index >= tabs_->tabBar()->count() ) return;
    auto Mark = tabs_->tabMark( Index );
    if( Mark.emphasis == Emphasis ) return;
    Mark.emphasis = Emphasis;
    tabs_->setTabMark( Index, Mark );
}

bool CmpPanel::TabFileDrag( QEvent* Event, int Index, QWidget* At )
{
    const auto State = vecTabStates.value( Index );
    if( !State || State->tool_ || State->SystemView || !pendingSystemKind( Index ).isEmpty() ) { Event->ignore(); return false; }
    if( auto* List = qobject_cast<CGridView*>( State->View ); List && !State->pending_ )
    {
        List->HandleFileDrag( Event, At, true, Index != CurrentTabIndex() );
        return true;
    }
    // 아직 열지 않은 탭은 목록이 없다. 디스크 폴더면 위치만으로 받는다.
    const auto& Place = State->workspace_.location_;
    if( ( Place.kind_ == LocatorKind::Local || Place.kind_ == LocatorKind::Smb ) && Place.nesting_.empty() && hc::recycle::Locate( QString::fromStdString( Place.root_ ) ).kind_ == hc::recycle::Place::Kind::None )
        for( const auto& Other : vecTabStates )
            if( auto* List = qobject_cast<CGridView*>( Other->View ) )
            {
                List->HandleFileDrag( Event, At, true, true, QDir::cleanPath( QDir::fromNativeSeparators( QString::fromStdString( Place.root_ ) ) ) );
                return true;
            }
    Event->ignore();
    return false;
}
