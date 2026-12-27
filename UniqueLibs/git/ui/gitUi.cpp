#include "stdafx.h"
#include "gitUi.hpp"

/// 모듈

/// UIs
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace
    {
        // 창이 시작할 때 한 번 넣고 UI 스레드에서만 부른다.
        std::function<QJsonObject()>& source()
        {
            static std::function<QJsonObject()> Value;
            return Value;
        }
    }

    void SetSettingsSource( std::function<QJsonObject()> Source )
    {
        source() = std::move( Source );
    }

    QJsonObject Settings()
    {
        // 이전 판의 설정에는 없는 키가 있으므로 기본값 위에 얹는다.
        auto Result = hc::defaults::Git();
        if( source() )
            for( const auto Stored = source()(); const auto& Key : Stored.keys() ) Result[ Key ] = Stored[ Key ];
        return Result;
    }

    static std::function<QKeySequence( const QString& )>& keySource()
    {
        static std::function<QKeySequence( const QString& )> Source;
        return Source;
    }

    void SetKeySource( std::function<QKeySequence( const QString& )> Source )
    {
        keySource() = std::move( Source );
    }

    QKeySequence KeyFor( const QString& Command )
    {
        if( const auto& Source = keySource() ) return Source( Command );
        const QHash<QString, QKeyCombination> Keys{ { BuiltInCMD_View_RereadSource.Name, BuiltInCMD_View_RereadSource.Default },
            { BuiltInCMD_Src_QuickView.Name, BuiltInCMD_Src_QuickView.Default }, { BuiltInCMD_OPs_Lister.Name, BuiltInCMD_OPs_Lister.Default },
            { BuiltInCMD_File_Compare.Name, BuiltInCMD_File_Compare.Default }, { BuiltInCMD_Git_OpenCommit.Name, BuiltInCMD_Git_OpenCommit.Default } };
        return Keys.contains( Command ) ? QKeySequence( Keys.value( Command ) ) : QKeySequence();
    }

    void SetDensity( const Density Value )
    {
        RowSignals::Shared().Set( Value );
    }
}
