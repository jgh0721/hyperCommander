#pragma once
#include "lookupClient.hpp"
#include <optional>

namespace hc::tag::online
{
    struct Track {
        QString title_,artist_,album_;
        qint64 milliseconds_=0;
    };

    struct Lyrics {
        QString title_,artist_,album_,plain_,synced_;
        bool instrumental_=false;
        std::optional<qint64> difference_;
        bool Matches() const { return difference_ && qAbs(*difference_)<=2000; }
    };

    using LyricsHandler=std::function<void(QList<Lyrics>,QString)>;
    void FindLyrics(LookupClient* Client,QObject* Owner,Track Song,bool Single,int Days,LyricsHandler Done);
}
