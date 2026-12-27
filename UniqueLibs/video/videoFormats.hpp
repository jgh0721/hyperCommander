#pragma once

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리
#include "commonLibs/document/documentFormatSupport.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArrayView>
#include <QRegularExpression>
#include <QStringList>

namespace hc::video
{
    inline QStringList VideoExtensions(const QJsonObject& Video)
    {
        const auto Text = Video.value("extensions").toString(hc::defaults::VideoPlayer().value("extensions").toString());
        static const QRegularExpression Separator("[,;\\s]+"), Extension("^[a-z0-9][a-z0-9_-]{0,15}$");
        QStringList Result;
        for (auto Part : Text.toLower().split(Separator, Qt::SkipEmptyParts)) {
            if (Part.startsWith("*.")) Part.remove(0, 2);
            else if (Part.startsWith('.')) Part.remove(0, 1);
            if (Extension.match(Part).hasMatch() && !Result.contains(Part)) Result.append(Part);
        }
        return Result;
    }

    // ts/vob 후보는 파일 맨 앞 512바이트를 읽은 뒤에만 재생기로 보낸다.
    inline bool IsVideoDocument(const QString& Suffix, QByteArrayView Prefix, const QStringList& Extensions)
    {
        const auto Lower = Suffix.toLower();
        return Extensions.contains(Lower) && hc::document::VideoContentMatches(Lower.toStdString(),
            std::string_view(Prefix.data(), std::size_t(Prefix.size())));
    }
}
