#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "comicName.hpp"
#include <QJsonObject>
#include <QString>

namespace hc::comic
{
    enum class OpenPlace { Popup, Below, Opposite };
    // The "comic" object of the general settings. A missing or wrong value keeps its default.
    struct ComicSettings
    {
        enum class VolumeElement { Volume, Number };
        enum class CountPolicy { Completed, Always, Never };
        enum class Direction { Smart, LeftToRight, RightToLeft, None };
        enum class Existing { FillEmpty, Overwrite, Skip };
        enum class RarPolicy { Ask, Convert, Sidecar };
        enum class Finder { Services, Ridi };
        enum class RidiMode { Pick, Direct };

        bool menu_ = true;
        OpenPlace single_ = OpenPlace::Popup, several_ = OpenPlace::Opposite;
        bool closeOnEnter_ = true;
        // Height of the place below the list.
        int bottomHeight_ = 380;
        Finder finder_ = Finder::Services;
        bool ridi_ = true;
        RidiMode ridiMode_ = RidiMode::Pick;
        // The warning before the first direct lookup was accepted.
        bool ridiNotice_ = false;
        int certain_ = 90;
        bool cover_ = false;
        VolumeElement volume_ = VolumeElement::Volume;
        CountPolicy count_ = CountPolicy::Completed;
        Direction direction_ = Direction::Smart;
        bool summary_ = false, pages_ = false, rating_ = false;
        QString language_ = QStringLiteral("ko");
        Existing existing_ = Existing::FillEmpty;
        RarPolicy rar_ = RarPolicy::Ask;
        bool keepTime_ = false;
        int keepDays_ = 30;
        NameRules names_;

        static ComicSettings From(const QJsonObject& Object);
        QJsonObject To() const;
        bool operator==(const ComicSettings&) const = default;

        // From and to the settings file of the program.
        static ComicSettings Load();
        void Save() const;
    };
    // Previous ComicInfo.xml files, in the settings folder of the program.
    QString HistoryFolder();
}
