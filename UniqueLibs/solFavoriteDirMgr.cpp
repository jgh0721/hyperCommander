#include "stdafx.h"
#include "solFavoriteDirMgr.hpp"
#include "gitDisplay.hpp"
#include "shellFolderToken.hpp"
#include "remote/favorite.hpp"
#include "remote/panelSessions.hpp"
#include "UIs/dlgOpts.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

#include "commandMgr.hpp"
#include "UIs/dlgFavoriteDir.hpp"

#include <fmstyle/Glyphs.h>
#include <fmstyle/ThemeManager.h>
#include <QStorageInfo>
#include <ShlObj.h>
#include "qtMessageDialog.hpp"

DECLARE_CMNLIBSV2_NAMESPACE

namespace RemotePanel = hc::remote::panel;

///////////////////////////////////////////////////////////////////////////////
///

qsizetype CFavoriteDirMgr::GetCount() const
{
    return vecItems_.count();
}

QVector<QString> CFavoriteDirMgr::GetNames() const
{
    QVector< QString > VecNames;
    for( const auto& Item : vecItems_ )
        VecNames.push_back( Item.Name );
    return VecNames;
}

CFavoriteDirMgr::TyFavoriteDir CFavoriteDirMgr::GetItem( qsizetype Idx ) const
{
    Q_ASSERT( Idx >= 0 && Idx < GetCount() );
    return vecItems_[ Idx ];
}

CFavoriteDirMgr::TyFavoriteDir CFavoriteDirMgr::GetItem( const QString& Name ) const
{
    for( const auto& Item : vecItems_ )
    {
        if( Item.Name.compare( Name, Qt::CaseInsensitive ) != 0 )
            continue;

        return Item;
    }

    return {};
}

void CFavoriteDirMgr::SetItem( TyFavoriteDir Item )
{
    qsizetype Search = -1;
    const auto Names = GetNames();
    for( qsizetype Idx = 0; Idx < Names.count(); ++Idx )
    {
        if( Names[ Idx ].compare( Item.Name, Qt::CaseInsensitive ) != 0 )
            continue;

        Search = Idx;
        break;
    }

    if( Search < 0 )
        vecItems_.push_back( Item );
    else
        vecItems_[ Search ] = Item;

    SaveSettings();
}

void CFavoriteDirMgr::RemoveItem( const QString& Name )
{
    for( int idx = 0; idx < vecItems_.size(); ++idx )
    {
        const auto& Item = vecItems_[ idx ];
        if( Item.Name != Name )
            continue;

        vecItems_.removeAt( idx );
        break;
    }

    SaveSettings();
}

CFavoriteDirMgr::TyEnDrivesOn CFavoriteDirMgr::GetDrivesOn() const
{
    return drivesOn_;
}

void CFavoriteDirMgr::SetDrivesOn( TyEnDrivesOn DrivesOn )
{
    drivesOn_ = DrivesOn;
    SaveSettings();
}

bool CFavoriteDirMgr::ApplyConfiguration( QVector<TyFavoriteDir> Items, TyEnDrivesOn DrivesOn )
{
    return ApplyConfiguration(std::move(Items), DrivesOn, shellPathsOn_, shellPaths_);
}

bool CFavoriteDirMgr::ApplyConfiguration(QVector<TyFavoriteDir> Items, TyEnDrivesOn DrivesOn, TyEnDrivesOn ShellPathsOn, QStringList ShellPaths,
                                          std::optional<TyEnDrivesOn> ConnectionsOn)
{
    const auto PreviousConnections = connectionsOn_;
    connectionsOn_ = ConnectionsOn.value_or(connectionsOn_);
    const auto PreviousShellOn = shellPathsOn_;
    const auto PreviousShellPaths = shellPaths_;
    const auto PreviousSettings = hc::settings::AppSettings().Read( hc::settings::Section::Favorites );
    const auto PreviousItems = vecItems_;
    const auto PreviousDrives = drivesOn_;
    vecItems_ = std::move( Items );
    drivesOn_ = DrivesOn;
    shellPathsOn_ = ShellPathsOn;
    shellPaths_ = std::move(ShellPaths);
    if( SaveSettings() ) return true;
    // Put updates the in-memory settings before attempting its atomic write.
    // Restore that draft too, so a later unrelated save cannot persist a failed edit.
    hc::settings::AppSettings().Put( hc::settings::Section::Favorites, PreviousSettings );
    vecItems_ = PreviousItems;
    drivesOn_ = PreviousDrives;
    connectionsOn_ = PreviousConnections;
    shellPathsOn_ = PreviousShellOn;
    shellPaths_ = PreviousShellPaths;
    return false;
}

namespace
{
    // 메뉴는 명령을 처리하기 전에 사라질 수 있다. 부착 전의 독립 메뉴만 현재 창을 쓴다.
    CommandWindow* FavoriteOwner(QMenu* Menu)
    {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge) return nullptr;
        return Menu->parent() ? Bridge->For(Menu) : Bridge->Current();
    }

    template<class... Args, class F> auto FavoriteCommand(QMenu* Menu, F Invoke)
    {
        return [Owner = QPointer<CommandWindow>(FavoriteOwner(Menu)), Invoke](Args... Values) {
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            if (Bridge && Owner) Bridge->RunFrom(Owner, [&](CommandWindow*) { Invoke(Values...); });
        };
    }
}

void CFavoriteDirMgr::ConstructDirMenu( QMenu* Menu )
{
    Q_ASSERT( Menu != nullptr );
    if( Menu == nullptr )
        return;

    const auto& Colors = fm::style::ThemeManager::instance().colors();
    using fm::style::Token;
    // Header row (board Prop-Fav-Menu): title only, never the active item.
    const auto Header = Menu->addAction( fm::style::glyphIcon( fm::style::Glyph::Folder, Colors[ Token::Folder ] ), QObject::tr( "폴더 즐겨찾기" ) );
    Header->setEnabled( false );
    Header->setProperty( "fm.menuCaption", true );
    Menu->addSeparator();

    const auto Profiles = hc::settings::AppSettings().Read(hc::settings::Section::Connections).toObject();
    const auto Connections = [&] {
        const auto Items = Profiles["items"].toArray();
        if (Items.isEmpty()) return;
        auto* Servers = Menu->addMenu(fm::style::glyphIcon(fm::style::Glyph::Server, Colors[Token::Fg2]), tr("연결(&N)"));
        Servers->setObjectName("hc.favorites.connections");
        const auto AddGroup = [&](const QString& Folder, const QString& Title) {
            bool First = true;
            for (const auto& Value : Items) {
                const auto Item = Value.toObject();
                if (Item["type"] != "sftp" || Item["folder"].toString() != Folder) continue;
                if (First && !Title.isEmpty()) {
                    auto* Caption = Servers->addAction(QString(Title).replace('&', "&&"));
                    Caption->setEnabled(false);
                    Caption->setProperty("fm.menuCaption", true);
                }
                First = false;
                RemotePanel::ConnectionAction(Servers, Item, FavoriteCommand<const QString&>(Menu, [](const QString& Path) {
                    TyStCommandMgr::GetInstance()->ProcessFavoriteDir("cd " + Path, Path);
                }));
            }
        };
        AddGroup({}, {});
        for (const auto& Value : Profiles["folders"].toArray()) {
            const auto Folder = Value.toObject();
            AddGroup(Folder["id"].toString(), Folder["name"].toString());
        }
        Servers->addSeparator();
        auto* Window = Menu->parentWidget() ? Menu->parentWidget()->window() : Menu;
        RemotePanel::AddConnection(Servers, Window);
        auto* Manage = Servers->addAction(tr("연결 관리…"));
        connect(Manage, &QAction::triggered, Window, [Window] {
            QMainOpts Options(Window);
            Options.ShowSearchPage("connections");
            Options.exec();
        });
    };
    if( drivesOn_ == DRIVES_ON_TOP )
        createDrives( Menu );
    if( shellPathsOn_ == DRIVES_ON_TOP ) createShellPaths(Menu);
    if (connectionsOn_ == DRIVES_ON_TOP) Connections();

    // Items 1~9 get their number as the menu mnemonic; the target path is the right-hand tail.
    const QFontMetrics Metrics( Menu->font() );
    int Number = 0;
    for( const auto& Dir : vecItems_ )
    {
        ++Number;
        auto Name = Dir.Name; Name.replace( '&', QStringLiteral( "&&" ) );
        const auto Caption = Number <= 9 ? QStringLiteral( "&%1  %2" ).arg( Number ).arg( Name ) : QStringLiteral( "    %1" ).arg( Name );
        if (RemotePanel::IsRemote(Dir.Path)) {
            const auto Key = Dir.Path.section('/', 2, 2);
            const bool Peer = RemotePanel::IsPeer(Dir.Path), Missing = RemotePanel::FavoriteMissing(Dir.Path, Profiles);
            const auto Display = RemotePanel::FavoriteLabel(Dir.Path, Profiles);
            const auto Icon = fm::style::glyphIcon(Peer ? fm::style::Glyph::Computer : fm::style::Glyph::Server, Colors[Missing ? Token::Fg3 : Token::Fg2]);
            const auto Id = QStringLiteral("hc.favorites.remote.%1").arg(Number);
            if (Missing) {
                auto* Repair = Menu->addMenu(Icon, Caption + '\t' + (Peer ? tr("등록되지 않은 PC") : tr("삭제된 연결")));
                Repair->menuAction()->setObjectName(Id);
                Repair->menuAction()->setProperty("fm.menuMuted", true);
                Repair->addAction(Peer ? tr("이 PC의 등록이 삭제되었습니다. 위치 메뉴의 ‘PC 추가’로 다시 등록하세요.")
                    : tr("연결이 삭제되었습니다. 다른 연결을 지정하세요."))->setEnabled(false);
                for (const auto& Value : Peer ? QJsonArray{} : Profiles["items"].toArray()) {
                    const auto Item = Value.toObject();
                    auto* Replace = Repair->addAction(Item["name"].toString().replace('&', "&&") + '\t' + Item["host"].toString());
                    Replace->setObjectName("hc.favorites.replace");
                    connect(Replace, &QAction::triggered, this, [this, Dir, Key, Item] {
                        auto Updated = Dir;
                        const auto Old = "sftp://" + Key + '/';
                        const auto New = "sftp://" + Item["id"].toString() + '/';
                        Updated.Path.replace(0, Old.size(), New);
                        if (Updated.Command.startsWith("cd " + Old, Qt::CaseInsensitive))
                            Updated.Command.replace(3, Old.size(), New);
                        SetItem(Updated);
                    });
                }
                Repair->addSeparator();
                connect(Repair->addAction(tr("항목 삭제")), &QAction::triggered, this, [this, Dir] { RemoveItem(Dir.Name); });
            } else {
                auto* Open = Menu->addAction(Icon, Caption + '\t' + Metrics.elidedText(Display, Qt::ElideMiddle, 220).replace('&', "&&"));
                Open->setObjectName(Id);
                Open->setToolTip(Display);
                Open->setProperty("fm.afterLabelIcon", RemotePanel::StatusIcon(Menu, RemotePanel::Sessions::Shared().Status(Key)));
                connect(Open, &QAction::triggered, this, FavoriteCommand(Menu, [Dir] {
                    TyStCommandMgr::GetInstance()->ProcessFavoriteDir(Dir.Command, Dir.Path);
                }));
            }
            continue;
        }
        const auto Label = Dir.Path.startsWith("git://") ? hc::ui::GitDisplay(Dir.Path) : QDir::toNativeSeparators(Dir.Path);
        const auto Tail = Metrics.elidedText( Label, Qt::ElideMiddle, 220 );
        const bool Network = Dir.Path.startsWith( QStringLiteral( "\\\\" ) ) || Dir.Path.startsWith( QStringLiteral( "//" ) );
        const auto Ac = Menu->addAction( fm::style::glyphIcon( Network ? fm::style::Glyph::Drive : fm::style::Glyph::Folder, Network ? Colors[ Token::KExe ] : Colors[ Token::Folder ] ),
            Tail.isEmpty() ? Caption : Caption + '\t' + Tail );
        Ac->setToolTip( Label );
        connect( Ac, &QAction::triggered, this, FavoriteCommand(Menu, [Dir]() {
            TyStCommandMgr::GetInstance()->ProcessFavoriteDir( Dir.Command, Dir.Path );
        }) );
    }

    if( drivesOn_ == DRIVES_ON_BOTTOM )
        createDrives( Menu );

    if( shellPathsOn_ == DRIVES_ON_BOTTOM ) createShellPaths(Menu);
    if (connectionsOn_ == DRIVES_ON_BOTTOM) Connections();

    // 즐겨찾기 목록의 마지막 묶음. 설정과 무관하게 늘 보인다.
    createSystemTools( Menu );

    QAction* Ac = nullptr;

    Menu->addSeparator();

    Ac = Menu->addAction( fm::style::glyphIcon( fm::style::Glyph::PlusSmall, Colors[ Token::Fg2 ] ), QObject::tr( "현재 폴더 추가(&+)" ) );
    connect( Ac, &QAction::triggered, this, FavoriteCommand(Menu, [this] { emit NotifyAppendCurrentPath(); }), Qt::QueuedConnection );
    Ac = Menu->addAction( QObject::tr( "환경설정(&C)" ) );
    connect( Ac, &QAction::triggered, this, &CFavoriteDirMgr::OnConfigure );
}

void CFavoriteDirMgr::OnConfigure( bool checked )
{
    QFavoriteDirConfigure Configure;
    Configure.exec();
    Refresh();
}

bool CFavoriteDirMgr::doRefresh()
{
    const auto Favorites = hc::settings::AppSettings().Read(hc::settings::Section::Favorites).toObject();
    const auto Position = Favorites["drivesOn"].toString(hc::defaults::DefaultValue("favorites/drivesOn").toString());
    drivesOn_ = Position == "top" ? DRIVES_ON_TOP : Position == "bottom" ? DRIVES_ON_BOTTOM : static_cast<TyEnDrivesOn>(0);
    const auto ConnectionPosition = Favorites["connectionsOn"].toString();
    connectionsOn_ = ConnectionPosition == "top" ? DRIVES_ON_TOP : ConnectionPosition == "none" ? DRIVES_ON_NONE : DRIVES_ON_BOTTOM;
    const auto ShellPosition = Favorites["shellPathsOn"].toString();
    shellPathsOn_ = ShellPosition == "top" ? DRIVES_ON_TOP : ShellPosition == "bottom" ? DRIVES_ON_BOTTOM : DRIVES_ON_NONE;
    shellPaths_.clear();
    for (const auto& Value : Favorites["shellPaths"].toArray()) {
        const auto Id = Value.toString();
        for (const auto& Choice : ShellPathChoices())
            if (Choice.Id == Id && !shellPaths_.contains(Id)) shellPaths_.append(Id);
    }
    vecItems_.clear();
    for (const auto& Value : Favorites["items"].toArray()) {
        const auto Record = Value.toObject();
        if (!Record["name"].isString() || !Record["command"].isString()) continue;
        TyFavoriteDir Item; Item.Name = Record["name"].toString(); Item.Command = Record["command"].toString(); Item.Path = Record["path"].toString();
        vecItems_.append(Item);
    }
    return true;
}

bool CFavoriteDirMgr::doSaveSettings()
{
    QJsonArray Items;
    for (const auto& Item : vecItems_) Items.append(QJsonObject{{"name",Item.Name},{"command",Item.Command},{"path",Item.Path}});
    return hc::settings::AppSettings().Put(hc::settings::Section::Favorites, QJsonObject{{"items",Items},
        {"connectionsOn", connectionsOn_ == DRIVES_ON_TOP ? "top" : connectionsOn_ == DRIVES_ON_BOTTOM ? "bottom" : "none"},
        {"shellPathsOn", shellPathsOn_ == DRIVES_ON_TOP ? "top" : shellPathsOn_ == DRIVES_ON_BOTTOM ? "bottom" : "none"},
        {"shellPaths", QJsonArray::fromStringList(shellPaths_)},
        {"drivesOn",drivesOn_ == DRIVES_ON_TOP ? "top" : drivesOn_ == DRIVES_ON_BOTTOM ? "bottom" : "none"}});
}

void CFavoriteDirMgr::createDrives( QMenu* Menu )
{
    // TODO: 향후 VolumeListModel 을 통해 획득한다.
    WCHAR wszDrive[ 3 ] = L" :";
    WCHAR wszBuffer[ MAX_PATH ] = { 0, };
    WCHAR* wszC = wszBuffer;

    if( GetLogicalDriveStringsW( MAX_PATH, wszBuffer ) != 0 )
    {
        const auto Parent = Menu->addMenu( fm::style::glyphIcon( fm::style::Glyph::Drive, fm::style::ThemeManager::instance().colors()[ fm::style::Token::Fg2 ] ), tr( "드라이브" ) );

        do
        {
            *wszDrive = *wszC;

            // Free space only for fixed drives: a disconnected network or empty removable drive must not block the menu.
            QString Caption = QString( "[%1]" ).arg( QString::fromWCharArray( wszDrive ) );
            const WCHAR Root[ 4 ] = { wszDrive[ 0 ], L':', L'\\', 0 };
            if( GetDriveTypeW( Root ) == DRIVE_FIXED ) {
                const QStorageInfo Storage( QString::fromWCharArray( Root ) );
                if( Storage.isValid() && Storage.isReady() )
                    Caption += tr( "\t여유 %1" ).arg( QLocale().formattedDataSize( Storage.bytesAvailable(), 1, QLocale::DataSizeTraditionalFormat ) );
            }
            const auto Ac = Parent->addAction( fm::style::glyphIcon( fm::style::Glyph::Drive, fm::style::ThemeManager::instance().colors()[ fm::style::Token::Fg2 ] ), Caption );
            connect( Ac, &QAction::triggered, this, FavoriteCommand(Menu, [wszDrive]() {
                TyStCommandMgr::GetInstance()->NavigateDrive( QModelIndex(), QString::fromWCharArray( wszDrive ) );
            }) );

            while( *wszC++ );

        } while( *wszC );
    }
}

namespace {
struct ShellFolderEntry { const char* Id; const char* Name; const KNOWNFOLDERID* Folder; const char* ParsingName = nullptr; };
const ShellFolderEntry ShellFolders[] = {
    {"computer", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "내 PC"), nullptr, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"},
    {"recycleBin", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "휴지통"), nullptr, "::{645FF040-5081-101B-9F08-00AA002F954E}"},
    {"network", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "네트워크"), nullptr, "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}"},
    {"downloads", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "다운로드"), &FOLDERID_Downloads},
    {"documents", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "내 문서함"), &FOLDERID_Documents},
    {"desktop", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "바탕 화면"), &FOLDERID_Desktop},
    {"pictures", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "사진"), &FOLDERID_Pictures},
    {"music", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "음악"), &FOLDERID_Music},
    {"videos", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "동영상"), &FOLDERID_Videos},
    {"profile", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "사용자 폴더"), &FOLDERID_Profile},
    {"roamingAppData", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "앱 데이터 (로밍)"), &FOLDERID_RoamingAppData},
    {"localAppData", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "앱 데이터 (로컬)"), &FOLDERID_LocalAppData},
    {"public", QT_TRANSLATE_NOOP("CFavoriteDirMgr", "공용 폴더"), &FOLDERID_Public},
};
}

QVector<CFavoriteDirMgr::TyShellPath> CFavoriteDirMgr::ShellPathChoices()
{
    QVector<TyShellPath> Choices;
    for (const auto& Entry : ShellFolders) Choices.append({QString::fromLatin1(Entry.Id), tr(Entry.Name)});
    return Choices;
}

QString CFavoriteDirMgr::ResolveShellPath(const QString& Id)
{
    for (const auto& Entry : ShellFolders) {
        if (Id != QLatin1String(Entry.Id)) continue;
        if (Entry.ParsingName) return QString::fromLatin1(Entry.ParsingName);
        // Resolve the redirected current location on every activation; persist only the folder ID.
        return hc::shell::ResolveKnownFolderPath(QUuid(*Entry.Folder));
    }
    return {};
}

void CFavoriteDirMgr::createShellPaths(QMenu* Menu)
{
    if (shellPaths_.isEmpty()) return;
    auto* Parent = Menu->addMenu(tr("셸 경로"));
    Parent->setObjectName("hc.favorites.shellPathsMenu");
    for (const auto& Choice : ShellPathChoices()) {
        if (!shellPaths_.contains(Choice.Id)) continue;
        auto* Action = Parent->addAction(Choice.Name);
        Action->setData(Choice.Id);
        connect(Action, &QAction::triggered, this, FavoriteCommand(Menu, [Choice] {
            // 휴지통은 설정한 범위로 연다. 네트워크 위치처럼 드라이브를 정할 수 없으면 모든 드라이브를 보인다.
            if (Choice.Id == "recycleBin" && hc::settings::AppSettings().CommittedObject()["options"].toObject()["recycleFavorite"].toString(hc::defaults::DefaultValue("options/recycleFavorite").toString()) == "drive")
                if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Action("hc.recycle.open") && Bridge->Action("hc.recycle.open")->isEnabled()) {
                    Bridge->ExecuteCommand("hc.recycle.open"); return;
                }
            const auto Path = ResolveShellPath(Choice.Id);
            if (Path.isEmpty()) {
                hc::ui::MessageDialog::warning(nullptr, tr("셸 경로"), tr("%1 경로를 찾을 수 없습니다.").arg(Choice.Name));
                return;
            }
            TyStCommandMgr::GetInstance()->ProcessFavoriteDir(QStringLiteral("cd ") + Path, {});
        }));
    }
}

void CFavoriteDirMgr::createSystemTools( QMenu* Menu )
{
    auto* Parent = Menu->addMenu( tr( "시스템 도구(&S)" ) );
    Parent->setObjectName( "hc.favorites.systemToolsMenu" );
    // 즐겨찾기 폴더처럼 현재 탭을 그 보기로 바꾼다. 키 표시는 같은 명령의 현재 키를 따른다.
    const auto* Owner = FavoriteOwner(Menu);
    for( const auto& [Id, Label] : { std::pair{ QStringLiteral( "hc.navigate.systemProcesses" ), tr( "프로세스 관리(&P)" ) },
                                     std::pair{ QStringLiteral( "hc.navigate.systemServices" ), tr( "서비스 관리(&S)" ) },
                                     std::pair{ QStringLiteral( "hc.navigate.systemRegistry" ), tr( "레지스트리 편집기(&R)" ) },
                                     std::pair{ QStringLiteral( "hc.navigate.systemEnvironment" ), tr( "환경 변수(&E)" ) } } )
    {
        const auto* Command = Owner ? Owner->Action( Id ) : nullptr;
        const auto Key = Command ? Command->property( "hc.keyLabel" ).toString() : QString{};
        auto* Action = Parent->addAction( Key.isEmpty() ? Label : Label + '\t' + Key );
        Action->setObjectName( "hc.favorites." + Id );
        Action->setEnabled( !Command || Command->isEnabled() );
        connect( Action, &QAction::triggered, this, FavoriteCommand(Menu, [Id] {
            if( auto* Target = TyStCommandMgr::GetInstance()->Bridge() ) Target->ExecuteCommand( Id );
        }) );
    }
}
