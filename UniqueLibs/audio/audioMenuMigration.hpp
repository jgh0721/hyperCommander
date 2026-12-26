#pragma once

#include "UniqueLibs/settings/appSettings.hpp"

namespace hc::audio
{
    // 메뉴 파일에는 번역 전 원문이 있다. 사용자가 바꾸거나 다른 메뉴로 옮긴 이름은 보존한다.
    inline void MigrateAudioMenu( const QString& Path, settings::Repository& Settings )
    {
        const auto Marker = QStringLiteral( "audio-tools-label-1" );
        auto General = Settings.Read( settings::Section::General ).toObject();
        auto Done = General.value( "menuMigrations" ).toArray();
        if( Done.contains( Marker ) ) return;
        QFile File( Path );
        if( File.exists() )
        {
            if( File.size() > 1024 * 1024 || !File.open( QIODevice::ReadOnly ) ) return;
            auto Root = QJsonDocument::fromJson( File.readAll() ).object();
            File.close();
            auto Menus = Root.value( "menus" ).toArray();
            if( Menus.isEmpty() ) return;
            for( qsizetype I = 0; I < Menus.size(); ++I )
            {
                auto Menu = Menus.at( I ).toObject();
                if( Menu.value( "id" ) != "tools" ) continue;
                if( !Menu.value( "items" ).isArray() ) return;
                auto Items = Menu.value( "items" ).toArray();
                for( qsizetype J = 0; J < Items.size(); ++J )
                {
                    auto Item = Items.at( J ).toObject();
                    if( Item.value( "id" ) != "audio" || Item.value( "label" ) != QStringLiteral( "오디오 미리 듣기" ) ) continue;
                    Item["label"] = QStringLiteral( "오디오 도구" );
                    Items[J] = Item;
                    Menu["items"] = Items;
                    Menus[I] = Menu;
                    Root["menus"] = Menus;
                    const auto Bytes = QJsonDocument( Root ).toJson();
                    QSaveFile Save( Path );
                    if( !Save.open( QIODevice::WriteOnly ) || Save.write( Bytes ) != Bytes.size() || !Save.commit() ) return;
                    break;
                }
                break;
            }
        }
        Done.append( Marker );
        General["menuMigrations"] = Done;
        Settings.Put( settings::Section::General, General );
    }
}
