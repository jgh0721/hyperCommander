#include "stdafx.h"
#include "subtitleAss.hpp"
/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
extern "C"
{
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>
#include <libavutil/opt.h>
}
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video::subtitle
{
    namespace
    {
        bool save(const QString &Path, const QByteArray &Bytes)
        {
            QFile File(Path);
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.flush();
        }

        const QByteArray Marker("HyperCommander subtitle renderer v1\n");

        QString assTime(qint64 Ms)
        {
            Ms = qMax<qint64>(0, Ms);
            return QString("%1:%2:%3.%4")
                .arg(Ms / 3600000)
                .arg(Ms / 60000 % 60, 2, 10, QChar('0'))
                .arg(Ms / 1000 % 60, 2, 10, QChar('0'))
                .arg(Ms / 10 % 100, 2, 10, QChar('0'));
        }

        QByteArray scriptBytes(const AssScript &Job)
        {
            if (Job.embedded_.isEmpty())
                return Job.source_.toUtf8();
            // Matroska read order is the original event order, even when the demuxer orders by timestamp.
            QList<const Cue *> Sorted;
            Sorted.reserve(Job.embedded_.size());
            for (const auto &C : Job.embedded_)
                if (C.start_ < Job.until_ && C.end_ > Job.from_)
                    Sorted.append(&C);
            std::stable_sort(Sorted.begin(), Sorted.end(), [](auto A, auto B) { return A->order_ < B->order_; });
            auto Data = Job.source_.toUtf8() + "\n";
            for (const auto *C : std::as_const(Sorted))
            {
                Data += ("Dialogue: " + C->ass_.section(',', 1, 1) + "," + assTime(C->start_) + "," + assTime(C->end_) +
                         "," + C->ass_.section(',', 2) + "\n")
                            .toUtf8();
            }
            return Data;
        }

        bool plain(const QFileInfo &Entry)
        {
            return !Entry.isSymLink() && !Entry.isJunction() && !Entry.isShortcut();
        }
    } // namespace

    void CleanAssDirectories(const QString &Root)
    {
        static const QRegularExpression Name(R"(^hc-ass-[A-Za-z0-9]{6}$)");
        static const QRegularExpression Face(R"(^font[1-9][0-9]?\.ttf$)");
        const auto Cutoff = QDateTime::currentDateTimeUtc().addDays(-1);
        const auto Entries =
            QDir(Root).entryInfoList({"hc-ass-*"}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        for (const auto &Entry : Entries)
        {
            if (!Name.match(Entry.fileName()).hasMatch() || !plain(Entry))
                continue;
            QDir Dir(Entry.absoluteFilePath());
            const auto Owner = Dir.filePath(".hc-owner");
            const QFileInfo Info(Owner);
            if (!Info.isFile() || !plain(Info) || !Info.lastModified().isValid() || Info.lastModified() >= Cutoff)
                continue;
            QFile File(Owner);
            if (!File.open(QIODevice::ReadOnly) || File.read(128) != Marker)
                continue;
            File.close();
            QLockFile Lock(Dir.filePath(".hc-active"));
            Lock.setStaleLockTime(0);
            if (!Lock.tryLock(0))
                continue;
            if (!File.open(QIODevice::ReadOnly) || File.read(128) != Marker)
                continue;
            File.close();
            // Do not recursively remove a directory discovered by name. Only unlink our known files.
            const auto Track = Dir.filePath("track.ass");
            if (QFileInfo::exists(Track) && (!plain(QFileInfo(Track)) || !QFile::remove(Track)))
                continue;
            QDir Fonts(Dir.filePath("fonts"));
            if (Fonts.exists())
            {
                if (!plain(QFileInfo(Fonts.path())))
                    continue;
                for (const auto &Font : Fonts.entryInfoList(QDir::Files | QDir::NoSymLinks))
                    if (plain(Font) && Face.match(Font.fileName()).hasMatch())
                        QFile::remove(Font.filePath());
                if (!Dir.rmdir("fonts"))
                    continue;
            }
            if (!File.remove())
                continue;
            Lock.unlock();
            QDir(Root).rmdir(Entry.fileName());
        }
    }

    bool Animated(const QString &Event)
    {
        static const QRegularExpression Effects(
            R"(\\(?:move|fad|fade|t|[kK](?:[fot])?)(?:\s*\(|\s*\d)|,(?:Banner|Scroll))");
        return Event.contains(Effects);
    }

    bool AssFrame::Matches(const AssFrame &Other) const
    {
        // Rounding from 60 Hz to integer milliseconds can differ by one at a frame boundary.
        return size_ == Other.size_ && active_ == Other.active_ && (!animated_ || qAbs(time_ - Other.time_) <= 1);
    }

    bool AssFrame::CanHold(const AssFrame &Other) const
    {
        // A cue may resume by itself after an overlapping event. A picture from before that
        // overlap (or a seek) is not an acceptable substitute for the new interval.
        return animated_ && Other.time_ < time_ && seek_ == Other.seek_ && end_ == Other.end_ && size_ == Other.size_ &&
               active_ == Other.active_;
    }

    struct AssPainter::Graph
    {
        quint64 revision_ = 0, generation_ = 0;
        qint64 from_ = 0, until_ = 0;
        AVFilterGraph *graph_ = nullptr;
        AVFrame *canvas_ = nullptr;
        AVFilterContext *input_ = nullptr, *output_ = nullptr;
        QSize size_;

        ~Graph()
        {
            av_frame_free(&canvas_);
            avfilter_graph_free(&graph_);
        }

        bool Open(const AssScript &Job, const QTemporaryDir &Temp, const QString &Fonts)
        {
            const auto Path = Temp.filePath("track.ass");
            if (!Temp.isValid() || !save(Path, scriptBytes(Job)))
                return false;
            graph_ = avfilter_graph_alloc();
            if (!graph_)
                return false;
            graph_->nb_threads = 1;
            const auto *Buffer = avfilter_get_by_name("buffer"), *Sink = avfilter_get_by_name("buffersink"),
                       *Ass = avfilter_get_by_name("ass");
            if (!Buffer || !Sink || !Ass)
                return false;
            const auto Config = QString("video_size=%1x%2:pix_fmt=rgba:time_base=1/1000:pixel_aspect=1/1")
                                    .arg(Job.size_.width())
                                    .arg(Job.size_.height())
                                    .toLatin1();
            if (avfilter_graph_create_filter(&input_, Buffer, "in", Config.constData(), nullptr, graph_) < 0 ||
                avfilter_graph_create_filter(&output_, Sink, "out", nullptr, nullptr, graph_) < 0)
                return false;
            auto *Filter = avfilter_graph_alloc_filter(graph_, Ass, "captions");
            // Set options directly: no filter-expression parser ever sees drive colons, quotes or commas.
            if (!Filter || av_opt_set(Filter, "filename", Path.toUtf8().constData(), AV_OPT_SEARCH_CHILDREN) < 0 ||
                av_opt_set_int(Filter, "alpha", 1, AV_OPT_SEARCH_CHILDREN) < 0 ||
                (!Fonts.isEmpty() &&
                 av_opt_set(Filter, "fontsdir", Fonts.toUtf8().constData(), AV_OPT_SEARCH_CHILDREN) < 0) ||
                avfilter_init_str(Filter, nullptr) < 0 || avfilter_link(input_, 0, Filter, 0) < 0 ||
                avfilter_link(Filter, 0, output_, 0) < 0 || avfilter_graph_config(graph_, nullptr) < 0)
                return false;
            size_ = Job.size_;
            revision_ = Job.revision_;
            generation_ = Job.generation_;
            from_ = Job.from_;
            until_ = Job.until_;
            return true;
        }

        std::optional<QList<SubtitleLayer>> Frame(qint64 Time)
        {
            // The sink returns an owned frame. Its visible pixels were copied on the
            // previous call, so reuse the storage instead of faulting in a new full canvas.
            if (!canvas_)
                canvas_ = av_frame_alloc();
            auto *Frame = canvas_;
            if (!Frame)
                return {};
            if (!av_frame_is_writable(Frame) || Frame->width != size_.width() || Frame->height != size_.height())
            {
                av_frame_unref(Frame);
                Frame->width = size_.width();
                Frame->height = size_.height();
                Frame->format = AV_PIX_FMT_RGBA;
                if (av_frame_get_buffer(Frame, 32) < 0)
                    return {};
            }
            Frame->pts = Time;
            memset(Frame->data[0], 0, size_t(Frame->linesize[0]) * Frame->height);
            if (av_buffersrc_add_frame(input_, Frame) < 0 || av_buffersink_get_frame(output_, Frame) < 0 ||
                Frame->format != AV_PIX_FMT_RGBA)
                return {};
            // Most scanlines have no ink. Compare entire rows before scanning individual alpha bytes.
            static constexpr char EmptyRow[16384 * 4]{};
            int X0 = Frame->width, Y0 = Frame->height, X1 = -1, Y1 = -1;
            int UpperEnd = -1, LowerStart = -1;
            for (int Y = 0; Y < Frame->height; ++Y)
            {
                const auto *Row = Frame->data[0] + Y * Frame->linesize[0];
                if (size_t(Frame->width) <= sizeof(EmptyRow) / 4 && !memcmp(Row, EmptyRow, size_t(Frame->width) * 4))
                    continue;
                int X = 0;
                while (X < Frame->width && !Row[X * 4 + 3])
                    ++X;
                if (X == Frame->width)
                    continue;
                // libass flattens signs and dialogue onto the same canvas. Preserve a clear
                // central band as a layer boundary while we are already scanning alpha.
                if (Y1 >= 0 && Y1 < Frame->height / 2 && Y >= Frame->height / 2 &&
                    Y - Y1 > Frame->height / 10)
                {
                    UpperEnd = Y1;
                    LowerStart = Y;
                }
                X0 = qMin(X0, X);
                Y0 = qMin(Y0, Y);
                Y1 = Y;
                X = Frame->width - 1;
                while (X > X1 && !Row[X * 4 + 3])
                    --X;
                X1 = qMax(X1, X);
            }
            if (X1 < 0)
                return QList<SubtitleLayer>{};
            // Blending on transparent black gives premultiplied RGB. Only reorder the channels for D3D.
            QImage View(Frame->data[0], Frame->width, Frame->height, Frame->linesize[0],
                        QImage::Format_RGBA8888_Premultiplied);
            QList<SubtitleLayer> Layers;
            auto Append = [&](int First, int Last) {
                auto Image = View.copy(X0, First, X1 - X0 + 1, Last - First + 1);
                Layers.append({{X0, First}, Image.convertToFormat(QImage::Format_ARGB32_Premultiplied)});
            };
            if (UpperEnd >= 0)
            {
                Append(Y0, UpperEnd);
                Y0 = LowerStart;
            }
            Append(Y0, Y1);
            return Layers;
        }
    };

    AssPainter::AssPainter(const SubtitleStream &Stream)
        : fonts_(Stream.fonts_), builder_([this] { prepare(); }), worker_([this] { paint(); })
    {
    }
    AssPainter::~AssPainter()
    {
        {
            std::lock_guard Lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        worker_.join();
        builder_.join();
    }

    AssStats AssPainter::Stats()
    {
        std::lock_guard Lock(mutex_);
        return stats_;
    }

    void AssPainter::Prepare(AssScript Script)
    {
        std::lock_guard Lock(mutex_);
        // A resize or a new time window can reuse the same cue IDs.
        Script.generation_ = ++generation_;
        Script.failOpen_ = testing::failAssOpen;
        failed_ = false;
        script_ = std::move(Script);
        wake_.notify_all();
    }

    std::optional<QList<SubtitleLayer>> AssPainter::Request(QList<AssFrame> Plan, bool Current, bool &Pending)
    {
        std::lock_guard Lock(mutex_);
        if (failed_)
        {
            Pending = false;
            return {};
        }
        plan_ = std::move(Plan);
        wake_.notify_all();
        Pending = Current;
        if (!Current)
            return {};
        const auto &Want = plan_.first();
        const Cached *Previous = nullptr;
        for (const auto &Entry : std::as_const(cache_))
        {
            if (Want.Matches(Entry.key_))
            {
                Pending = false;
                return Entry.layers_;
            }
            if (Want.CanHold(Entry.key_) && (!Previous || Entry.key_.time_ > Previous->key_.time_))
                Previous = &Entry;
        }
        if (Previous)
            return Previous->layers_;
        return {};
    }

    void AssPainter::prepare()
    {
        CleanAssDirectories(QDir::tempPath());
        std::unique_ptr<QTemporaryDir> Temp;
        std::unique_ptr<QLockFile> Lock;
        QString Fonts;
        const auto Initialize = [&] {
            if (Lock && Lock->isLocked())
                return true;
            Lock.reset();
            Temp = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/hc-ass-XXXXXX");
            if (!Temp->isValid())
                return false;
            Lock = std::make_unique<QLockFile>(Temp->filePath(".hc-active"));
            Lock->setStaleLockTime(0);
            if (!Lock->tryLock(0) || !save(Temp->filePath(".hc-owner"), Marker))
            {
                Lock.reset();
                return false;
            }
            if (!fonts_.isEmpty() && QDir(Temp->path()).mkdir("fonts"))
            {
                Fonts = Temp->filePath("fonts");
                int Id = 0;
                qint64 Bytes = 0;
                for (const auto &Font : std::as_const(fonts_))
                {
                    const auto &Data = Font.second;
                    if (Data.isEmpty() || Data.size() > 64 * 1024 * 1024 - Bytes || Id >= 64)
                        continue;
                    Bytes += Data.size();
                    save(Fonts + QString("/font%1.ttf").arg(++Id), Data);
                }
            }
            return true;
        };
        for (;;)
        {
            std::unique_lock Guard(mutex_);
            wake_.wait(Guard, [&] { return stop_ || script_.has_value(); });
            if (stop_)
                return;
            auto Job = std::move(*script_);
            script_.reset();
            Guard.unlock();
            auto Next = std::make_unique<Graph>();
            const bool Ready = Initialize();
            QElapsedTimer Timer;
            Timer.start();
            if (!Ready || Job.failOpen_ || !Next->Open(Job, *Temp, Fonts))
            {
                Guard.lock();
                if (Job.generation_ == generation_)
                {
                    failed_ = true;
                    plan_.clear();
                }
                Guard.unlock();
                continue;
            }
            const auto Elapsed = Timer.nsecsElapsed() / 1000;
            Guard.lock();
            ++stats_.opens_;
            stats_.openUs_ += Elapsed;
            stats_.maxOpenUs_ = qMax(stats_.maxOpenUs_, Elapsed);
            replacement_.swap(Next);
            Guard.unlock();
            wake_.notify_all();
        }
    }

    void AssPainter::paint()
    {
        std::unique_ptr<Graph> Filter;
        std::unique_lock Guard(mutex_);
        while (!stop_)
        {
            if (replacement_)
            {
                auto Next = std::move(replacement_);
                Guard.unlock();
                Filter = std::move(Next);
                Guard.lock();
                continue;
            }
            const auto Missing = [&](const AssFrame &Key) {
                if (!Filter || Key.size_ != Filter->size_ || Key.active_.last() > Filter->revision_ ||
                    Key.time_ < Filter->from_ || Key.time_ >= Filter->until_)
                    return false;
                return std::none_of(cache_.cbegin(), cache_.cend(),
                                    [&](const Cached &C) { return Key.Matches(C.key_); });
            };
            const auto It = std::find_if(plan_.cbegin(), plan_.cend(), Missing);
            if (It == plan_.cend())
            {
                wake_.wait(Guard);
                continue;
            }
            const auto Key = *It;
            const auto Last = cache_.isEmpty() ? QList<SubtitleLayer>{} : cache_.constLast().layers_;
            Guard.unlock();
            QElapsedTimer Timer;
            Timer.start();
            auto Image = Filter->Frame(Key.time_);
            const auto Elapsed = Timer.nsecsElapsed() / 1000;
            if (Image && Image->size() == Last.size())
                for (qsizetype I = 0; I < Last.size(); ++I)
                    if (Image->at(I).pixels_ == Last[I].pixels_)
                        (*Image)[I].pixels_ = Last[I].pixels_;
            Guard.lock();
            stats_.maxFrameUs_ = qMax(stats_.maxFrameUs_, Elapsed);
            if (!Image)
            {
                if (Filter->generation_ == generation_)
                {
                    failed_ = true;
                    plan_.clear();
                }
                Guard.unlock();
                Filter.reset();
                Guard.lock();
                continue;
            }
            if (std::none_of(plan_.cbegin(), plan_.cend(),
                             [&](const auto &Frame) { return Frame.Matches(Key) || Frame.CanHold(Key); }))
                continue;
            cache_.append({Key, std::move(*Image)});
            // Keep enough for both directions and cap large full-screen animations.
            qint64 Bytes = 0;
            for (const auto &C : std::as_const(cache_))
                for (const auto &Layer : C.layers_)
                    Bytes += Layer.pixels_.sizeInBytes();
            while (cache_.size() > 16 || (cache_.size() > 1 && Bytes > 64 * 1024 * 1024))
            {
                // Drop historical frames first. If even the current plan exceeds the byte limit,
                // shrink its lookahead instead of continuously evicting and redrawing the first frame.
                auto Victim = std::find_if(cache_.cbegin(), cache_.cend(), [&](const Cached &Entry) {
                    return std::none_of(plan_.cbegin(), plan_.cend(),
                                        [&](const AssFrame &Wanted) { return Wanted.Matches(Entry.key_); });
                });
                if (Victim == cache_.cend())
                {
                    plan_.removeLast();
                    continue;
                }
                for (const auto &Layer : std::as_const(Victim->layers_))
                    Bytes -= Layer.pixels_.sizeInBytes();
                cache_.erase(Victim);
            }
        }
    }
} // namespace hc::video::subtitle
