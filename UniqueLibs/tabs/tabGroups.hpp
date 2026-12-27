#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtWorkspaceState.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace hc::tabs
{
inline constexpr int MaxGroups = 100, MaxGroupName = 200;

// 이름을 붙여 저장한 탭 묶음. 왼쪽과 오른쪽 자리를 함께 기억한다. 비밀번호는 탭 정보에 들어 있지 않다.
struct Group
{
    QString                              name_;
    QList<hc::workspace::TabState>       left_, right_;
    bool                                 replace_ = false; // 열 때 지금 탭을 닫는다( 잠긴 탭은 남긴다 )
    qsizetype                            Count() const { return left_.size() + right_.size(); }
};

inline QJsonObject EncodeGroup( const Group& Value )
{
    const auto Side = []( const QList<hc::workspace::TabState>& Tabs ) {
        QJsonArray Result;
        for( auto Tab : Tabs )
        {
            // 묶음은 여는 자리만 기억한다. 방문 기록과 고른 파일은 그날의 것이라 남기지 않는다.
            Tab.selection_.clear();
            Tab.history_.clear();
            Tab.historyConnections_ = {};
            Tab.historyIndex_ = -1;
            Result.append( hc::workspace::EncodeTab( Tab ) );
        }
        return Result;
    };
    return { { "name", Value.name_ }, { "open", Value.replace_ ? "replace" : "add" }, { "left", Side( Value.left_ ) }, { "right", Side( Value.right_ ) } };
}

inline QList<Group> ReadGroups( const QJsonObject& Section )
{
    QList<Group> Result;
    if( Section.value( "version" ).toInt( 1 ) != 1 ) return Result;
    for( const auto& Item : Section.value( "items" ).toArray() )
    {
        const auto Object = Item.toObject();
        Group Next{ Object.value( "name" ).toString().trimmed().left( MaxGroupName ), {}, {}, Object.value( "open" ) == "replace" };
        for( const auto* Name : { "left", "right" } )
            for( const auto& Value : Object.value( Name ).toArray() )
                if( auto Tab = hc::workspace::DecodeTab( Value.toObject() ); Tab && Next.left_.size() + Next.right_.size() < 128 )
                    ( QLatin1String( Name ) == QLatin1String( "left" ) ? Next.left_ : Next.right_ ).append( std::move( *Tab ) );
        if( !Next.name_.isEmpty() && Next.Count() > 0 && Result.size() < MaxGroups ) Result.append( std::move( Next ) );
    }
    return Result;
}

inline QList<Group> Groups()
{
    return ReadGroups( hc::settings::AppSettings().Read( hc::settings::Section::TabGroups ).toObject() );
}

inline bool SaveGroups( const QList<Group>& Values )
{
    auto& Settings = hc::settings::AppSettings();
    auto Section = Settings.Read( hc::settings::Section::TabGroups ).toObject();
    // 더 새로운 버전이 쓴 묶음은 고치지 않는다.
    if( Section.value( "version" ).toInt( 1 ) != 1 ) return false;
    QJsonArray Items;
    for( const auto& Value : Values ) Items.append( EncodeGroup( Value ) );
    Section["version"] = 1;
    Section["items"] = Items;
    return Settings.Put( hc::settings::Section::TabGroups, Section );
}
}
