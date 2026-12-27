#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>

namespace hc::tabs
{
// 설정 › 파일 패널 › 탭(general.tabs). 없는 값과 잘못된 값은 기본값을 쓴다.
struct Settings
{
    QString afterClose_, order_, lockedNavigate_, lockedClose_, doubleClick_, middleClick_, emptyDoubleClick_;
    bool    openExisting_ = false;
    bool    switcher_ = true;
    int     closedCount_ = 20;
};

inline Settings ReadSettings( const QJsonObject& General )
{
    const auto Base = hc::defaults::Tabs();
    const auto Saved = General.value( "tabs" ).toObject();
    const auto Object = Saved.value( "version" ).toInt( 1 ) == 1 ? Saved : Base;
    const auto Choices = hc::defaults::TabChoices();
    const auto Text = [&]( const char* Key ) {
        const auto Value = Object.value( Key ).toString();
        return Choices.value( Key ).contains( Value ) ? Value : Base.value( Key ).toString();
    };
    Settings Result;
    Result.afterClose_ = Text( "afterClose" );
    Result.order_ = Text( "order" );
    Result.lockedNavigate_ = Text( "lockedNavigate" );
    Result.lockedClose_ = Text( "lockedClose" );
    Result.doubleClick_ = Text( "doubleClick" );
    Result.middleClick_ = Text( "middleClick" );
    Result.emptyDoubleClick_ = Text( "emptyDoubleClick" );
    Result.openExisting_ = Object.value( "openExisting" ).toBool( Base.value( "openExisting" ).toBool() );
    Result.switcher_ = Object.value( "switcher" ).toBool( Base.value( "switcher" ).toBool() );
    Result.closedCount_ = qBound( 0, Object.value( "closedCount" ).toInt( Base.value( "closedCount" ).toInt() ), hc::defaults::MaxClosedTabs );
    return Result;
}

inline Settings CurrentSettings()
{
    return ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
}

// 다른 곳이 채우는 메뉴의 이름. 메뉴 파일의 "section" 값이다.
inline QStringList MenuSections() { return { "tabColor", "tabLock", "tabRecent", "tabGroups" }; }

// 메뉴 파일의 '탭' 메뉴를 새 기본 메뉴로 맞춘다. 고치지 않은 옛 기본 메뉴는 통째로 바꾸고, 고친 메뉴에는 빠진 항목만 더한다.
// 바뀐 것이 있으면 true.
inline bool UpgradeTabMenu( QJsonArray& Menus, const QByteArray& BuiltIn )
{
    const auto Named = []( const QJsonArray& Items, const QString& Id ) {
        for( qsizetype Index = 0; Index < Items.size(); ++Index ) if( Items.at( Index ).toObject().value( "id" ) == Id ) return Index;
        return qsizetype( -1 );
    };
    const auto Stock = QJsonDocument::fromJson( BuiltIn ).object().value( "menus" ).toArray();
    const auto From = Named( Stock, "tabs" ), To = Named( Menus, "tabs" );
    if( From < 0 || To < 0 ) return false;
    const auto Fresh = Stock.at( From ).toObject().value( "items" ).toArray();
    auto Menu = Menus.at( To ).toObject();
    auto Items = Menu.value( "items" ).toArray();
    const auto Old = []( const char* Id, const char* Command, const QString& Label ) {
        return QJsonObject{ { "id", Id }, { "command", Command }, { "label", Label } };
    };
    if( Items == QJsonArray{ Old( "newtab", "hc.tab.new", QStringLiteral( "새 탭" ) ), Old( "closetab", "hc.tab.close", QStringLiteral( "탭 닫기" ) ),
            Old( "prevtab", "hc.tab.previous", QStringLiteral( "이전 탭" ) ), Old( "nexttab", "hc.tab.next", QStringLiteral( "다음 탭" ) ) } )
    {
        Menu["items"] = Fresh;
        Menus[To] = Menu;
        return true;
    }
    // 고친 메뉴: 사용자가 둔 항목과 순서는 그대로 두고, 파일 어디에도 없는 항목만 끝에 더한다.
    QSet<QString> Used, Keys;
    const auto Letter = []( const QString& Label ) {
        const auto At = Label.indexOf( '&' );
        return At >= 0 && At + 1 < Label.size() && Label.at( At + 1 ) != '&' ? Label.mid( At + 1, 1 ).toCaseFolded() : QString{};
    };
    const auto Collect = [&]( auto&& Self, const QJsonArray& Nodes ) -> void {
        for( const auto& Value : Nodes )
        {
            const auto Node = Value.toObject();
            for( const auto* Key : { "id", "command", "section" } ) if( Node.contains( Key ) ) Used.insert( QString( Key ) + '=' + Node.value( Key ).toString() );
            Self( Self, Node.value( "items" ).toArray() );
        }
    };
    Collect( Collect, Menus );
    for( const auto& Item : Items ) Keys.insert( Letter( Item.toObject().value( "label" ).toString() ) );
    const auto Known = [&]( const QJsonObject& Node ) {
        for( const auto* Key : { "id", "command", "section" } ) if( Node.contains( Key ) && Used.contains( QString( Key ) + '=' + Node.value( Key ).toString() ) ) return true;
        return false;
    };
    QJsonArray Added;
    for( const auto& Value : Fresh )
    {
        auto Node = Value.toObject();
        if( Node.value( "type" ) == "separator" || Known( Node ) ) continue;
        if( Node.contains( "items" ) )
        {
            QJsonArray Children;
            for( const auto& Child : Node.value( "items" ).toArray() ) if( !Known( Child.toObject() ) ) Children.append( Child );
            while( !Children.isEmpty() && Children.last().toObject().value( "type" ) == "separator" ) Children.removeLast();
            if( Children.isEmpty() ) continue;
            Node["items"] = Children;
        }
        // 같은 메뉴 안에서 글자 키가 겹치면 메뉴 파일 전체를 못 쓴다. 겹치면 글자 키를 뺀다.
        if( const auto Key = Letter( Node.value( "label" ).toString() ); !Key.isEmpty() && Keys.contains( Key ) )
            Node["label"] = Node.value( "label" ).toString().remove( "(&" + Key.toUpper() + ")" );
        Added.append( Node );
    }
    if( Added.isEmpty() ) return false;
    if( !Items.isEmpty() ) Items.append( QJsonObject{ { "type", "separator" } } );
    for( const auto& Node : Added ) Items.append( Node );
    Menu["items"] = Items;
    Menus[To] = Menu;
    return true;
}

// 저장해 둔 사용자 메뉴에 새 '탭' 메뉴를 한 번만 넣는다. 사용자가 지운 뒤에는 다시 넣지 않는다.
inline void MigrateTabMenu( const QString& Path, const QByteArray& BuiltIn, hc::settings::Repository& Settings )
{
    const auto Marker = QStringLiteral( "tab-menu-1" );
    auto General = Settings.Read( hc::settings::Section::General ).toObject();
    auto Done = General.value( "menuMigrations" ).toArray();
    if( Done.contains( Marker ) ) return;
    // 첫 실행은 새 메뉴가 든 기본 파일을 그대로 복사한다.
    if( QFile File( Path ); File.exists() )
    {
        if( File.size() > 1024 * 1024 || !File.open( QIODevice::ReadOnly ) ) return;
        auto Root = QJsonDocument::fromJson( File.readAll() ).object();
        File.close();
        auto Menus = Root.value( "menus" ).toArray();
        if( Menus.isEmpty() ) return;
        if( UpgradeTabMenu( Menus, BuiltIn ) )
        {
            Root["menus"] = Menus;
            const auto Next = QJsonDocument( Root ).toJson();
            QSaveFile Save( Path );
            if( !Save.open( QIODevice::WriteOnly ) || Save.write( Next ) != Next.size() || !Save.commit() ) return;
        }
    }
    Done.append( Marker );
    General["menuMigrations"] = Done;
    Settings.Put( hc::settings::Section::General, General );
}
}
