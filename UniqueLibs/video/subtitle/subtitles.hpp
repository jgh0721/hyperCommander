#pragma once
#include "contract/subtitleRenderer.hpp"

namespace hc::video
{
    std::unique_ptr<ISubtitleRenderer> CreateSubtitleRenderer();
    int SelectInitialSubtitle(const QList<SubtitleTrack> &Tracks, const QString &Languages);
    QList<SubtitleTrack> DiscoverSubtitleFile(const QString &Path, int FirstId, const QString &Encoding = {});
    QString SubtitleLanguageName(const QString &Language);

    // After Render, in its input time base. -1 = no known change. Feed/Flush/style/size changes invalidate it.
    // An asynchronous ASS request returns the current time until its pixels are ready.
    qint64 NextSubtitleChange(const ISubtitleRenderer &Renderer);
    QString SubtitleEncoding(const ISubtitleRenderer &Renderer);
} // namespace hc::video
