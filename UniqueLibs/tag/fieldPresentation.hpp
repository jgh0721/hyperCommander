#pragma once

/// 모듈
#include "tagGridModel.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>

namespace hc::tag
{
    inline QString FieldCaption(const QString& Key)
    {
        static const QHash<QString,const char*> Labels{
            {"name",QT_TRANSLATE_NOOP("TagFields","이름")},{"format",QT_TRANSLATE_NOOP("TagFields","형식")},{"title",QT_TRANSLATE_NOOP("TagFields","제목")},{"artist",QT_TRANSLATE_NOOP("TagFields","아티스트")},{"album",QT_TRANSLATE_NOOP("TagFields","앨범")},
            {"albumArtist",QT_TRANSLATE_NOOP("TagFields","앨범 아티스트")},{"track",QT_TRANSLATE_NOOP("TagFields","트랙")},{"trackTotal",QT_TRANSLATE_NOOP("TagFields","전체 트랙")},{"disc",QT_TRANSLATE_NOOP("TagFields","디스크")},
            {"discTotal",QT_TRANSLATE_NOOP("TagFields","전체 디스크")},{"year",QT_TRANSLATE_NOOP("TagFields","연도")},{"date",QT_TRANSLATE_NOOP("TagFields","날짜")},{"genre",QT_TRANSLATE_NOOP("TagFields","장르")},{"rating",QT_TRANSLATE_NOOP("TagFields","평점")},
            {"comment",QT_TRANSLATE_NOOP("TagFields","설명")},{"copyright",QT_TRANSLATE_NOOP("TagFields","저작권")},{"keywords",QT_TRANSLATE_NOOP("TagFields","키워드")},{"composer",QT_TRANSLATE_NOOP("TagFields","작곡가")},{"lyrics",QT_TRANSLATE_NOOP("TagFields","가사")},
            {"video.duration",QT_TRANSLATE_NOOP("TagFields","길이")},{"duration",QT_TRANSLATE_NOOP("TagFields","길이")},{"bpm",QT_TRANSLATE_NOOP("TagFields","BPM")},{"photo.taken",QT_TRANSLATE_NOOP("TagFields","촬영 일시")},{"photo.camera",QT_TRANSLATE_NOOP("TagFields","카메라")},
            {"photo.lens",QT_TRANSLATE_NOOP("TagFields","렌즈")},{"photo.iso",QT_TRANSLATE_NOOP("TagFields","ISO")},{"photo.gps",QT_TRANSLATE_NOOP("TagFields","GPS")},{"photo.exposure",QT_TRANSLATE_NOOP("TagFields","노출 시간")},
            {"photo.focal",QT_TRANSLATE_NOOP("TagFields","초점 거리")},{"photo.orientation",QT_TRANSLATE_NOOP("TagFields","방향")},{"video.show",QT_TRANSLATE_NOOP("TagFields","프로그램")},
            {"video.season",QT_TRANSLATE_NOOP("TagFields","시즌")},{"video.episode",QT_TRANSLATE_NOOP("TagFields","회차")},{"video.imdbId",QT_TRANSLATE_NOOP("TagFields","IMDb ID")},{"video.tmdbId",QT_TRANSLATE_NOOP("TagFields","TMDB ID")},
            {"mb.trackId",QT_TRANSLATE_NOOP("TagFields","MusicBrainz 트랙 ID")},{"mb.releaseId",QT_TRANSLATE_NOOP("TagFields","MusicBrainz 음반 ID")},
            {"replayGain.trackGain",QT_TRANSLATE_NOOP("TagFields","트랙 게인")},{"replayGain.albumGain",QT_TRANSLATE_NOOP("TagFields","앨범 게인")},
            {"replayGain.trackPeak",QT_TRANSLATE_NOOP("TagFields","트랙 피크")},{"replayGain.albumPeak",QT_TRANSLATE_NOOP("TagFields","앨범 피크")}
        };
        if (const auto Raw=ParseRawId(Key)) return Raw->scheme_+"."+RawName(*Raw);
        const auto Name=Key.startsWith("tag.") ? Key.mid(4) : Key;
        return Labels.contains(Name) ? QCoreApplication::translate("TagFields",Labels.value(Name)) : Name;
    }

    inline QStringList EditableFields(Kind Type,bool Extended)
    {
        QStringList Keys{"title","comment","keywords","rating","copyright"};
        if (Type==Kind::Audio) {
            Keys={"title","artist","album","albumArtist","track","disc","year","genre"};
            if (Extended) Keys+=QStringList{"trackTotal","discTotal","date","rating","composer","comment","copyright",
                "keywords","lyrics","bpm","mb.trackId","mb.releaseId","replayGain.trackGain","replayGain.albumGain",
                "replayGain.trackPeak","replayGain.albumPeak"};
        } else if (Type==Kind::Photo) {
            Keys={"title","artist","photo.taken","photo.gps","keywords","rating","copyright","comment"};
            if (Extended) Keys+=QStringList{"photo.camera","photo.lens","photo.iso","photo.exposure","photo.focal","photo.orientation"};
        } else if (Type==Kind::Video) {
            Keys={"title","video.show","video.season","video.episode","year","genre","rating","comment"};
            if (Extended) Keys+=QStringList{"keywords","copyright","video.tmdbId","video.imdbId"};
        }
        for (auto& Key : Keys) Key.prepend("tag.");
        return Keys;
    }
}
