#pragma once
#include <QString>
#include <QUrl>
#include <QList>

namespace hc::tag::online
{
    enum class Service { MusicBrainz, AcoustID, CoverArt, Discogs, TMDB, TVDB, KMDb, Plex, LRCLIB };
    struct Policy {
        Service id_;
        QString name_, host_, terms_, purpose_;
        int interval_;
        bool credential_, built_;
    };
    const QList<Policy>& Policies();
    const Policy& Rules(Service Id);
    bool AllowedHost(Service Id,const QUrl& Url);
    QByteArray ProductVersion();
    QByteArray Agent();
    QByteArray BuiltInAppKey(Service Id);
    inline bool RequiresAppKey(Service Id) { return Id==Service::AcoustID || Id==Service::TVDB; }
    QString Credit(Service Id);
    QString Status(Service Id,bool Available,bool Connected);
}
