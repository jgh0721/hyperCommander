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
#include <QStringList>

namespace hc::solo
{
// 설정 › 파일 패널 › 단독 모드(general.solo). 없는 값과 잘못된 값은 기본값을 쓴다.
struct Settings
{
    bool        tabDoubleClick_ = true;
    bool        rememberState_ = true;
    bool        wideColumns_ = true;
    bool        previewBeside_ = false;
    QStringList autoOpen_;
    bool        Opens( const QString& Target ) const { return autoOpen_.contains( Target ); }
};

inline Settings ReadSettings( const QJsonObject& General )
{
    const auto Base = hc::defaults::Solo();
    const auto Saved = General.value( "solo" ).toObject();
    const auto Object = Saved.value( "version" ).toInt( 1 ) == 1 ? Saved : Base;
    const auto Text = [&]( const char* Key, const QStringList& Allowed ) {
        const auto Value = Object.value( Key ).toString();
        return Allowed.contains( Value ) ? Value : Base.value( Key ).toString();
    };
    Settings Result;
    Result.tabDoubleClick_ = Object.value( "tabDoubleClick" ).toBool( Base.value( "tabDoubleClick" ).toBool() );
    Result.rememberState_ = Object.value( "rememberState" ).toBool( Base.value( "rememberState" ).toBool() );
    Result.wideColumns_ = Text( "columns", { "wide", "same" } ) == "wide";
    Result.previewBeside_ = Text( "quickPlacement", { "full", "beside" } ) == "beside";
    for( const auto& Value : Object.value( "autoOpen" ).toArray() )
        if( const auto Target = Value.toString(); hc::defaults::SoloAutoTargets().contains( Target ) && !Result.autoOpen_.contains( Target ) )
            Result.autoOpen_.append( Target );
    return Result;
}

inline Settings CurrentSettings()
{
    return ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
}

// 저장해 둔 사용자 메뉴의 '보기'에 새 항목을 한 번만 넣는다. 사용자가 지운 뒤에는 다시 넣지 않는다.
inline void MigrateViewMenu( const QString& Path, hc::settings::Repository& Settings )
{
    const auto Marker = QStringLiteral( "solo-mode-1" );
    auto General = Settings.Read( hc::settings::Section::General ).toObject();
    auto Done = General.value( "menuMigrations" ).toArray();
    if( Done.contains( Marker ) ) return;
    QFile File( Path );
    // 첫 실행은 새 메뉴가 든 기본 파일을 그대로 복사한다.
    if( File.exists() )
    {
        if( File.size() > 1024 * 1024 || !File.open( QIODevice::ReadOnly ) ) return;
        const auto Bytes = File.readAll();
        File.close();
        auto Root = QJsonDocument::fromJson( Bytes ).object();
        auto Menus = Root.value( "menus" ).toArray();
        if( Menus.isEmpty() ) return;
        bool Changed = false;
        for( qsizetype I = 0; I < Menus.size(); ++I )
        {
            auto Menu = Menus.at( I ).toObject();
            if( Menu.value( "id" ) != "show" || !Menu.value( "items" ).isArray() ) continue;
            auto Items = Menu.value( "items" ).toArray();
            const auto Entry = []( const char* Id, const char* Command, const QString& Label ) {
                return QJsonObject{ { "id", Id }, { "command", Command }, { "label", Label } };
            };
            if( !Bytes.contains( "hc.viewer.fullscreen" ) )
                for( qsizetype J = 0; J < Items.size(); ++J )
                    if( Items.at( J ).toObject().value( "command" ) == "hc.viewer.quick" )
                    {
                        Items.insert( J + 1, Entry( "fullquick", "hc.viewer.fullscreen", QStringLiteral( "미리 보기 전체 화면" ) ) );
                        Changed = true;
                        break;
                    }
            if( !Bytes.contains( "hc.panel.toggleSolo" ) )
            {
                Items.prepend( QJsonObject{ { "type", "separator" } } );
                if( !Bytes.contains( "hc.panel.swapPosition" ) )
                    Items.prepend( Entry( "swap", "hc.panel.swapPosition", QStringLiteral( "패널 좌우 위치 교환" ) ) );
                Items.prepend( Entry( "solo", "hc.panel.toggleSolo", QStringLiteral( "단독 모드" ) ) );
                Changed = true;
            }
            Menu["items"] = Items;
            Menus[I] = Menu;
            break;
        }
        if( Changed )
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
