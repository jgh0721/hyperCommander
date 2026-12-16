#pragma once
#include "musicBrainz.hpp"
#include "workEstimate.hpp"

namespace hc::tag::online
{
    struct Work {
        Service source_=Service::TMDB;
        QString id_,title_,original_,year_,plot_,genre_,director_,cast_,country_,poster_,tmdb_,imdb_,show_,state_,certificate_,fanart_;
        int season_=0,episode_=0,minutes_=0;
        double rating_=0;
        bool tv_=false;
    };
    QList<Work> Works(Service Source,const QByteArray& Data);
    QString WatchState(const QByteArray& Data);
    QString SearchPath(Service Source,const Estimate& What,const QString& Language);
    QString DetailPath(const Work& Item,const Estimate& What,const QString& Language);
    FieldMap WorkFields(const Work& Item,const QSet<QString>& Fields);
    QByteArray Nfo(const Work& Item);
    QString NfoName(const Work& Item,const QString& Video);
    bool Export(const Work& Item,const QString& Video,bool Poster,const QByteArray& Bytes={},bool Fanart=false);
}
