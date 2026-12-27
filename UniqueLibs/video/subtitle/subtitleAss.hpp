#pragma once
#include "subtitleText.hpp"
#include <condition_variable>
#include <mutex>
#include <thread>

namespace hc::video::subtitle
{
    struct AssFrame
    {
        QList<quint64> active_;
        QSize size_;
        qint64 time_ = 0, end_ = 0;
        quint64 seek_ = 0;
        bool animated_ = false;
        bool Matches(const AssFrame &Other) const;
        bool CanHold(const AssFrame &Other) const;
    };

    struct AssScript
    {
        quint64 generation_ = 0;
        bool failOpen_ = false;
        QString source_;
        QList<Cue> embedded_;
        QSize size_;
        quint64 revision_ = 0;
        qint64 from_ = -MaxTimeMs, until_ = MaxTimeMs;
    };

    struct AssStats
    {
        int opens_ = 0, fallbacks_ = 0;
        qint64 openUs_ = 0, maxOpenUs_ = 0, maxFrameUs_ = 0;
    };

    class AssPainter
    {
      public:
        explicit AssPainter(const SubtitleStream &Stream);
        ~AssPainter();
        void Prepare(AssScript Script);
        std::optional<QList<SubtitleLayer>> Request(QList<AssFrame> Plan, bool Current, bool &Pending);
        AssStats Stats();

      private:
        struct Graph;
        struct Cached
        {
            AssFrame key_;
            QList<SubtitleLayer> layers_;
        };
        void prepare();
        void paint();
        QList<std::pair<QString, QByteArray>> fonts_;
        std::mutex mutex_;
        std::condition_variable wake_;
        bool stop_ = false, failed_ = false;
        quint64 generation_ = 0;
        std::optional<AssScript> script_;
        std::unique_ptr<Graph> replacement_;
        QList<AssFrame> plan_;
        QList<Cached> cache_;
        AssStats stats_;
        std::thread builder_, worker_;
    };

    bool Animated(const QString &Event);
    AssStats PainterStats(const ISubtitleRenderer &Renderer);
    void CleanAssDirectories(const QString &Root);
} // namespace hc::video::subtitle
