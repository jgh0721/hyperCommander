#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFont>
#include <QJsonObject>

namespace hc::search
{
    struct FontBinding {
        FontBinding(QJsonObject Fonts,const QJsonObject& Product);
        static QJsonObject Initial(const QJsonObject& Product);
        static QJsonObject Roles(int Pixels);
        QFont screen_, mono_, list_, header_, preview_, other_;
        QHash<QString,QString> missing_;
        QString Caption(const QString& Role,const QFont& Font) const;
        QString Warning(const QString& Role,const QFont& Font) const;
    };
}
