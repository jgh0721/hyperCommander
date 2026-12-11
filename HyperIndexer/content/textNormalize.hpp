#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QString>
#include <QStringView>

namespace hc::index::content
{
    struct NormalizeOptions
    {
        bool collapseWhitespace_ = true;
        bool stripHtml_ = false;
    };

    QString NormalizeText(QStringView Text, NormalizeOptions Options = {});
}
