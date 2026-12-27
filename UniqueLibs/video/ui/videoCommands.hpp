#pragma once
#include "contract/videoTypes.hpp"
#include <QKeySequence>
#include <QHash>

namespace hc::video
{
    struct VideoCommand
    {
        QString id_, title_;
        QKeySequence key_;
    };
    using VideoKeys = QHash<QString, QKeySequence>;
    QList<VideoCommand> VideoCommands();
    QString VideoTime(qint64 Ms);
    QString SceneFileName(const QString &Title, qint64 Ms);
    QPair<QString, QString> VideoTrackLabels(const MediaInfo &Info, const PlaybackSnapshot &Snapshot);
    QStringList VideoStatus(const MediaInfo &Info, const PlaybackSnapshot &Snapshot);
    QString TrackLanguage(QString Code);
    QString TrackName(const SubtitleTrack &Track);
    QString TrackName(const AudioTrack &Track);
    QString RateText(double Rate);
    int CurrentChapter(const MediaInfo &Info, qint64 Position);
    SubtitleStyle VideoSubtitleStyle(const QJsonObject &Subtitle);
    qint64 NextImageToken();
} // namespace hc::video
