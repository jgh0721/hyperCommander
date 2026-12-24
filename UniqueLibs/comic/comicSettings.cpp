#include "stdafx.h"
#include "comicSettings.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicSettings, "hc.comic.settings")

namespace hc::comic
{
    namespace
    {
        // Words instead of numbers: the file stays readable, and a new choice does not move the others.
        template <class Enum> struct Word { Enum value_; const char* name_; };
        constexpr Word<OpenPlace> Places[]{{OpenPlace::Popup, "popup"}, {OpenPlace::Below, "below"}, {OpenPlace::Opposite, "opposite"}};
        constexpr Word<ComicSettings::VolumeElement> Volumes[]{{ComicSettings::VolumeElement::Volume, "volume"}, {ComicSettings::VolumeElement::Number, "number"}};
        constexpr Word<ComicSettings::CountPolicy> Counts[]{{ComicSettings::CountPolicy::Completed, "completed"}, {ComicSettings::CountPolicy::Always, "always"},
            {ComicSettings::CountPolicy::Never, "never"}};
        constexpr Word<ComicSettings::Direction> Directions[]{{ComicSettings::Direction::Smart, "smart"}, {ComicSettings::Direction::LeftToRight, "leftToRight"},
            {ComicSettings::Direction::RightToLeft, "rightToLeft"}, {ComicSettings::Direction::None, "none"}};
        constexpr Word<ComicSettings::Existing> Policies[]{{ComicSettings::Existing::FillEmpty, "fillEmpty"}, {ComicSettings::Existing::Overwrite, "overwrite"},
            {ComicSettings::Existing::Skip, "skip"}};
        constexpr Word<ComicSettings::RarPolicy> Rars[]{{ComicSettings::RarPolicy::Ask, "ask"}, {ComicSettings::RarPolicy::Convert, "convert"},
            {ComicSettings::RarPolicy::Sidecar, "sidecar"}};
        constexpr Word<ComicSettings::Finder> Finders[]{{ComicSettings::Finder::Services, "services"}, {ComicSettings::Finder::Ridi, "ridi"}};
        constexpr Word<ComicSettings::RidiMode> Modes[]{{ComicSettings::RidiMode::Pick, "pick"}, {ComicSettings::RidiMode::Direct, "direct"}};

        template <class Enum, size_t N> void Read(const QJsonObject& Object, const char* Key, const Word<Enum> (&Words)[N], Enum& Out)
        {
            const auto Text = Object.value(QLatin1StringView(Key)).toString();
            for (const auto& Item : Words) if (Text == QLatin1StringView(Item.name_)) Out = Item.value_;
        }
        template <class Enum, size_t N> QString Name(const Word<Enum> (&Words)[N], Enum Value)
        {
            for (const auto& Item : Words) if (Item.value_ == Value) return QString::fromLatin1(Item.name_);
            return QString::fromLatin1(Words[0].name_);
        }
        void Read(const QJsonObject& Object, const char* Key, bool& Out) { Out = Object.value(QLatin1StringView(Key)).toBool(Out); }
        void Read(const QJsonObject& Object, const char* Key, int& Out, int Low, int High)
        {
            const auto Value = Object.value(QLatin1StringView(Key)).toInt(Out);
            if (Value >= Low && Value <= High) Out = Value;
        }
        void Read(const QJsonObject& Object, const char* Key, QStringList& Out)
        {
            for (const auto& Item : Object.value(QLatin1StringView(Key)).toArray())
                if (const auto Word = Item.toString().simplified(); !Word.isEmpty() && Word.size() <= 100 && Out.size() < 200 && !Out.contains(Word)) Out << Word;
        }
    }

    ComicSettings ComicSettings::From(const QJsonObject& Object)
    {
        ComicSettings Out;
        Read(Object, "menu", Out.menu_);
        Read(Object, "single", Places, Out.single_);
        Read(Object, "several", Places, Out.several_);
        // A popup holds one file.
        if (Out.several_ == OpenPlace::Popup) Out.several_ = OpenPlace::Opposite;
        Read(Object, "closeOnEnter", Out.closeOnEnter_);
        Read(Object, "bottomHeight", Out.bottomHeight_, 200, 2000);
        Read(Object, "finder", Finders, Out.finder_);
        Read(Object, "ridi", Out.ridi_);
        Read(Object, "ridiMode", Modes, Out.ridiMode_);
        Read(Object, "ridiNotice", Out.ridiNotice_);
        Read(Object, "certain", Out.certain_, 50, 100);
        Read(Object, "cover", Out.cover_);
        Read(Object, "volume", Volumes, Out.volume_);
        Read(Object, "count", Counts, Out.count_);
        Read(Object, "direction", Directions, Out.direction_);
        Read(Object, "summary", Out.summary_);
        Read(Object, "pages", Out.pages_);
        Read(Object, "rating", Out.rating_);
        if (const auto Language = Object.value("language"); Language.isString() && Language.toString().size() <= 16) Out.language_ = Language.toString().trimmed();
        Read(Object, "existing", Policies, Out.existing_);
        Read(Object, "rar", Rars, Out.rar_);
        Read(Object, "keepTime", Out.keepTime_);
        Read(Object, "keepDays", Out.keepDays_, 0, 3650);
        Read(Object, "dropWords", Out.names_.drop_);
        Read(Object, "skipFolders", Out.names_.folders_);
        return Out;
    }
    QJsonObject ComicSettings::To() const
    {
        return {{"menu", menu_}, {"single", Name(Places, single_)}, {"several", Name(Places, several_)}, {"closeOnEnter", closeOnEnter_}, {"bottomHeight", bottomHeight_},
            {"finder", Name(Finders, finder_)}, {"ridi", ridi_}, {"ridiMode", Name(Modes, ridiMode_)}, {"ridiNotice", ridiNotice_},
            {"certain", certain_}, {"cover", cover_}, {"volume", Name(Volumes, volume_)}, {"count", Name(Counts, count_)},
            {"direction", Name(Directions, direction_)}, {"summary", summary_}, {"pages", pages_}, {"rating", rating_}, {"language", language_},
            {"existing", Name(Policies, existing_)}, {"rar", Name(Rars, rar_)}, {"keepTime", keepTime_}, {"keepDays", keepDays_},
            {"dropWords", QJsonArray::fromStringList(names_.drop_)}, {"skipFolders", QJsonArray::fromStringList(names_.folders_)}};
    }
}
