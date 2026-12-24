#pragma once
#include <QString>
#include <QUrl>
#include <QList>

namespace hc::tag::online
{
    // The number names the key file of a service: add new ones at the end.
    enum class Service { MusicBrainz, AcoustID, CoverArt, Discogs, TMDB, TVDB, KMDb, Plex, LRCLIB, KMAS, YES24 };
    struct Policy {
        Service id_;
        QString name_, host_, terms_, purpose_;
        int interval_;
        bool credential_, built_;
    };
    const QList<Policy>& Policies();
    const Policy& Rules(Service Id);
    bool AllowedHost(Service Id,const QUrl& Url);
    bool AllowedImageHost(Service Id,const QUrl& Url);
    QByteArray ProductVersion();
    QByteArray Agent();
    QByteArray BuiltInAppKey(Service Id);
    inline bool RequiresAppKey(Service Id) { return Id==Service::AcoustID || Id==Service::TVDB; }
    QString Credit(Service Id);
    QString Status(Service Id,bool Available,bool Connected);
}
