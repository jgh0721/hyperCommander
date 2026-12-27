#include "stdafx.h"
#include "videoCommands.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/video/videoCommands.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <atomic>
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    QList<VideoCommand> VideoCommands()
    {
        QList<VideoCommand> Commands;
        for (const auto &C : ShortcutDefaults)
            Commands.append(
                {QLatin1String(C.id_), QCoreApplication::translate("VideoCommands", C.label_), QKeySequence(C.key_)});
        return Commands;
    }
    qint64 NextImageToken()
    {
        static std::atomic<qint64> Token{0};
        return ++Token;
    }
    QString VideoTime(qint64 Ms)
    {
        auto Sec = qMax<qint64>(0, Ms / 1000);
        auto Minutes =
            QString("%1:%2").arg(Sec / 60 % 60, Sec >= 3600 ? 2 : 1, 10, QChar('0')).arg(Sec % 60, 2, 10, QChar('0'));
        return Sec < 3600 ? Minutes : QString::number(Sec / 3600) + ":" + Minutes;
    }
    QString SceneFileName(const QString &Title, qint64 Ms)
    {
        auto T = VideoTime(Ms);
        if (T.count(':') == 1)
            T = "0:" + T.rightJustified(5, '0');
        return QFileInfo(Title).completeBaseName() + " " + T.replace(':', '-') + ".png";
    }
    int CurrentChapter(const MediaInfo &Info, qint64 Position)
    {
        int Index = -1;
        for (const auto &C : Info.chapters_)
        {
            if (C.startMs_ > Position)
                break;
            ++Index;
        }
        return Index;
    }
    QString RateText(double Rate)
    {
        return QString::number(Rate, 'f', qFuzzyCompare(qRound(Rate * 10) / 10., Rate) ? 1 : 2) + "×";
    }
    QString TrackLanguage(QString Code)
    {
        auto Lang = QLocale::codeToLanguage(Code.section('-', 0, 0).toLower());
        switch (Lang)
        {
        case QLocale::Korean:
            return QObject::tr("한국어");
        case QLocale::English:
            return QObject::tr("영어");
        case QLocale::Japanese:
            return QObject::tr("일본어");
        case QLocale::Chinese:
            return QObject::tr("중국어");
        default:
            return Code == "und" ? QString() : Code;
        }
    }
    QString TrackName(const SubtitleTrack &Track)
    {
        auto Name = Track.source_ == Source::Embedded ? Track.title_ : QFileInfo(Track.path_).fileName();
        if (Name.isEmpty())
            Name = TrackLanguage(Track.language_);
        return Name.isEmpty() ? QObject::tr("자막 %1").arg(Track.id_) : Name;
    }
    QString TrackName(const AudioTrack &Track)
    {
        auto Name = Track.title_.isEmpty() ? TrackLanguage(Track.language_) : Track.title_;
        return Name.isEmpty() ? QObject::tr("오디오 %1").arg(Track.id_) : Name;
    }
    QPair<QString, QString> VideoTrackLabels(const MediaInfo &M, const PlaybackSnapshot &S)
    {
        QString Sub = QObject::tr("끔"), Audio = QObject::tr("없음");
        for (const auto &T : M.subtitles_)
            if (T.id_ == S.subtitle_)
                Sub = TrackLanguage(T.language_).isEmpty() ? TrackName(T) : TrackLanguage(T.language_);
        for (const auto &T : M.audio_)
            if (T.id_ == S.audio_)
                Audio = TrackName(T) + (T.channels_.contains('.') ? " " + T.channels_ : QString());
        return {Audio, Sub};
    }
    QStringList VideoStatus(const MediaInfo &M, const PlaybackSnapshot &S)
    {
        const auto [Audio, Sub] = VideoTrackLabels(M, S);
        return {QString("%1 × %2 px").arg(M.size_.width()).arg(M.size_.height()),
                QString::number(M.fps_, 'g', 6) + " fps",
                M.codec_ + (M.bitDepth_ ? QString(" %1-bit").arg(M.bitDepth_) : QString()),
                S.hardware_ ? QObject::tr("하드웨어 디코딩") : QObject::tr("CPU 디코딩"),
                QObject::tr("오디오: %1").arg(Audio),
                QObject::tr("자막: %1").arg(Sub),
                RateText(S.rate_)};
    }
    SubtitleStyle VideoSubtitleStyle(const QJsonObject &J)
    {
        SubtitleStyle S;
        S.font_ = J["font"].toString("맑은 고딕");
        S.bold_ = J["bold"].toBool(true);
        S.size_ = qBound(50, J["size"].toInt(100), 200) * 56. / 100;
        S.bottom_ = qBound(0, J["bottom"].toInt(6), 40) * 1080. / 100;
        S.outline_ = qRound(qBound(0, J["outline"].toInt(2), 4) * 1.5);
        S.color_ = J["color"].toString("#FFFFFF");
        S.background_ = J["background"].toString("#00000000");
        S.encoding_ = J["encoding"].toString("auto");
        S.assNative_ = J["assNative"].toBool(true);
        return S;
    }
} // namespace hc::video
