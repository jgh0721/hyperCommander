#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

namespace hc::remote
{
    // 다른 PC의 파일을 복사할 때 클립보드에 위치만 담는 형식. 파일 내용은 HC 패널에 붙여 넣을 때 옮긴다.
    // 이 PC의 파일이 섞여 있으면 그 경로도 여기에만 담는다. 탐색기가 일부만 붙여 넣지 않게 하기 위해서다.
    inline const QString LocationMime = QStringLiteral("application/x-hypercommander-locations");

    inline QByteArray EncodeLocations(const QStringList& Locations)
    {
        return QJsonDocument(QJsonArray::fromStringList(Locations)).toJson(QJsonDocument::Compact);
    }

    inline QStringList DecodeLocations(const QByteArray& Bytes)
    {
        QStringList Locations;
        for (const auto& Item : QJsonDocument::fromJson(Bytes).array()) {
            if (!Item.isString()) return {};
            Locations << Item.toString();
        }
        return Locations;
    }
}
