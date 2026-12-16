#pragma once
#include "UniqueLibs/productDefaults.hpp"

namespace hc::meta
{
    inline bool TagsEnabled(const QJsonObject& Tags)
    {
        return Tags["version"].toInt() == 1 && Tags["enabled"].toBool();
    }

    // MergeDefaults fills absent keys and checks types before normalization.
    // A newer document belongs to its own reader, even when enabled is true.
    inline QJsonObject NormalizeTagSettings(QJsonObject Tags, QStringList& Issues)
    {
        if (Tags["version"].toInteger() > 1) return Tags;
        const auto Defaults = defaults::TagSettings();
        if (Tags["version"].toInt() != 1) {
            Issues.append("general.tags.version");
            return Defaults;
        }
        const auto Check = [&](const QString& Group, const QString& Key, auto Valid) {
            auto Object = Tags[Group].toObject();
            if (Valid(Object[Key].toInteger(-1))) return;
            Issues.append("general.tags." + Group + "." + Key);
            Object[Key] = Defaults[Group].toObject()[Key];
            Tags[Group] = Object;
        };
        Check("online","language",[](qint64 N){return N>=0 && N<=2;});
        Check("online","days",[](qint64 N){return N==0 || N==7 || N==30;});
        Check("edit","layout",[](qint64 N){return N==0 || N==1;});
        Check("edit","keepRecovery",[](qint64 N){return N==0 || N==1;});
        Check("edit","recoveryDays",[](qint64 N){return N==1 || N==7 || N==30;});
        Check("edit","separator",[](qint64 N){return N>=0 && N<=2;});
        Check("edit","id3",[](qint64 N){return N==0 || N==3 || N==4;});
        Check("edit","taken",[](qint64 N){return N==0 || N==1;});
        Check("edit","threshold",[](qint64 N){return N==1 || N==2 || N==4 || N==8;});
        Check("edit","policy",[](qint64 N){return N>=0 && N<=3;});
        for (const auto* Key : {"enter","leave"}) Check("quick",Key,[](qint64 N){return N==0 || N==1;});
        auto Quick=Tags["quick"].toObject();
        for (const auto* Key : {"audio","photo","video"}) {
            const auto Fields=Quick[Key].toArray();
            QSet<QString> Seen;
            bool Valid=!Fields.isEmpty() && Fields.size()<=24;
            for (const auto V : Fields) {
                const auto Id=V.toString();
                if (!Id.startsWith("tag.") || Id.size()>64 || Seen.contains(Id)) Valid=false;
                Seen.insert(Id);
            }
            if (Valid) continue;
            Issues.append(QString("general.tags.quick.")+Key);
            Quick[Key]=Defaults["quick"].toObject()[Key];
        }
        Tags["quick"]=Quick;
        Check("engine", "hosts", [](qint64 N) { return N >= 1 && N <= 4; });
        Check("cache", "maxBytes", [](qint64 N) { return N >= (64LL << 20) && N <= (16LL << 30); });
        for (const auto* Key : {"missingDays", "offlineVolumeDays"})
            Check("cache", Key, [](qint64 N) { return N == 0 || N == 7 || N == 30 || N == 90; });
        return Tags;
    }
}
