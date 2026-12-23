#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtGlobal>

namespace hc::document
{
    /// How the preview of a document follows its edits.
    enum class PreviewUpdate
    {
        Automatic,
        Manual,   ///< rendered only when the user asks
        Off,      ///< source only
    };

    /// Document sizes ( UTF-8 bytes ) the Markdown and reST previews share. Both parse the whole text for
    /// every update, so a larger document is rendered on request, and one beyond maximum_ not at all.
    struct PreviewLimits
    {
        qint64                          automatic_ = 8LL * 1024 * 1024;
        qint64                          maximum_ = 16LL * 1024 * 1024;

        [[nodiscard]] PreviewUpdate     UpdateOf( const qint64 Bytes ) const
        {
            return Bytes > maximum_ ? PreviewUpdate::Off : Bytes > automatic_ ? PreviewUpdate::Manual : PreviewUpdate::Automatic;
        }
        /// Tests lower the limits; the product never changes them.
        static PreviewLimits&           Current()
        {
            static PreviewLimits Instance;
            return Instance;
        }
    };
}
