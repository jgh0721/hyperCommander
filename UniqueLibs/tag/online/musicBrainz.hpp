#pragma once
#include "lookupClient.hpp"
#include "fingerprint.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"

namespace hc::tag::online
{
    struct Song {
        QString title_,artist_,id_;
        int disc_=1,number_=0,ms_=0;
    };
    struct Release {
        Service source_=Service::MusicBrainz;
        QString id_,title_,artist_,date_,country_,genre_,cover_,barcode_,catalog_;
        QList<Song> songs_;
        int count_=0,discs_=1,score_=0;
    };
    struct LocalSong {
        QString title_,artist_,album_,year_,barcode_,catalog_,recording_;
        int disc_=0,number_=0,ms_=0;
        int fingerprintScore_=0;
    };
    struct Match {
        int index_=-1,score_=0;
        QString reason_;
        bool lengthDiff_=false;
    };
    QList<Release> MusicBrainz(const QByteArray& Json);
    QList<Release> Discogs(const QByteArray& Json);
    QStringList Covers(const QByteArray& Json);
    QStringList RecordingIds(const QByteArray& Json);
    QList<Match> Align(Release& Album,const QList<LocalSong>& Local);
    FieldMap Adopt(const Release& Album,const Song& Song,const QSet<QString>& Keys);
    QByteArray Encoded(const QString& Text);
}
