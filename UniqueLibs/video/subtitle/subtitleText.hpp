#pragma once
#include "subtitles.hpp"
#include <QTextLayout>
#include <functional>

namespace hc::video::subtitle
{
    // Scoped to the caller so fault injection cannot affect another renderer on a pool thread.
    namespace testing
    {
        inline thread_local std::function<void()> beforeEnumerate, beforeRead;
        inline thread_local bool failAssOpen = false;
    }

    constexpr int MaxBytes = 16 * 1024 * 1024;
    constexpr int MaxCues = 150000;
    constexpr int MaxLine = 8192;
    struct Cue
    {
        qint64 start_ = 0, end_ = 0, order_ = 0;
        quint64 id_ = 0;
        bool animated_ = false;
        QString text_, ass_;
        QByteArray dvd_;
        QList<QTextLayout::FormatRange> formats_;
        int x_ = 50, y_ = -1, width_ = 100;
        Qt::Alignment alignment_ = Qt::AlignHCenter;
        QList<SubtitleLayer> images_;
        QSize canvas_;
        bool untilNext_ = false;
        qint64 prefixEnd_ = 0;
    };
    struct Script
    {
        QString format_, encoding_, source_;
        QStringList classes_;
        QList<Cue> cues_;
    };

    // One outstanding read per handle. Guard outlives both the request and CloseHandle.
    class SidecarFile
    {
        Q_DISABLE_COPY_MOVE(SidecarFile)
      public:
        explicit SidecarFile(const QString &Path);
        ~SidecarFile();
        bool Cancelled() const { return guard_.Cancelled(); }
        qint64 Size() const { return size_; }
        QByteArray Chunk(qint64 Offset, int Count);

      private:
        SubtitleReads::Guard guard_;
        void *handle_ = nullptr;
        qint64 size_ = 0;
    };
    bool ReadOverlapped(void *File, qint64 Offset, QByteArray &Buffer, std::stop_token Stop);
    QString Language(QString Code);
    QByteArray Read(const QString &Path);
    Script Parse(const QByteArray &Bytes, const QString &Encoding, const QString &Selector, bool Inspect = false);
    Cue Plain(QString Text, bool Ass = false);
} // namespace hc::video::subtitle
