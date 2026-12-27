#include "stdafx.h"
#include "engineTests.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "engine/videoEngine.hpp"
#include "engine/videoInput.hpp"
#include "engine/videoDisplay.hpp"
#include "engine/videoSound.hpp"
#include "subtitle/subtitles.hpp"
#include "subtitle/subtitleText.hpp"
#include <QtTest>
#include <psapi.h>
#include <tlhelp32.h>
extern "C"
{
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
}
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    namespace
    {
        struct Mux
        {
            AVFormatContext *format_ = nullptr;
            ~Mux()
            {
                if (format_)
                {
                    avio_closep(&format_->pb);
                    avformat_free_context(format_);
                }
            }
        };
        struct Fixture
        {
            const char *encoder_ = "ffv1";
            int tracks_ = 0;
            QSize size_{160, 90};
            int frames_ = 50;
            int fps_ = 25;
            bool vfr_ = false, rotate_ = false, offset_ = false, captions_ = false;
            int firstVideo_ = 0, lastVideo_ = INT_MAX, firstSound_ = 0, gapFrom_ = INT_MAX, gapTo_ = INT_MAX,
                stride_ = 1, gray_ = -1;
            QList<int> cues_;
            bool Write(const QString &Path) const
            {
                Mux Output;
                auto &F = Output.format_;
                auto Name = Path.toUtf8();
                if (avformat_alloc_output_context2(&F, nullptr, nullptr, Name.constData()) < 0)
                    return false;
                Decoder Enc;
                AVStream *V = nullptr;
                Frame Picture(av_frame_alloc());
                if (encoder_)
                {
                    auto Codec = avcodec_find_encoder_by_name(encoder_);
                    if (!Codec)
                        return false;
                    V = avformat_new_stream(F, nullptr);
                    Enc.reset(avcodec_alloc_context3(Codec));
                    Enc->width = size_.width();
                    Enc->height = size_.height();
                    Enc->framerate = {fps_, 1};
                    Enc->time_base = {1, fps_};
                    Enc->pix_fmt = Codec->id == AV_CODEC_ID_RAWVIDEO          ? AV_PIX_FMT_BGRA
                                   : Codec->id == AV_CODEC_ID_MJPEG           ? AV_PIX_FMT_YUVJ420P
                                   : QByteArrayView(encoder_).endsWith("_mf") ? AV_PIX_FMT_NV12
                                                                              : AV_PIX_FMT_YUV420P;
                    Enc->gop_size = fps_;
                    Enc->thread_count = 2;
                    Enc->max_b_frames = 0;
                    Enc->bit_rate = size_.width() > 1920 ? 30000000 : 6000000;
                    Enc->sample_aspect_ratio = rotate_ ? AVRational{4, 3} : AVRational{1, 1};
                    if (F->oformat->flags & AVFMT_GLOBALHEADER)
                        Enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                    if (avcodec_open2(Enc.get(), Codec, nullptr) < 0 ||
                        avcodec_parameters_from_context(V->codecpar, Enc.get()) < 0)
                        return false;
                    V->time_base = Enc->time_base;
                    V->avg_frame_rate = Enc->framerate;
                    V->sample_aspect_ratio = Enc->sample_aspect_ratio;
                    if (rotate_)
                    {
                        auto P = V->codecpar;
                        auto Matrix = av_packet_side_data_new(&P->coded_side_data, &P->nb_coded_side_data,
                                                              AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(int32_t), 0);
                        av_display_rotation_set(reinterpret_cast<int32_t *>(Matrix->data), 90);
                    }
                    Picture->format = Enc->pix_fmt;
                    Picture->width = Enc->width;
                    Picture->height = Enc->height;
                    if (av_frame_get_buffer(Picture.get(), 32) < 0)
                        return false;
                }
                for (int T = 0; T < tracks_; ++T)
                {
                    auto Track = avformat_new_stream(F, nullptr);
                    Track->time_base = {1, 48000};
                    Track->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
                    Track->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
                    Track->codecpar->sample_rate = 48000;
                    av_channel_layout_default(&Track->codecpar->ch_layout, 2);
                    Track->codecpar->bits_per_coded_sample = 16;
                    Track->codecpar->block_align = 4;
                    av_dict_set(&Track->metadata, "language", T ? "kor" : "eng", 0);
                }
                AVStream *Captions = nullptr;
                if (captions_)
                {
                    Captions = avformat_new_stream(F, nullptr);
                    Captions->time_base = {1, 1000};
                    Captions->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
                    Captions->codecpar->codec_id = Path.endsWith(".mp4") ? AV_CODEC_ID_MOV_TEXT : AV_CODEC_ID_SUBRIP;
                    Captions->disposition = AV_DISPOSITION_DEFAULT;
                    av_dict_set(&Captions->metadata, "language", "kor", 0);
                }
                if (avio_open(&F->pb, Name.constData(), AVIO_FLAG_WRITE) < 0 || avformat_write_header(F, nullptr) < 0)
                    return false;
                auto WriteVideo = [&](AVFrame *Frame)
                {
                    if (avcodec_send_frame(Enc.get(), Frame) < 0)
                        return false;
                    Packet P(av_packet_alloc());
                    for (;;)
                    {
                        int Code = avcodec_receive_packet(Enc.get(), P.get());
                        if (Code == AVERROR(EAGAIN) || Code == AVERROR_EOF)
                            return true;
                        if (Code < 0)
                            return false;
                        P->stream_index = V->index;
                        if (P->duration <= 0)
                            P->duration = 1;
                        av_packet_rescale_ts(P.get(), Enc->time_base, V->time_base);
                        if (av_interleaved_write_frame(F, P.get()) < 0)
                            return false;
                    }
                };
                for (int N = 0; N < frames_; ++N)
                {
                    if (Captions && (cues_.isEmpty() ? (N == 50 || N == 125 || N == 205) : cues_.contains(N)))
                    {
                        Packet P(av_packet_alloc());
                        QByteArray Text("Subtitle");
                        if (Path.endsWith(".mp4"))
                            Text.prepend(QByteArray::fromHex("0008"));
                        if (av_new_packet(P.get(), int(Text.size())) < 0)
                            return false;
                        memcpy(P->data, Text.constData(), Text.size());
                        P->stream_index = Captions->index;
                        P->pts = P->dts = N * 40;
                        P->duration = N == 1495 ? 2200 : N == 125 ? 2800 : 1000;
                        P->flags = AV_PKT_FLAG_KEY;
                        av_packet_rescale_ts(P.get(), {1, 1000}, Captions->time_base);
                        if (av_interleaved_write_frame(F, P.get()) < 0)
                            return false;
                    }
                    if (V && N >= firstVideo_ && N < lastVideo_ && N % stride_ == 0)
                    {
                        if (av_frame_make_writable(Picture.get()) < 0)
                            return false;
                        Picture->pts = N + (vfr_ ? N / 2 : 0) + (offset_ ? fps_ * 3 : 0);
                        for (int Row = 0; Row < Picture->height; ++Row)
                        {
                            auto Line = Picture->data[0] + Row * Picture->linesize[0];
                            if (gray_ >= 0)
                            {
                                memset(Line, gray_, Picture->linesize[0]);
                                continue;
                            }
                            memset(Line, 40 + (N % 160), Picture->width);
                            // Eight broad, independently decodable bars encode the frame number.
                            for (int Bit = 0; Bit < 8; ++Bit)
                                memset(Line + Bit * 16, (N >> Bit) & 1 ? 224 : 24, 16);
                        }
                        for (int Plane = 1; Plane <= 2 && Picture->data[Plane]; ++Plane)
                            memset(Picture->data[Plane], 128, Picture->linesize[Plane] * ((Picture->height + 1) / 2));
                        if (!WriteVideo(Picture.get()))
                            return false;
                    }
                    if (N < firstSound_ || (N >= gapFrom_ && N < gapTo_))
                        continue;
                    for (int T = 0; T < tracks_; ++T)
                    {
                        Packet P(av_packet_alloc());
                        int Count = 48000 / fps_;
                        if (av_new_packet(P.get(), Count * 4) < 0)
                            return false;
                        memset(P->data, N >= 150 && N < 155 ? 48 : 0, P->size);
                        P->stream_index = T + int(V != nullptr);
                        P->pts = P->dts = N * Count;
                        P->duration = Count;
                        av_packet_rescale_ts(P.get(), {1, 48000}, F->streams[P->stream_index]->time_base);
                        if (av_interleaved_write_frame(F, P.get()) < 0)
                            return false;
                    }
                }
                return (!V || WriteVideo(nullptr)) && av_write_trailer(F) >= 0;
            }
        };
        bool exclusive(const QString &Path)
        {
            HANDLE File = CreateFileW(Path.toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (File == INVALID_HANDLE_VALUE)
                return false;
            CloseHandle(File);
            return true;
        }
        int number(const QImage &Image)
        {
            if (Image.width() < 128)
                return -1;
            int Result = 0;
            for (int I = 0; I < 8; ++I)
                if (qRed(Image.pixel(I * 16 + 8, 20)) > 128)
                    Result |= 1 << I;
            return Result;
        }
        struct TestSub : ISubtitleRenderer
        {
            QList<SubtitleTrack> Discover(const QString &, int Id) override
            {
                return {{Id, "ko", "srt", "test", {}, false, true, false, Source::Sidecar}};
            }
            bool Open(const QString &, const SubtitleTrack &, QString &) override { return true; }
            bool OpenEmbedded(const QString &, const SubtitleTrack &, const SubtitleStream &, QString &) override
            {
                return true;
            }
            void Close() override {}
            void SetViewport(QSize, bool, double) override {}
            void SetStyle(const SubtitleStyle &, bool) override {}
            void Feed(const SubtitlePacket &) override {}
            void Flush() override {}
            QList<SubtitleLayer> Render(qint64 Ms) override
            {
                if (Ms < 0)
                    return {};
                QImage Layer(8, 8, QImage::Format_ARGB32_Premultiplied);
                Layer.fill(Qt::red);
                return {{{0, 0}, Layer}};
            }
        };
        struct PresentedLayers
        {
            std::mutex mutex_;
            QList<QRect> boxes_;
            QImage frame_;
            void Watch(EngineOptions &Options, bool ReadFrame = false)
            {
                auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
                P->readFrame_ = ReadFrame;
                P->presented_ = [this](QRect Area, const QList<SubtitleLayer> &Layers, const QImage &Pixels)
                {
                    std::lock_guard Lock(mutex_);
                    boxes_.clear();
                    for (const auto &Layer : Layers)
                        boxes_.append({Area.topLeft() + Layer.origin_, Layer.pixels_.size()});
                    frame_ = Pixels;
                };
            }
            QList<QRect> Bounds() { std::lock_guard Lock(mutex_); return boxes_; }
            QImage Image() { std::lock_guard Lock(mutex_); return frame_; }
        };
        struct SlowSub : TestSub
        {
            inline static QSemaphore entered_, resume_, returned_;
            inline static std::atomic_bool blockOpen_{false};
            void block()
            {
                entered_.release();
                resume_.tryAcquire(1, 10000);
                returned_.release();
            }
            QList<SubtitleTrack> Discover(const QString &Path, int Id) override
            {
                if (!blockOpen_)
                    block();
                return TestSub::Discover(Path, Id);
            }
            bool Open(const QString &, const SubtitleTrack &, QString &) override
            {
                if (blockOpen_)
                    block();
                return true;
            }
        };
        struct ReadingSub : TestSub
        {
            inline static QSemaphore opened_, resume_, closed_;
            inline static std::atomic_bool held_ = false;
            bool Open(const QString &Path, const SubtitleTrack &, QString &) override
            {
                SubtitleReads::Guard Read;
                if (Read.Cancelled())
                    return false;
                QFile File(Path + ".srt");
                if (!File.open(QIODevice::ReadOnly))
                    return false;
                held_ = true;
                opened_.release();
                while (!Read.Cancelled() && !resume_.tryAcquire(1, 5))
                {
                }
                QThread::msleep(50);
                File.close();
                held_ = false;
                closed_.release();
                return !Read.Cancelled();
            }
        };
        struct PendingSub : TestSub
        {
            inline static std::atomic_int completed_{0};
            QSize size_;
            int calls_ = 0;
            qint64 next_ = -1;
            void SetViewport(QSize Size, bool, double) override
            {
                if (Size != size_)
                {
                    size_ = Size;
                    calls_ = 0;
                }
            }
            QList<SubtitleLayer> Render(qint64 Time) override
            {
                if (++calls_ < 5)
                {
                    next_ = Time;
                    return {};
                }
                next_ = -1;
                if (calls_ == 5)
                    ++completed_;
                return TestSub::Render(Time);
            }
        };
        struct LeadSub : TestSub
        {
            inline static std::atomic<qint64> last_ = -1;
            inline static std::atomic_bool remote_ = false, sawEarlier_ = false, sawResume_ = false;
            bool OpenEmbedded(const QString &, const SubtitleTrack &, const SubtitleStream &Stream, QString &) override
            {
                remote_ = !Stream.local_;
                return true;
            }
            void Feed(const SubtitlePacket &P) override
            {
                last_ = P.startMs_;
                if (P.startMs_ == 9520)
                    sawEarlier_ = true;
                if (P.startMs_ == 59800)
                    sawResume_ = true;
            }
            QList<SubtitleTrack> Discover(const QString &, int) override { return {}; }
        };
        std::unique_ptr<IVideoSession> session(bool Warp = false, bool Subs = false)
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.warp_ = Warp;
            if (Subs)
            {
                Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<TestSub>(); };
                Options.select_ = [](const QList<SubtitleTrack> &Tracks, const QString &)
                { return Tracks.first().id_; };
            }
            return std::unique_ptr<IVideoSession>(CreateVideoSession(nullptr, Options));
        }
        QImage capture(IVideoSession *S, bool Subtitles = false)
        {
            QSignalSpy Spy(S, &IVideoSession::SceneReady);
            S->CaptureScene(Subtitles, 31);
            if (!Spy.wait(5000) || Spy.first()[0].toLongLong() != 31)
                return {};
            return Spy.first()[1].value<QImage>();
        }
        struct Resources
        {
            DWORD handles_ = 0, threads_ = 0;
            SIZE_T memory_ = 0;
            Resources()
            {
                GetProcessHandleCount(GetCurrentProcess(), &handles_);
                PROCESS_MEMORY_COUNTERS_EX Stats{};
                GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&Stats),
                                     sizeof(Stats));
                memory_ = Stats.PrivateUsage;
                auto Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                THREADENTRY32 T{sizeof(T)};
                if (Thread32First(Snapshot, &T))
                    do
                    {
                        if (T.th32OwnerProcessID == GetCurrentProcessId())
                            ++threads_;
                    } while (Thread32Next(Snapshot, &T));
                CloseHandle(Snapshot);
            }
        };
    } // namespace
    class EngineTests : public QObject
    {
        Q_OBJECT
        QTemporaryDir dir_;
        QString file_;
        OpenRequest request(QString Path = {}) const
        {
            OpenRequest R;
            R.path_ = Path.isEmpty() ? file_ : Path;
            R.hardware_ = false;
            return R;
        }
      private slots:
        void initTestCase()
        {
            if (qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
                qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "/Fonts");
            QVERIFY(dir_.isValid());
            QString Error;
            QVERIFY2(media::LoadRuntime(Error), qPrintable(Error));
            av_log_set_level(AV_LOG_ERROR);
            file_ = dir_.filePath("번호.mkv");
            Fixture F;
            F.tracks_ = 2;
            QVERIFY(F.Write(file_));
        }
        void formats_data()
        {
            QTest::addColumn<QString>("codec");
            QTest::addColumn<QString>("extension");
            QTest::newRow("mp4") << QString("mpeg4") << QString("mp4");
            QTest::newRow("mov") << QString("mpeg4") << QString("mov");
            QTest::newRow("avi") << QString("mjpeg") << QString("avi");
            QTest::newRow("mkv") << QString("ffv1") << QString("mkv");
            QTest::newRow("ts") << QString("mpeg2video") << QString("ts");
            QTest::newRow("webm") << QString("libvpx-vp9") << QString("webm");
        }
        void formats()
        {
            QFETCH(QString, codec);
            QFETCH(QString, extension);
            auto Path = dir_.filePath("container." + extension);
            auto Name = codec.toLatin1();
            Fixture F{Name.constData()};
            QVERIFY(F.Write(Path));
            auto S = session();
            auto R = request(Path);
            R.startMs_ = 200;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(S->Info().size_, F.size_);
            QVERIFY(!S->Info().container_.isEmpty());
            QVERIFY(S->Info().fps_ > 0);
            QVERIFY(qAbs(S->Info().durationMs_ - 2000) <= 100);
            QVERIFY(S->Info().audio_.isEmpty());
            MediaInfo Parsed;
            QVERIFY(FromJson(ToJson(S->Info()), Parsed));
            QCOMPARE(number(capture(S.get())), 5);
        }
        void seek()
        {
            auto S = session(true, true);
            QSignalSpy Notices(S.get(), &IVideoSession::Notified);
            S->SetViewport({400, 300});
            auto R = request();
            R.startMs_ = 200;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QVERIFY(S->CurrentSurface());
            QTRY_COMPARE(S->Snapshot().subtitle_, 512);
            QCOMPARE(S->Snapshot().positionMs_, 200);
            QCOMPARE(number(capture(S.get())), 5);
            QCOMPARE(S->Info().audio_.size(), 2);
            QVERIFY(std::ranges::any_of(Notices, [](auto &N)
                                        { return N.first().template value<Notice>().kind_ == NoticeKind::NoAudio; }));
            S->SeekTo(300, SeekMode::Fast);
            for (int I = 0; I < 50; ++I)
                S->SeekTo(I * 20);
            S->SeekTo(817);
            QTRY_COMPARE(S->Snapshot().positionMs_, 817);
            QCOMPARE(number(capture(S.get())), 20);
            S->StepFrame(-1);
            QTRY_COMPARE(S->Snapshot().positionMs_, 760);
            QCOMPARE(number(capture(S.get())), 19);
            S->StepFrame(1);
            QTRY_COMPARE(S->Snapshot().positionMs_, 800);
            QCOMPARE(number(capture(S.get())), 20);
            auto Other = S->Info().audio_.last().id_;
            S->SelectAudio(Other);
            QTRY_COMPARE(S->Snapshot().audio_, Other);
            QCOMPARE(S->Snapshot().positionMs_, 800);
            QCOMPARE(capture(S.get(), true).pixelColor(3, 3), QColor(Qt::red));
            QVERIFY(capture(S.get()).pixelColor(3, 3) != QColor(Qt::red));
            QSignalSpy Spy(S.get(), &IVideoSession::ThumbnailReady);
            S->RequestThumbnail(840, {80, 80}, 48);
            QVERIFY(Spy.wait(3000));
            QCOMPARE(Spy.first()[0].toInt(), 48);
            QCOMPARE(Spy.first()[2].value<QImage>().size(), QSize(80, 45));
            S->SetRotation(90);
            QCOMPARE(capture(S.get()).size(), QSize(90, 160));
            S->SetViewport({});
            S->Play();
            QTRY_VERIFY(S->Snapshot().positionMs_ > 900);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            auto Pos = S->Snapshot().positionMs_;
            QTest::qWait(200);
            QCOMPARE(S->Snapshot().positionMs_, Pos);
        }
        void slowSubtitles_data()
        {
            QTest::addColumn<bool>("open");
            QTest::newRow("discover") << false;
            QTest::newRow("open") << true;
        }
        void slowSubtitles()
        {
            QFETCH(bool, open);
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<SlowSub>(); };
            Options.select_ = SelectInitialSubtitle;
            SlowSub::blockOpen_ = open;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Guard = qScopeGuard([] { SlowSub::resume_.release(); });
            auto R = request();
            R.start_ = Start::Play;
            S->Open(R);
            QTRY_VERIFY(SlowSub::entered_.available());
            SlowSub::entered_.acquire();
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QTRY_VERIFY(S->Snapshot().positionMs_ >= 100);
            if (open)
                QCOMPARE(S->Info().subtitles_.size(), 1);
            else
                QVERIFY(S->Info().subtitles_.isEmpty());
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            QElapsedTimer Timer;
            Timer.start();
            S->ReleaseFile();
            QVERIFY(Released.wait(1900));
            S.reset();
            qInfo() << "blocked subtitle close ms" << Timer.elapsed();
            QVERIFY(Timer.elapsed() < 2000);
            Guard.dismiss();
            SlowSub::resume_.release();
            QVERIFY(SlowSub::returned_.tryAcquire(1, 2000));
        }
        void lateDiscovery()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<SlowSub>(); };
            Options.select_ = SelectInitialSubtitle;
            SlowSub::blockOpen_ = false;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Guard = qScopeGuard([] { SlowSub::resume_.release(); });
            S->Open(request());
            QTRY_VERIFY(SlowSub::entered_.available());
            SlowSub::entered_.acquire();
            S->SelectSubtitle(-1);
            S->SetVolume(93);
            QTRY_COMPARE(S->Snapshot().volume_, 93);
            Guard.dismiss();
            SlowSub::resume_.release();
            QVERIFY(SlowSub::returned_.tryAcquire(1, 2000));
            QTRY_COMPARE(S->Info().subtitles_.size(), 1);
            QTest::qWait(100);
            QCOMPARE(S->Snapshot().subtitle_, -1);
        }
        void deferredAss()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<PendingSub>(); };
            Options.select_ = SelectInitialSubtitle;
            Options.nextChange_ = [](const ISubtitleRenderer &R) { return static_cast<const PendingSub &>(R).next_; };
            PendingSub::completed_ = 0;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 180});
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().subtitle_, 512);
            QTRY_COMPARE(PendingSub::completed_.load(), 1);
            QCOMPARE(S->Snapshot().state_, State::Ready);
            S->Pause();
            S->SetViewport({400, 225});
            QTRY_COMPARE(PendingSub::completed_.load(), 2);
            QCOMPARE(S->Snapshot().state_, State::Paused);
            auto Image = capture(S.get(), true);
            QVERIFY(!Image.isNull());
            QCOMPARE(Image.pixelColor(3, 3), QColor(Qt::red));
            QTRY_COMPARE(PendingSub::completed_.load(), 4);
            QTest::qWait(80);
            QCOMPARE(PendingSub::completed_.load(), 4);
        }
        void assScene()
        {
            auto Path = dir_.filePath("title.ass");
            QFile Script(Path);
            QVERIFY(Script.open(QIODevice::WriteOnly));
            Script.write(R"([Script Info]
ScriptType: v4.00+
PlayResX: 320
PlayResY: 180

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,46,&H000000FF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,10,10,10,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:00.00,0:00:01.50,Default,,0,0,0,,Test
Dialogue: 0,0:00:00.00,0:00:01.50,Default,,0,0,0,,{\fs14\an2\pos(160,174)}Dialogue
)");
            Script.close();
            PresentedLayers Screen;
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            Screen.Watch(Options);
            Options.noDevice_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({640, 360});
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->AddSubtitleFile(Path);
            QTRY_VERIFY(S->Snapshot().subtitle_ >= 768);
            QVERIFY(!S->Snapshot().subtitleEncoding_.isEmpty());
            S->SetPlace(Place::Pip);
            QTRY_COMPARE(Screen.Bounds().size(), 2);
            const auto Normal = Screen.Bounds();
            S->SetOverlayControls(true);
            QTRY_COMPARE(Screen.Bounds().value(1).bottom() + 1, 360 - 44);
            QCOMPARE(Screen.Bounds().first(), Normal.first());
            QCOMPARE(Screen.Bounds().last().size(), Normal.last().size());
            auto Image = capture(S.get(), true);
            QVERIFY(!Image.isNull());
            int Red = 0;
            for (int Y = 0; Y < Image.height(); ++Y)
                for (int X = 0; X < Image.width(); ++X)
                {
                    auto P = Image.pixel(X, Y);
                    if (qRed(P) > qGreen(P) + 100)
                        ++Red;
                }
            QVERIFY(Red > 10);
        }
        void networkCaptions()
        {
            Fixture F;
            F.frames_ = 260;
            F.size_ = {384, 216};
            F.captions_ = true;
            auto Path = dir_.filePath("network.mkv");
            QVERIFY(F.Write(Path));
            auto R = request(Path);
            R.startMs_ = 0;
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            Options.noDevice_ = true;
            Options.networkInput_ = true;
            if (qEnvironmentVariableIsSet("HC_ENGINE_SMB_LOOPBACK"))
            {
                // Only the fixture we just wrote is read via SMB. Normal CI runs the
                // identical overlapped reader locally, without requiring a share.
                QVERIFY(Path.at(1) == ':');
                R.path_ = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
                R.temporary_ = true;
                Options.networkInput_ = false;
                qInfo() << "SMB loopback";
            }
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().subtitle_, 1);
            // This cue is outside the initial two-second packet window and starts
            // 1.5 seconds before the seek target. Use W3's actual embedded decoder.
            S->SeekTo(6500);
            QTRY_COMPARE(S->Snapshot().positionMs_, 6500);
            auto With = capture(S.get(), true);
            auto Without = capture(S.get(), false);
            QVERIFY(!With.isNull() && !Without.isNull());
            QVERIFY(With != Without);
            S->SeekTo(8000);
            QTRY_COMPARE(S->Snapshot().positionMs_, 8000);
            auto Gap = capture(S.get(), true);
            QVERIFY(!Gap.isNull());
            QCOMPARE(Gap, capture(S.get(), false));
            S.reset();
            LeadSub::last_ = -1;
            LeadSub::remote_ = false;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<LeadSub>(); };
            Options.nextChange_ = nullptr;
            S.reset(CreateVideoSession(nullptr, Options));
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().subtitle_, 1);
            QTRY_COMPARE(LeadSub::last_.load(), 2000);
            QVERIFY(LeadSub::remote_);
            QCOMPARE(S->Snapshot().positionMs_, 0);
            S->SeekTo(6200);
            QTRY_COMPARE(S->Snapshot().positionMs_, 6200);
            QTRY_COMPARE(LeadSub::last_.load(), 8200);
        }
        void displayNames()
        {
            QCOMPARE(CodecLabel(AV_CODEC_ID_H264), "H.264");
            QCOMPARE(CodecLabel(AV_CODEC_ID_HEVC), "HEVC");
            QCOMPARE(CodecLabel(AV_CODEC_ID_MPEG2VIDEO), "MPEG-2");
            QCOMPARE(CodecLabel(AV_CODEC_ID_MPEG4), "MPEG-4");
            QCOMPARE(CodecLabel(AV_CODEC_ID_VC1), "VC-1");
            QCOMPARE(CodecLabel(AV_CODEC_ID_PRORES), "ProRes");
            QCOMPARE(CodecLabel(AV_CODEC_ID_EAC3), "E-AC-3");
            QCOMPARE(CodecLabel(AV_CODEC_ID_AC3), "AC-3");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DTS), "DTS");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DTS, AV_PROFILE_DTS_ES), "DTS");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DTS, AV_PROFILE_DTS_HD_HRA), "DTS-HD");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DTS, AV_PROFILE_DTS_HD_MA), "DTS-HD");
            QCOMPARE(CodecLabel(AV_CODEC_ID_TRUEHD), "TrueHD");
            QCOMPARE(CodecLabel(AV_CODEC_ID_OPUS), "Opus");
            QCOMPARE(CodecLabel(AV_CODEC_ID_VORBIS), "Vorbis");
            QCOMPARE(CodecLabel(AV_CODEC_ID_PCM_F32LE), "PCM");
            QCOMPARE(CodecLabel(AV_CODEC_ID_WEBVTT), "VTT");
            QCOMPARE(CodecLabel(AV_CODEC_ID_HDMV_PGS_SUBTITLE), "PGS");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DVD_SUBTITLE), "VobSub");
            QCOMPARE(CodecLabel(AV_CODEC_ID_DVB_SUBTITLE), "DVB");
            QCOMPARE(CodecLabel(AV_CODEC_ID_MOV_TEXT), "TX3G");
            QCOMPARE(CodecLabel(AV_CODEC_ID_RAWVIDEO), "RAWVIDEO");

            auto Channels = [](uint64_t Mask)
            {
                AVChannelLayout Layout{};
                av_channel_layout_from_mask(&Layout, Mask);
                auto Name = ChannelLabel(Layout);
                av_channel_layout_uninit(&Layout);
                return Name;
            };
            QCOMPARE(Channels(AV_CH_LAYOUT_MONO), QObject::tr("모노"));
            QCOMPARE(Channels(AV_CH_LAYOUT_STEREO), QObject::tr("스테레오"));
            QCOMPARE(Channels(AV_CH_LAYOUT_5POINT1), "5.1");
            QCOMPARE(Channels(AV_CH_LAYOUT_5POINT1_BACK), "5.1");
            QCOMPARE(Channels(AV_CH_LAYOUT_7POINT1), "7.1");
            QCOMPARE(Channels(AV_CH_LAYOUT_7POINT1_WIDE), "7.1");
            QCOMPARE(Channels(AV_CH_LAYOUT_7POINT1_WIDE_BACK), "7.1");
            AVChannelLayout Unknown{};
            Unknown.nb_channels = 1;
            QCOMPARE(ChannelLabel(Unknown), QObject::tr("모노"));
            Unknown.nb_channels = 2;
            QCOMPARE(ChannelLabel(Unknown), QObject::tr("스테레오"));
            Unknown.nb_channels = 6;
            QCOMPARE(ChannelLabel(Unknown), QObject::tr("%1채널").arg(6));
        }
        void trackLabels()
        {
            Fixture F;
            F.captions_ = true;
            F.tracks_ = 1;
            auto Path = dir_.filePath("names.mkv");
            QVERIFY(F.Write(Path));
            auto S = session();
            S->Open(request(Path));
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            MediaInfo Info;
            QVERIFY(FromJson(ToJson(S->Info()), Info));
            QCOMPARE(Info.codec_, "FFV1");
            QCOMPARE(Info.audio_.size(), 1);
            QCOMPARE(Info.audio_.first().codec_, "PCM");
            QCOMPARE(Info.audio_.first().channels_, QObject::tr("스테레오"));
            QCOMPARE(Info.subtitles_.size(), 1);
            QCOMPARE(Info.subtitles_.first().format_, "SRT");
        }
        void cpuNotice()
        {
            auto S = session(true);
            QString Codec;
            QList<Notice> Seen;
            connect(S.get(), &IVideoSession::Notified, this, [&](const Notice &N)
            {
                if (N.kind_ == NoticeKind::Cpu)
                {
                    Codec = S->Info().codec_;
                    Seen.append(N);
                }
            });
            auto R = request();
            R.hardware_ = true;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(Seen.size(), 1);
            QVERIFY(Seen.first().detail_.isEmpty());
            QCOMPARE(Codec, "FFV1");

            Fixture F{"h264_mf"};
            F.size_ = {640, 360};
            F.frames_ = 12;
            R.path_ = dir_.filePath("device.mp4");
            QVERIFY(F.Write(R.path_));
            S->Open(R);
            QTRY_COMPARE(Seen.size(), 2);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(Codec, "H.264");
            QVERIFY(!Seen.last().detail_.isEmpty());
            QCOMPARE(Seen.last().detail_, S->Snapshot().cpuReason_);
        }
        void fallback()
        {
            auto S = session(true);
            auto R = request();
            R.hardware_ = true;
            QSignalSpy NoticeSpy(S.get(), &IVideoSession::Notified);
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QVERIFY(!S->Snapshot().hardware_);
            QVERIFY(!S->Snapshot().cpuReason_.isEmpty());
            QVERIFY(std::ranges::any_of(NoticeSpy, [](auto &Row)
                                        { return Row.first().template value<Notice>().kind_ == NoticeKind::Cpu; }));
            S->SetVolume(160);
            S->SetRate(1.5);
            S->SetMuted(true);
            S->SetEndAction(EndAction::Next);
            S->SetLoop(150, 500);
            R.startMs_ = 400;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().positionMs_, 400);
            QCOMPARE(S->Snapshot().volume_, 160);
            QCOMPARE(S->Snapshot().rate_, 1.5);
            QVERIFY(S->Snapshot().muted_);
            QCOMPARE(S->Snapshot().loopA_, -1);
            QCOMPARE(S->Snapshot().endAction_, EndAction::Next);
        }
        void bufferedSignals_data()
        {
            QTest::addColumn<bool>("pause");
            QTest::newRow("ready") << false;
            QTest::newRow("paused") << true;
        }
        void bufferedSignals()
        {
            QFETCH(bool, pause);
            Fixture F;
            F.frames_ = 130;
            const auto Path = dir_.filePath("buffered.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.networkInput_ = pause;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            QSemaphore Entered, Resume;
            P->beforeRead_ = [&, Next = 240LL](qint64 Frontier) mutable
            {
                if (Frontier < Next)
                    return;
                if (Next == 240)
                {
                    Entered.release();
                    Resume.tryAcquire(1, 3000);
                }
                Next += 280;
                QThread::msleep(12);
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Cleanup = qScopeGuard([&] { Resume.release(); });
            auto R = request(Path);
            R.startMs_ = 0;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QTRY_VERIFY(Entered.available());
            if (pause)
            {
                S->Pause();
                QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            }
            QSignalSpy Pos(S.get(), &IVideoSession::PositionChanged);
            QElapsedTimer Clock;
            Clock.start();
            Resume.release();
            // Local read-ahead stops at the budget, network mode reaches EOF.
            const qint64 Last = pause ? 5160 : 2160;
            QTRY_COMPARE_WITH_TIMEOUT(P->readMs_.load(), Last, 2000);
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().bufferedMs_, Last, 1000);
            auto Elapsed = Clock.elapsed();
            qInfo() << "buffered elapsed ticks" << Last << Elapsed << Pos.count();
            QVERIFY(!Pos.isEmpty());
            QCOMPARE(Pos.last().at(1).toLongLong(), Last);
            QCOMPARE(S->Snapshot().positionMs_, 0);
            QVERIFY(Pos.count() <= Elapsed / 100 + 2);
            auto Count = Pos.size();
            QTest::qWait(150);
            QCOMPARE(Pos.size(), Count);
        }
        void timing_data()
        {
            QTest::addColumn<double>("rate");
            for (double R : {.5, 1., 1.5, 2.})
                QTest::newRow(qPrintable(QString::number(R))) << R;
        }
        void timing()
        {
            QFETCH(double, rate);
            auto S = session();
            S->SetRate(rate);
            auto R = request();
            R.startMs_ = 0;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(S->Info().durationMs_, 2000);
            QCOMPARE(S->Snapshot().rate_, rate);
            QSignalSpy End(S.get(), &IVideoSession::Ended), Pos(S.get(), &IVideoSession::PositionChanged);
            QElapsedTimer Clock;
            Clock.start();
            S->Play();
            QVERIFY(End.wait(6000));
            auto Elapsed = Clock.elapsed();
            qInfo() << "rate" << rate << "elapsed" << Elapsed << "ticks" << Pos.count();
            QVERIFY(qAbs(Elapsed - 2000 / rate) < 300);
            QVERIFY(Pos.count() <= Elapsed / 100 + 2);
            QCOMPARE(S->Snapshot().state_, State::Ended);
            QCOMPARE(S->Snapshot().positionMs_, 2000);
        }
        void loop()
        {
            auto S = session();
            S->SetEndAction(EndAction::Repeat);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->SetLoop(300, 600);
            S->SeekTo(550);
            S->Play();
            QTRY_VERIFY(S->Snapshot().state_ == State::Playing && S->Snapshot().positionMs_ < 500 &&
                        S->Snapshot().positionMs_ >= 300);
            S->SetLoop();
            S->SeekTo(1850);
            QTRY_VERIFY(S->Snapshot().positionMs_ > 1800);
            QTRY_VERIFY(S->Snapshot().positionMs_ < 500);
            QCOMPARE(S->Snapshot().state_, State::Playing);
            S->SetEndAction(EndAction::Next);
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            S->SeekTo(1900);
            QVERIFY(End.wait(2000));
            QCOMPARE(End.count(), 1);
        }
        void geometry()
        {
            Fixture F{"mpeg4"};
            F.rotate_ = true;
            auto Name = dir_.filePath("rotate.mp4");
            QVERIFY(F.Write(Name));
            auto S = session();
            S->Open(request(Name));
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(S->Info().rotation_, 90);
            QVERIFY(qAbs(S->Info().aspect_ - 160. * 4 / 270) < .01);
            QCOMPARE(capture(S.get()).size(), QSize(90, 160));
            auto State = S->Snapshot();
            QCOMPARE(VideoArea({400, 400}, S->Info(), State).size(), QSize(169, 400));
            State.aspect_ = Aspect::Stretch;
            QCOMPARE(VideoArea({400, 300}, S->Info(), State).size(), QSize(400, 300));
            State.aspect_ = Aspect::Ratio4x3;
            State.fit_ = Fit::Original;
            QCOMPARE(VideoArea({400, 300}, S->Info(), State).size(), QSize(90, 120));
        }
        void variable()
        {
            Fixture F;
            F.size_ = {161, 91};
            F.vfr_ = true;
            F.offset_ = true;
            auto Path = dir_.filePath("variable.mkv");
            QVERIFY(F.Write(Path));
            auto S = session();
            auto R = request(Path);
            R.startMs_ = 430;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(S->Snapshot().positionMs_, 430);
            QVERIFY(qAbs(S->Info().durationMs_ - 2960) <= 40);
            QCOMPARE(S->Info().size_, F.size_);
            auto Frame = capture(S.get());
            QCOMPARE(Frame.size(), F.size_);
            QCOMPARE(number(Frame), 7);
            S->StepFrame(-1);
            QTRY_COMPARE(S->Snapshot().positionMs_, 360);
            QCOMPARE(number(capture(S.get())), 6);
            S->StepFrame(1);
            QTRY_COMPARE(S->Snapshot().positionMs_, 400);
        }
        void invalid_data()
        {
            QTest::addColumn<QString>("kind");
            for (auto K : {"empty", "truncated", "protected", "audio", "absent"})
                QTest::newRow(K) << QString(K);
        }
        void invalid()
        {
            QFETCH(QString, kind);
            QString Path = dir_.filePath(kind + ".mp4");
            auto Expected = FailureKind::Incomplete;
            if (kind == "audio")
            {
                Path = dir_.filePath("only.mkv");
                Fixture F{nullptr, 1};
                QVERIFY(F.Write(Path));
                Expected = FailureKind::Unsupported;
            }
            else if (kind == "absent")
                Expected = FailureKind::Unreadable;
            else
            {
                Fixture F{"mpeg4"};
                QVERIFY(F.Write(Path));
                QFile File(Path);
                QVERIFY(File.open(QIODevice::ReadWrite));
                if (kind == "empty")
                    QVERIFY(File.resize(0));
                if (kind == "truncated")
                    QVERIFY(File.resize(File.size() / 2));
                if (kind == "protected")
                {
                    auto Data = File.readAll();
                    auto Start = Data.indexOf("stsd");
                    QVERIFY(Start > 0);
                    QVERIFY(File.seek(Start + 16));
                    QCOMPARE(File.write("encv", 4), 4);
                    Expected = FailureKind::Protected;
                }
            }
            auto S = session();
            QSignalSpy Spy(S.get(), &IVideoSession::Failed);
            S->Open(request(Path));
            QVERIFY(Spy.wait(3000));
            QCOMPARE(Spy.first()[0].value<Failure>().kind_, Expected);
        }
        void reconnect()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            int Reads = 0;
            Options.disconnect_ = [&](qint64) { return ++Reads == 1; };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy Spy(S.get(), &IVideoSession::Notified);
            S->Open(request());
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Ready, 5000);
            QVERIFY(Spy.count() >= 2);
            auto First = Spy[0][0].value<Notice>(), Second = Spy[1][0].value<Notice>();
            QCOMPARE(First.kind_, NoticeKind::Network);
            QCOMPARE(First.attempt_, 1);
            QCOMPARE(First.total_, 3);
            QVERIFY(!Second.active_);
        }
        void fields()
        {
            FieldFilter Filter;
            std::deque<Picture> Output;
            for (int I = 0; I < 6; ++I)
            {
                Frame F(av_frame_alloc());
                F->width = 1920;
                F->height = 1080;
                F->format = AV_PIX_FMT_YUV420P;
                F->flags = AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
                QVERIFY(av_frame_get_buffer(F.get(), 32) >= 0);
                for (int J = 0; J < 3; ++J)
                    memset(F->data[J], J ? 128 : 64 + I, F->linesize[J] * (J ? 540 : 1080));
                QVERIFY(Filter.Push(F.get(), qRound64(I * 1001. / 30.), 33, Output));
                if (I == 0)
                    QVERIFY(Output.empty());
            }
            QVERIFY(Filter.Push(nullptr, 0, 0, Output));
            QCOMPARE(Output.size(), 12u);
            QList<qint64> Times;
            for (int I = 0; I < 12; ++I)
            {
                Times << Output[I].pts_;
                QVERIFY(qAbs(Output[I].pts_ - I * 1001. / 60.) < 1.1);
                QVERIFY(!(Output[I].frame_->flags & AV_FRAME_FLAG_INTERLACED));
            }
            qInfo() << "1080i fields" << Times;
        }
        void dolby()
        {
            AVCodecParameters P{};
            AVDOVIDecoderConfigurationRecord Config{};
            AVPacketSideData Data{};
            Data.type = AV_PKT_DATA_DOVI_CONF;
            Data.data = reinterpret_cast<uint8_t *>(&Config);
            Data.size = sizeof(Config);
            P.coded_side_data = &Data;
            P.nb_coded_side_data = 1;
            Config.dv_profile = 5;
            QVERIFY(!CompatibleBaseLayer(P));
            Config.dv_profile = 8;
            Config.dv_bl_signal_compatibility_id = 1;
            QVERIFY(CompatibleBaseLayer(P));
        }
        void reduced()
        {
            VideoDisplay Display;
            QVERIFY(Display.Init(true));
            Frame F(av_frame_alloc());
            F->width = 640;
            F->height = 360;
            F->format = AV_PIX_FMT_YUV420P10LE;
            F->colorspace = AVCOL_SPC_BT2020_NCL;
            F->color_range = AVCOL_RANGE_MPEG;
            QVERIFY(av_frame_get_buffer(F.get(), 32) >= 0);
            for (int I = 0; I < 3; ++I)
                for (int Y = 0; Y < (I ? 180 : 360); ++Y)
                {
                    auto Line = reinterpret_cast<uint16_t *>(F->data[I] + Y * F->linesize[I]);
                    for (int X = 0; X < (I ? 320 : 640); ++X)
                        Line[X] = I ? 512 : (X % 2 ? 940 : 64);
                }
            for (auto Transfer : {AVCOL_TRC_BT709, AVCOL_TRC_SMPTE2084, AVCOL_TRC_ARIB_STD_B67})
            {
                F->color_trc = Transfer;
                auto Image = Display.Capture(F.get(), {109, 61}, 0, {});
                QVERIFY(!Image.isNull());
                auto Middle = qRed(Image.pixel(55, 30));
                QVERIFY(Middle > 60 && Middle < 245);
                for (int X = 1; X < 108; ++X)
                    QVERIFY(qAbs(qRed(Image.pixel(X, 30)) - Middle) <= 2);
            }
        }
        void scaleCost()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_SCALE"))
                return;
            Frame F(av_frame_alloc()), Out(av_frame_alloc());
            F->width = Out->width = 3840;
            F->height = Out->height = 2160;
            F->format = AV_PIX_FMT_YUV420P10LE;
            Out->format = AV_PIX_FMT_BGRA;
            QVERIFY(av_frame_get_buffer(F.get(), 32) >= 0 && av_frame_get_buffer(Out.get(), 32) >= 0);
            for (int I = 0; I < 3; ++I)
                std::fill_n(reinterpret_cast<uint16_t *>(F->data[I]), F->linesize[I] * (I ? 540 : 1080), 512);
            auto Context = sws_getContext(3840, 2160, AV_PIX_FMT_YUV420P10LE, 3840, 2160, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                          nullptr, nullptr, nullptr);
            QVERIFY(Context);
            QElapsedTimer Timer;
            Timer.start();
            for (int I = 0; I < 21; ++I)
            {
                if (I == 1)
                    Timer.restart();
                QVERIFY(sws_scale(Context, F->data, F->linesize, 0, 2160, Out->data, Out->linesize) > 0);
            }
            qInfo() << "4K sws BGRA ms" << Timer.nsecsElapsed() / 20000000.;
            sws_freeContext(Context);
        }
        void color()
        {
            VideoDisplay D;
            QVERIFY(D.Init(true));
            Frame F(av_frame_alloc());
            F->width = 128;
            F->height = 72;
            F->format = AV_PIX_FMT_YUV420P;
            QVERIFY(av_frame_get_buffer(F.get(), 32) >= 0);
            F->colorspace = AVCOL_SPC_BT709;
            F->color_range = AVCOL_RANGE_MPEG;
            for (int I = 0; I < 3; ++I)
                memset(F->data[I], 128, F->linesize[I] * (I ? 36 : 72));
            auto Pixel = [&]
            {
                auto Image = D.Capture(F.get(), {128, 72}, 0, {});
                return Image.isNull() ? -1 : qRed(Image.pixel(64, 36));
            };
            auto Sdr = Pixel();
            QVERIFY(Sdr > 120 && Sdr < 140);
            F->colorspace = AVCOL_SPC_BT2020_NCL;
            F->color_trc = AVCOL_TRC_SMPTE2084;
            auto Pq = Pixel();
            QVERIFY(Pq > Sdr && Pq < 245);
            F->color_trc = AVCOL_TRC_ARIB_STD_B67;
            auto Hlg = Pixel();
            QVERIFY(Hlg > 0 && Hlg != Pq);
            F->color_trc = AVCOL_TRC_BT709;
            F->colorspace = AVCOL_SPC_SMPTE170M;
            F->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
            memset(F->data[0], 16, F->linesize[0] * 72);
            QVERIFY(Pixel() >= 0 && Pixel() < 4);
            F->color_range = AVCOL_RANGE_JPEG;
            QVERIFY(Pixel() > 10);
        }
        void share()
        {
            auto Path = dir_.filePath("share.mkv");
            QVERIFY(QFile::copy(file_, Path));
            auto S = session();
            S->Open(request(Path));
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QFile Writer(Path);
            QVERIFY(Writer.open(QIODevice::ReadWrite));
            Writer.close();
            QVERIFY(QFile::rename(Path, dir_.filePath("renamed.mkv")));
            S->ReleaseFile();
            QTRY_COMPARE(S->Snapshot().state_, State::Idle);
        }
        void cancel()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.disconnect_ = [](qint64) { return true; };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy Notices(S.get(), &IVideoSession::Notified), Closed(S.get(), &IVideoSession::FileReleased);
            S->Open(request());
            QVERIFY(Notices.wait(1500));
            QElapsedTimer Timer;
            Timer.start();
            S->ReleaseFile();
            QVERIFY(Closed.wait(2000));
            S.reset();
            qInfo() << "cancel ms" << Timer.elapsed();
            QVERIFY(Timer.elapsed() < 2000);
        }
        void rapid()
        {
            auto S = session();
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QTest::qWait(150);
            Resources Before;
            auto R = request();
            for (int I = 0; I < 200; ++I)
            {
                R.startMs_ = I * 5;
                S->Open(R);
                if (I % 10 == 0)
                    QTest::qWait(5);
            }
            QTRY_VERIFY(S->Snapshot().state_ == State::Ready && S->Snapshot().positionMs_ == 995);
            QTest::qWait(250);
            Resources After;
            qInfo() << "handles" << Before.handles_ << After.handles_ << "threads" << Before.threads_ << After.threads_
                    << "private KiB" << Before.memory_ / 1024 << After.memory_ / 1024;
            QVERIFY(After.handles_ <= Before.handles_ + 4);
            QVERIFY(After.threads_ <= Before.threads_ + 2);
            QVERIFY(After.memory_ <= Before.memory_ + 16 * 1024 * 1024);
            QSignalSpy Spy(S.get(), &IVideoSession::FileReleased);
            QElapsedTimer Time;
            Time.start();
            S->CaptureScene();
            S->Close();
            QVERIFY(Spy.wait(2000));
            S.reset();
            QVERIFY(Time.elapsed() < 2000);
        }
        void audioRate_data() { timing_data(); }
        void audioRate()
        {
            QFETCH(double, rate);
            VideoInput Input(std::make_shared<Cancellation>());
            QVERIFY(Input.Open(file_));
            VideoSound Sound;
            auto Track = Input.info_.audio_.first().id_;
            QVERIFY(Sound.OpenOffline(Input, Track, 1, 44100));
            Sound.Reset(0, rate, 0);
            QVERIFY(Sound.NeedsSamples());
            while (auto P = Input.Read())
                if (P->stream_index == Track)
                    QVERIFY(Sound.Feed(P.get()));
            QVERIFY(Sound.Feed(nullptr));
            QVERIFY(!Sound.NeedsSamples());
            qInfo() << "audio rate" << rate << "sample count" << Sound.QueuedSamples();
            QVERIFY(qAbs(Sound.QueuedSamples() - 88200 / rate) < 5000);
        }
        void corruptPackets()
        {
            VideoInput Input(std::make_shared<Cancellation>());
            QVERIFY(Input.Open(file_));
            VideoSound Sound;
            auto Track = Input.info_.audio_.first().id_;
            QVERIFY(Sound.OpenOffline(Input, Track, 2, 48000));
            Sound.Reset(0, 1., 0);
            VideoDecoder Video(Input);
            QVERIFY(Video.Start(nullptr));
            Video.Reset(0);
            int Count = 0, Audio = 0;
            while (auto P = Input.Read())
            {
                if (P->stream_index == Track)
                {
                    if (++Audio == 12)
                        av_shrink_packet(P.get(), 1);
                    QVERIFY(Sound.Feed(P.get()));
                }
                else if (P->stream_index == Input.video_)
                {
                    if (++Count == 12)
                        av_shrink_packet(P.get(), 1);
                    QVERIFY(Video.Push(P.get()));
                }
            }
            QVERIFY(Sound.Feed(nullptr));
            QVERIFY(Video.Push(nullptr));
            QVERIFY(Sound.QueuedSamples() > 90000);
            QVERIFY(Video.frames_.back().pts_ >= 1900);
        }
        void fullQueue()
        {
            Fixture F;
            F.frames_ = 100;
            F.firstVideo_ = 50;
            F.tracks_ = 1;
            auto Path = dir_.filePath("leading.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->queueLimit_ = 32768;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(Path);
            R.startMs_ = 0;
            QSignalSpy StateSpy(S.get(), &IVideoSession::SnapshotChanged);
            QElapsedTimer T;
            T.start();
            S->Open(R);
            while (T.elapsed() < 1500 && S->Snapshot().state_ != State::Ready && S->Snapshot().state_ != State::Failed)
                StateSpy.wait(50);
            qInfo() << "queue ready ms" << T.elapsed();
            QCOMPARE(S->Snapshot().state_, State::Ready);
        }
        void switchSurface()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->readPixel_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({640, 360});
            QList<int> Values;
            for (int I = 0; I < 3; ++I)
            {
                bool Hw = I != 1;
                Fixture F{Hw ? "h264_mf" : "rawvideo"};
                F.size_ = Hw ? QSize(1920, 1080) : QSize(1280, 720);
                F.frames_ = 12;
                F.gray_ = I == 0 ? 48 : I == 1 ? 115 : 208;
                auto Path = dir_.filePath(QString::number(I) + (Hw ? ".mp4" : ".avi"));
                QVERIFY(F.Write(Path));
                auto R = request(Path);
                R.hardware_ = Hw;
                R.startMs_ = 0;
                int Before = P->presents_;
                S->Open(R);
                QTRY_VERIFY(P->presents_ > Before && S->Snapshot().state_ == State::Ready);
                QCOMPARE(S->Snapshot().hardware_, Hw);
                Values.append(P->pixel_.load());
            }
            qInfo() << "present pixels" << Values << "processor" << P->vp_.load();
            QVERIFY(P->vp_ >= 2);
            QVERIFY(Values[0] >= 0 && Values[0] < 70 && Values[1] > 90 && Values[1] < 150 && Values[2] > 180);
        }
        void windowSource_data()
        {
            QTest::addColumn<QString>("mode");
            for (auto Mode : {"rename", "replace", "open", "seek", "read", "eof"})
                QTest::newRow(Mode) << QString::fromLatin1(Mode);
            if (qEnvironmentVariableIsSet("HC_ENGINE_SMB_LOOPBACK"))
                QTest::newRow("smb") << QString("smb");
        }
        void windowSource()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            QFETCH(QString, mode);
            Fixture F;
            F.tracks_ = 1;
            F.frames_ = mode == "smb" ? 270 : 200;
            auto Path = dir_.filePath(mode + ".mkv");
            QVERIFY(F.Write(Path));
            auto R = request(Path);
            if (mode == "smb")
                R.path_ = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
            const bool Fail = mode == "open" || mode == "seek" || mode == "read";
            const int Delay = mode == "smb" ? 3000 : -3000;
            const int Target = 6000 + Delay;
            R.startMs_ = Fail ? 4000 : Target - 700;
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->failWindow_ = [mode, Count = 0](WindowStep Step) mutable
            {
                if (Step == WindowStep::Open)
                    return mode == "open";
                if (Step == WindowStep::Seek)
                    return mode == "seek";
                return mode == "read" && ++Count == 9;
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({640, 360});
            S->SetMuted(true);
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QVERIFY(S->Snapshot().muted_);
            if (mode == "rename" || mode == "replace" || mode == "smb")
            {
                QVERIFY(MoveFileW(Path.toStdWString().c_str(), (Path + ".moved").toStdWString().c_str()));
                if (mode != "rename")
                {
                    F.gapFrom_ = 145;
                    F.gapTo_ = 160;
                    QVERIFY(F.Write(Path));
                }
            }
            S->SetAudioDelay(Delay);
            S->Play();
            QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().positionMs_ >= (Fail ? 6500 : Target + 500), 5200);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            qInfo() << "marker notices starts" << P->marker_.load() << P->windowNotices_.load()
                    << P->windowStarts_.load();
            if (Fail)
                QVERIFY(P->marker_ >= 4700 && P->marker_ <= 6100);
            else
                QVERIFY(qAbs(P->marker_ - Target) < 80);
            QCOMPARE(P->windowNotices_.load(), int(Fail));
            QCOMPARE(P->windowStarts_.load(), 1);
        }
        void cancelWindow()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->windowStallMs_ = 4000;
            std::atomic<int> Opens = 0;
            P->failWindow_ = [&](WindowStep Step)
            {
                if (Step == WindowStep::Open)
                    ++Opens;
                return false;
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            S->SetMuted(true);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->SetAudioDelay(3000);
            QTRY_COMPARE(P->windowStarts_.load(), 1);
            S->ReleaseFile();
            QVERIFY(Released.wait(900));
            QCOMPARE(Opens.load(), 0);
        }
        void overlaySubtitles_data()
        {
            QTest::addColumn<bool>("pip");
            QTest::addColumn<double>("dpr");
            QTest::addColumn<int>("width");
            for (double Scale : {1., 1.5, 2.})
                for (int Width : {1440, 480, 300, 301})
                    QTest::addRow("%d-%d", Width, qRound(Scale * 100)) << (Width != 1440) << Scale << Width;
        }
        void overlaySubtitles()
        {
            QFETCH(bool, pip);
            QFETCH(double, dpr);
            QFETCH(int, width);
            const auto Out = qEnvironmentVariable("HC_VIDEO_SUBTITLE_SHOTS");
            const bool Shot = !Out.isEmpty() && dpr == 1 && width >= 480;
            const auto Path = dir_.filePath("overlay.srt");
            QFile Text(Path);
            QVERIFY(Text.open(QIODevice::WriteOnly));
            Text.write("1\n00:00:00,000 --> 00:00:01,900\n");
            Text.write(pip ? "기온이 오르면 안개가 걷히기 시작합니다.\n\n" : "마지막 빛이 호수에 남습니다.\n\n");
            Text.close();
            PresentedLayers Screen;
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile, NextSubtitleChange};
            Options.noDevice_ = true;
            const bool VerifyShade = pip && width == 480 && dpr == 1;
            const bool VerifyInk = dpr == 1 && width >= 480;
            Screen.Watch(Options, Shot || VerifyInk);
            auto P = Options.probe_;
            auto Bounds = [&] { return Screen.Bounds(); };
            auto Image = [&] { return Screen.Image(); };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            const auto Size = QSize(width, qRound(width * 9. / 16)) * dpr;
            S->SetViewport(Size, dpr);
            auto R = request(Shot ? qEnvironmentVariable("HC_VIDEO_SUBTITLE_SAMPLE") : QString{});
            R.autoSubtitle_ = false;
            R.startMs_ = 0;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->SetPlace(pip ? Place::Pip : Place::Fullscreen);
            S->Pause();
            S->AddSubtitleFile(Path);
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            QTRY_COMPARE(Bounds().size(), 1);
            QTRY_VERIFY(S->Snapshot().subtitle_ >= 768);
            const auto Before = Bounds();
            const auto Original = Image();
            const int Pad = 2 + qRound(3. * Size.height() / 1080.);
            // Compare actual white glyphs to the reference artwork, independent of outline padding.
            const auto CheckInk = [&](const QImage &Frame, double Expected) {
                int First = Frame.height(), Last = -1;
                for (int Y = int(Expected) - 35; Y <= qMin(Frame.height() - 1, int(Expected) + 35); ++Y)
                {
                    int White = 0;
                    for (int X = 0; X < Frame.width(); ++X)
                    {
                        const auto P = Frame.pixel(X, Y);
                        White += qRed(P) > 205 && qGreen(P) > 205 && qBlue(P) > 205;
                    }
                    if (White >= 4)
                    {
                        First = qMin(First, Y);
                        Last = Y;
                    }
                }
                QVERIFY(First <= Last);
                const auto Center = (First + Last) / 2.;
                QVERIFY2(qAbs(Center - Expected) <= 1., qPrintable(QString("%1 vs %2").arg(Center).arg(Expected)));
            };
            if (VerifyInk)
                CheckInk(Original, pip ? 245.5 : 733.);
            const auto Base = Out + (pip ? "/Pip" : "/Fullscreen");
            if (Shot)
                QVERIFY(Image().save(Base + "-off.png"));
            const auto Handle = S->CurrentSurface();
            auto Draws = P->draws_.load();
            S->SetOverlayControls(true);
            QTRY_VERIFY_WITH_TIMEOUT(P->draws_.load() > Draws, 500);
            QCOMPARE(S->CurrentSurface(), Handle);
            if (width <= 300)
                QVERIFY(Bounds().isEmpty());
            else
            {
                QCOMPARE(Bounds().size(), 1);
                QCOMPARE(Bounds().first().bottom() + 1 - Pad, Size.height() - qRound((pip ? 44 : 148) * dpr));
                QCOMPARE(Bounds().first().size(), Before.first().size());
            }
            if (VerifyInk)
                CheckInk(Image(), pip ? 214.5 : 634.);
            if (VerifyShade)
            {
                const auto Raised = Image();
                const auto Row = Raised.height() / 2;
                int Peak = 0;
                for (int X = 0; X < Raised.width(); ++X)
                    Peak = qMax(Peak, qGray(Original.pixel(X, Row)) - qGray(Raised.pixel(X, Row)));
                QVERIFY(Peak > 0);
                const auto TextBox = Bounds().first();
                int Brightest = 0;
                for (int Y = TextBox.top(); Y <= TextBox.bottom(); ++Y)
                    for (int X = TextBox.left(); X <= TextBox.right(); ++X)
                        Brightest = qMax(Brightest, qGray(Raised.pixel(X, Y)));
                QVERIFY(Brightest >= 240);
            }
            if (Shot)
                QVERIFY(Image().save(Base + "-on.png"));
            S->SetOverlayControls(false);
            QTRY_COMPARE(Bounds(), Before);
            QCOMPARE(S->Snapshot().positionMs_, 0);
            QVERIFY(qAbs(Size.height() - Before.first().bottom() - 1 + Pad - qRound(Size.height() * (pip ? .05 : .06))) <= 1);
            if (width < 480)
                return;
            S->SelectSecondarySubtitle(S->Snapshot().subtitle_);
            QTRY_COMPARE(Bounds().size(), 2);
            const auto Pair = Bounds();
            QCOMPARE(Pair.last().top() - Pair.first().bottom() - 1, qRound(2 * dpr));
            S->SetOverlayControls(true);
            QTRY_COMPARE(Bounds().value(1).bottom() + 1 - Pad, Size.height() - qRound((pip ? 44 : 148) * dpr));
            QCOMPARE(Bounds().first().y() - Pair.first().y(), Bounds().last().y() - Pair.last().y());
            S->SetPlace(Place::Viewer);
            QTRY_COMPARE(Bounds().value(1).bottom() + 1 - Pad, Size.height() - qRound(Size.height() * .06));
            S->SelectSecondarySubtitle(-1);
            S->SetPlace(Place::Panel);
            QTRY_COMPARE(Bounds().size(), 1);
            QTRY_COMPARE(Bounds().first().bottom() + 1 - Pad, Size.height() - qRound(Size.height() * .06));
            SubtitleStyle High;
            High.bottom_ = 270;
            S->SetSubtitleStyle(High);
            S->SetPlace(pip ? Place::Pip : Place::Fullscreen);
            const int Margin = qRound(Size.height() * .25 * (pip ? 5. / 6. : 1.));
            QTRY_COMPARE(Size.height() - Bounds().first().bottom() - 1 + Pad, Margin);
            const auto Held = Bounds();
            Draws = P->draws_.load();
            S->SetOverlayControls(false);
            QTRY_VERIFY(P->draws_.load() > Draws);
            QCOMPARE(Bounds(), Held);
        }
        void pgsOverlay()
        {
            struct Bitmap : TestSub
            {
                std::unique_ptr<ISubtitleRenderer> renderer_ = CreateSubtitleRenderer();
                bool Open(const QString &, const SubtitleTrack &, QString &Error) override
                {
                    if (!renderer_->OpenEmbedded({}, {}, {AV_CODEC_ID_HDMV_PGS_SUBTITLE, {}, {720, 576}}, Error))
                        return false;
                    // Single 8x4 PGS object at (80,550) in a 720x576 composition.
                    auto Data = QByteArray::fromHex("16001302d00240100000800000010000000000500226"
                                                    "17000a01000050022600080004"
                                                    "140007000001eb8080ff"
                                                    "150033000000c000002c00080004");
                    Data += QByteArray::fromHex("01010101010101010000").repeated(4);
                    renderer_->Feed({0, 2000, Data + QByteArray::fromHex("800000")});
                    return true;
                }
                void SetViewport(QSize Size, bool Pip, double Dpr) override { renderer_->SetViewport(Size, Pip, Dpr); }
                QList<SubtitleLayer> Render(qint64 Ms) override { return renderer_->Render(Ms); }
            };
            PresentedLayers Screen;
            EngineOptions Options;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<Bitmap>(); };
            Options.select_ = SelectInitialSubtitle;
            Options.noDevice_ = true;
            Screen.Watch(Options);
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({1280, 720});
            S->Open(request());
            QTRY_COMPARE(Screen.Bounds().size(), 1);
            const auto Normal = Screen.Bounds().first();
            S->SetPlace(Place::Fullscreen);
            S->SetOverlayControls(true);
            QTRY_COMPARE(Screen.Bounds().value(0).bottom() + 1, 720 - 148);
            QCOMPARE(Screen.Bounds().first().size(), Normal.size());
            S->SetViewport({1280, 1080});
            QTRY_COMPARE(Screen.Bounds().value(0), Normal.translated(0, 180));
            S->SetOverlayControls(false);
            QTest::qWait(80);
            QCOMPARE(Screen.Bounds().first(), Normal.translated(0, 180));
        }
        void letterbox()
        {
            PresentedLayers Screen;
            EngineOptions Options;
            Options.noDevice_ = true;
            Screen.Watch(Options, true);
            auto Image = [&] { return Screen.Image(); };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 360});
            S->Open(request());
            QTRY_VERIFY(!Image().isNull());
            QCOMPARE(Image().pixelColor(10, 10), QColor("#0F0F0D"));
            const auto Scene = capture(S.get());
            QCOMPARE(Scene.size(), QSize(160, 90));
            QVERIFY(Scene.pixelColor(10, 0) != QColor("#0F0F0D"));
        }
        void registerSubtitle()
        {
            auto Path = dir_.filePath("manual.srt");
            QFile Text(Path);
            QVERIFY(Text.open(QIODevice::WriteOnly));
            Text.write("1\n00:00:00,000 --> 00:00:01,000\nExtra\n\n");
            Text.close();
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile};
            Options.noDevice_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request();
            R.autoSubtitle_ = false;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            Command C{Action::AddSubtitleFile};
            C.text_ = Path;
            C.value_ = 1;
            S->Submit(C);
            QTRY_COMPARE(S->Info().subtitles_.size(), 1);
            auto Id = S->Info().subtitles_.first().id_;
            S->SelectSecondarySubtitle(Id);
            QTRY_COMPARE(S->Snapshot().secondary_, Id);
            QCOMPARE(S->Snapshot().subtitle_, -1);
            S->AddSubtitleFile(Path);
            QTRY_VERIFY(S->Snapshot().subtitle_ >= 768);
        }
        void stalledEnumeration()
        {
            static QSemaphore Entered, Resume, Finished;
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle};
            Options.noDevice_ = true;
            Options.discover_ = [](const QString &Path, int First, const QString &)
            {
                subtitle::testing::beforeEnumerate = []
                {
                    Entered.release();
                    Resume.tryAcquire(1, 3000);
                };
                auto Reset = qScopeGuard(
                    []
                    {
                        subtitle::testing::beforeEnumerate = {};
                        Finished.release();
                    });
                return CreateSubtitleRenderer()->Discover(Path, First);
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->AddSubtitleFile(file_);
            QTRY_VERIFY(Entered.available());
            S->ReleaseFile();
            bool Early = Released.wait(600);
            Resume.release();
            QTRY_VERIFY(Finished.available());
            QVERIFY(Early);
        }
        void delayedEnd()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            Fixture F;
            F.tracks_ = 1;
            F.frames_ = 160;
            auto Path = dir_.filePath("delayed-tail.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            qint64 Highest = 0;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            connect(S.get(), &IVideoSession::PositionChanged, this,
                    [&](qint64 Pos, qint64) { Highest = qMax(Highest, Pos); });
            auto R = request(Path);
            R.startMs_ = 5600;
            S->SetMuted(true);
            S->SetViewport({320, 180});
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->SetAudioDelay(3000);
            S->Play();
            QVERIFY(End.wait(6200));
            qInfo() << "position highest sample clock marker" << S->Snapshot().positionMs_ << Highest
                    << P->lastSample_.load() << P->clock_.load() << P->marker_.load();
            QCOMPARE(S->Snapshot().positionMs_, 6400);
            QVERIFY(Highest <= 6400);
            QVERIFY(P->lastSample_ >= 9370 && P->clock_ >= 9370);
            QVERIFY(qAbs(P->marker_ - 9000) <= 60);
        }
        void retryBusy_data()
        {
            QTest::addColumn<bool>("pause");
            QTest::addColumn<int>("reject");
            QTest::newRow("ready") << false << 5;
            QTest::newRow("paused") << true << 5;
            QTest::newRow("persistent") << true << 1000;
        }
        void retryBusy()
        {
            QFETCH(bool, pause);
            QFETCH(int, reject);
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->readPixel_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 180});
            S->Open(request());
            QTRY_COMPARE(P->presentedSize_.load(), QSize(320, 180));
            if (pause)
            {
                S->Pause();
                QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            }
            const auto Pixel = P->pixel_.load();
            QVERIFY(Pixel >= 0);
            P->rejectPresents_ = reject;
            S->SetViewport({640, 360});
            if (reject == 5)
            {
                QTRY_COMPARE_WITH_TIMEOUT(P->presentedSize_.load(), QSize(640, 360), 1300);
                QCOMPARE(P->rejectPresents_.load(), 0);
                QVERIFY(qAbs(P->pixel_.load() - Pixel) < 5);
                qInfo() << "rejected before success" << P->busy_.load();
                return;
            }
            QTRY_VERIFY_WITH_TIMEOUT(P->rejectPresents_ < reject, 500);
            QTest::qWait(1000);
            const auto Count = reject - P->rejectPresents_.load();
            QTest::qWait(200);
            qInfo() << "bounded rejection count" << Count;
            QVERIFY(Count > 5 && Count <= 64);
            QCOMPARE(reject - P->rejectPresents_.load(), Count);
            QCOMPARE(P->presentedSize_.load(), QSize(320, 180));
            P->rejectPresents_ = 0;
            S->SetViewport({672, 378});
            QTRY_COMPARE(P->presentedSize_.load(), QSize(672, 378));
        }
        void resizeBusy()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->readPixel_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 180});
            S->Open(request());
            QTRY_COMPARE(P->presentedSize_.load(), QSize(320, 180));
            const auto Pixel = P->pixel_.load();
            QVERIFY(Pixel >= 0);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            // The final size is unique. A successful earlier Present cannot satisfy this check.
            const QSize Final(1360, 765);
            for (int I = 0; I < 80; ++I)
            {
                int Before = P->presents_;
                S->SetViewport(I == 79 ? Final : I % 2 ? QSize(1280, 720) : QSize(960, 540));
                QElapsedTimer Time;
                Time.start();
                while (P->presents_ == Before && Time.elapsed() < 500)
                    QThread::yieldCurrentThread();
                QVERIFY(P->presents_ > Before);
            }
            QTRY_COMPARE_WITH_TIMEOUT(P->presentedSize_.load(), Final, 1300);
            QVERIFY(qAbs(P->pixel_.load() - Pixel) < 5);
            qInfo() << "resizes presents busy" << P->presents_.load() << P->busy_.load();
        }
        void audioClock_data()
        {
            QTest::addColumn<bool>("gap");
            QTest::newRow("late") << false;
            QTest::newRow("interrupted") << true;
        }
        void audioClock()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            QFETCH(bool, gap);
            Fixture F;
            F.tracks_ = 1;
            F.frames_ = 180;
            if (gap)
            {
                F.gapFrom_ = 25;
                F.gapTo_ = 125;
            }
            else
                F.firstSound_ = 125;
            auto Path = dir_.filePath("clock.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            qint64 Last = 0, Rewind = 0;
            connect(S.get(), &IVideoSession::PositionChanged, this,
                    [&](qint64 Pos, qint64)
                    {
                        Rewind = qMax(Rewind, Last - Pos);
                        Last = Pos;
                    });
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            S->Open(R);
            QVERIFY(End.wait(12500));
            qInfo() << "rewind marker" << Rewind << P->marker_.load();
            QVERIFY(P->devices_ > 0);
            QCOMPARE(Rewind, 0);
            QVERIFY(qAbs(P->marker_ - 6000) < 80);
        }
        void unknownEnd()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            Fixture F;
            F.tracks_ = 1;
            F.frames_ = 300;
            F.lastVideo_ = 250;
            auto Path = dir_.filePath("tail.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->unknownDuration_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            R.startMs_ = 9000;
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            S->Open(R);
            QVERIFY(End.wait(6000));
            QCOMPARE(S->Info().durationMs_, 0);
            qInfo() << "unknown duration end,device,last sample" << S->Snapshot().positionMs_ << P->clock_.load()
                    << P->lastSample_.load();
            QVERIFY(P->lastSample_ >= 11980 && P->clock_ >= 11980);
            QVERIFY(S->Snapshot().positionMs_ >= 11980);
        }
        void delay_data()
        {
            QTest::addColumn<int>("delay");
            QTest::addColumn<double>("rate");
            for (int D : {-5000, -3000, 3000, 5000})
                for (double R : {.5, 2.})
                    QTest::newRow(qPrintable(QString("%1-%2").arg(D).arg(R))) << D << R;
        }
        void delay()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            QFETCH(int, delay);
            QFETCH(double, rate);
            Fixture F;
            F.tracks_ = 1;
            F.frames_ = 340;
            F.captions_ = true;
            F.cues_ = {150};
            F.size_ = {320, 180};
            auto Path = dir_.filePath("offset.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            int Target = 6000 + delay;
            if (delay == -3000 && rate == 2.)
                P->windowStallMs_ = 460;
            auto R = request(Path);
            R.startMs_ = Target - 700;
            S->SetViewport({640, 360});
            S->SetMuted(true);
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().subtitle_, 2);
            QVERIFY(S->Snapshot().muted_);
            S->SetRate(rate);
            S->SetAudioDelay(delay);
            S->SetSubtitleDelay(delay);
            S->Play();
            QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().positionMs_ > Target + 250, 4000);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            qInfo() << "target sample cue" << Target << P->marker_.load() << P->shown_.load();
            QVERIFY(P->devices_ > 0);
            QVERIFY(qAbs(P->marker_ - Target) <= 60);
            QVERIFY(qAbs(P->shown_ - Target) <= 40);
        }
        void sparse()
        {
            Fixture F;
            F.frames_ = 126;
            F.stride_ = 125;
            auto Path = dir_.filePath("sparse.mkv");
            QVERIFY(F.Write(Path));
            QFile Text(Path + ".srt");
            QVERIFY(Text.open(QIODevice::WriteOnly));
            Text.write("1\n00:00:01,000 --> 00:00:03,000\ncaption\n\n");
            Text.close();
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(Path);
            R.startMs_ = 0;
            R.autoSubtitle_ = false;
            S->SetViewport({640, 360});
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->AddSubtitleFile(Text.fileName());
            QTRY_VERIFY(S->Snapshot().subtitle_ >= 768);
            S->Play();
            QTRY_VERIFY(S->Snapshot().positionMs_ > 3200);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            int Before = P->draws_;
            QTest::qWait(180);
            QCOMPARE(P->draws_.load(), Before);
            qInfo() << "subtitle edges" << P->shown_.load() << P->hidden_.load();
            QVERIFY(qAbs(P->shown_ - 1000) <= 40 && qAbs(P->hidden_ - 3000) <= 40);
        }
        void outOfOrder()
        {
            Fixture F;
            F.frames_ = 300;
            F.captions_ = true;
            F.cues_ = {238, 255};
            auto Path = dir_.filePath("order.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<LeadSub>(); };
            Options.select_ = SelectInitialSubtitle;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            QSemaphore Blocked, Release;
            P->acceptCue_ = [&](qint64 Ms)
            {
                if (Ms == 9520)
                {
                    if (P->seekCount_ == 1)
                        return false;
                    Blocked.release();
                    return Release.tryAcquire(1, 3000);
                }
                return true;
            };
            LeadSub::last_ = -1;
            LeadSub::sawEarlier_ = false;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Guard = qScopeGuard([&] { Release.release(); });
            auto R = request(Path);
            R.startMs_ = 10000;
            S->Open(R);
            QTRY_COMPARE(LeadSub::last_.load(), 10200);
            S->SeekTo(9000);
            QTRY_COMPARE(S->Snapshot().positionMs_, 9000);
            QTRY_VERIFY(Blocked.available());
            Release.release();
            QTest::qWait(300);
            QVERIFY(LeadSub::sawEarlier_);
        }
        void initialCaption_data()
        {
            QTest::addColumn<QString>("ext");
            QTest::newRow("mkv") << QString("mkv");
            QTest::newRow("mp4") << QString("mp4");
        }
        void initialCaption()
        {
            QFETCH(QString, ext);
            Fixture F{ext == "mp4" ? "mpeg4" : "ffv1"};
            F.frames_ = 1580;
            F.captions_ = true;
            F.cues_ = {1495};
            auto Path = dir_.filePath("resume." + ext);
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<LeadSub>(); };
            Options.select_ = SelectInitialSubtitle;
            LeadSub::last_ = -1;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(Path);
            R.startMs_ = 60500;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().subtitle_, 1);
            QTest::qWait(200);
            qInfo() << "resume last cue" << LeadSub::last_.load();
            QVERIFY(LeadSub::sawResume_);
            LeadSub::sawResume_ = false;
        }
        void releasedReader()
        {
            auto Path = dir_.filePath("reader.mkv");
            QVERIFY(QFile::copy(file_, Path));
            QFile File(Path + ".srt");
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.write("test");
            File.close();
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.subtitles_ = []() -> std::unique_ptr<ISubtitleRenderer> { return std::make_unique<ReadingSub>(); };
            Options.select_ = SelectInitialSubtitle;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Guard = qScopeGuard([] { ReadingSub::resume_.release(); });
            QSignalSpy Closed(S.get(), &IVideoSession::FileReleased);
            S->Open(request(Path));
            QTRY_VERIFY(ReadingSub::opened_.available());
            QVERIFY(ReadingSub::held_);
            S->ReleaseFile();
            QVERIFY(Closed.wait(1900));
            QVERIFY(!ReadingSub::held_);
            QVERIFY(ReadingSub::closed_.available());
        }
        void realSidecarRelease()
        {
            static QSemaphore Entered, Resume;
            auto Path = dir_.filePath("pending-read.srt");
            QFile Text(Path);
            QVERIFY(Text.open(QIODevice::WriteOnly));
            Text.write("1\n00:00:00,000 --> 00:00:01,000\nTest\n\n");
            Text.close();
            auto Exclusive = [&]
            {
                auto File =
                    CreateFileW(Path.toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (File == INVALID_HANDLE_VALUE)
                    return false;
                CloseHandle(File);
                return true;
            };
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle};
            Options.noDevice_ = true;
            Options.discover_ = [](const QString &File, int Id, const QString &Encoding)
            {
                subtitle::testing::beforeRead = []
                {
                    Entered.release();
                    Resume.tryAcquire(1, 1500);
                };
                auto Reset = qScopeGuard([] { subtitle::testing::beforeRead = {}; });
                return DiscoverSubtitleFile(File, Id, Encoding);
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Cleanup = qScopeGuard([] { Resume.release(); });
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->AddSubtitleFile(Path);
            QTRY_VERIFY(Entered.available());
            QVERIFY(!Exclusive());
            S->ReleaseFile();
            QVERIFY(!Released.wait(100));
            Resume.release();
            QVERIFY(Released.wait(1800));
            QVERIFY(Exclusive());
        }
        void extremeDelays()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            Fixture F;
            F.tracks_ = 1;
            F.captions_ = true;
            F.frames_ = 340;
            F.cues_ = {150};
            auto Path = dir_.filePath("limits.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            S->SetViewport({320, 180});
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().subtitle_, 2);
            for (auto Delay : {-MaxTimeMs, MaxTimeMs, -MaxTimeMs, MaxTimeMs})
            {
                auto Start = S->Snapshot().positionMs_;
                S->SetAudioDelay(Delay);
                S->SetSubtitleDelay(Delay);
                QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().positionMs_ > Start + 150, 1500);
                QCOMPARE(S->Snapshot().audioDelayMs_, Delay);
                QCOMPARE(S->Snapshot().subtitleDelayMs_, Delay);
                QCOMPARE(P->shown_.load(), -1);
                QCOMPARE(P->marker_.load(), -1);
            }
            QCOMPARE(P->seekCount_.load(), 1);
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            S->ReleaseFile();
            QVERIFY(Released.wait(1900));
        }
        void exportOriginal_data()
        {
            QTest::addColumn<QString>("mode");
            QTest::newRow("removed") << QString("removed");
            QTest::newRow("renamed") << QString("renamed");
            QTest::newRow("replaced") << QString("replaced");
        }
        void exportOriginal()
        {
            QFETCH(QString, mode);
            Fixture F;
            F.gray_ = 48;
            const auto Path = dir_.filePath(mode + ".mkv");
            const auto Moved = Path + ".old";
            QVERIFY(F.Write(Path));
            auto R = request(Path);
            R.temporary_ = true;
            auto S = session();
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            if (mode == "removed")
                QVERIFY(DeleteFileW(Path.toStdWString().c_str()));
            else
            {
                QVERIFY(MoveFileW(Path.toStdWString().c_str(), Moved.toStdWString().c_str()));
                if (mode == "replaced")
                {
                    F.gray_ = 208;
                    QVERIFY(F.Write(Path));
                }
            }
            QSignalSpy Thumbs(S.get(), &IVideoSession::ThumbnailReady);
            S->RequestThumbnail(840, {96, 54}, 71);
            QVERIFY(Thumbs.wait(5000));
            const auto Thumb = Thumbs.first()[2].value<QImage>();
            const auto Scene = capture(S.get());
            QCOMPARE(Thumb.size(), QSize(96, 54));
            QCOMPARE(Scene.size(), F.size_);
            QVERIFY(qRed(Thumb.pixel(48, 27)) < 80);
            QVERIFY(qRed(Scene.pixel(80, 45)) < 80);
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased);
            S->ReleaseFile();
            QVERIFY(Released.wait(3000));
            if (mode == "removed")
                QVERIFY(F.Write(Path));
            else
                QVERIFY(exclusive(Moved));
        }
        void exportCancel_data()
        {
            QTest::addColumn<bool>("after");
            QTest::addColumn<bool>("replace");
            QTest::newRow("release-before") << false << false;
            QTest::newRow("release-after") << true << false;
            QTest::newRow("switch-before") << false << true;
            QTest::newRow("switch-after") << true << true;
        }
        void exportCancel()
        {
            QFETCH(bool, after);
            QFETCH(bool, replace);
            QSemaphore Entered, Resume;
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->exportOpen_ = [&](bool Opened)
            {
                if (Opened == after && !Entered.available())
                {
                    Entered.release();
                    Resume.tryAcquire(1, 3000);
                }
            };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto Cleanup = qScopeGuard([&] { Resume.release(); });
            QSignalSpy Released(S.get(), &IVideoSession::FileReleased), Thumbs(S.get(), &IVideoSession::ThumbnailReady),
                       Scenes(S.get(), &IVideoSession::SceneReady);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->RequestThumbnail(800, {80, 45}, 101);
            QTRY_VERIFY(Entered.available());
            S->CaptureScene(false, 102);
            if (replace)
            {
                auto R = request(dir_.filePath("new-video.mkv"));
                Fixture F;
                F.gray_ = 208;
                QVERIFY(F.Write(R.path_));
                S->Open(R);
            }
            else
                S->ReleaseFile();
            QVERIFY(!Released.wait(80));
            Resume.release();
            if (replace)
            {
                QTRY_VERIFY(S->Snapshot().state_ == State::Ready && S->Info().audio_.isEmpty());
                auto Image = capture(S.get());
                QVERIFY(!Image.isNull() && qRed(Image.pixel(80, 45)) > 180);
            }
            else
                QVERIFY(Released.wait(3000));
            QVERIFY(exclusive(file_));
            QCOMPARE(Thumbs.size(), 0);
            QCOMPARE(Scenes.size(), int(replace));
        }
        void exportRecovery()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QVERIFY(!capture(S.get()).isNull());
            P->loseExport_ = 1;
            auto First = capture(S.get());
            QSignalSpy Spy(S.get(), &IVideoSession::ThumbnailReady);
            S->RequestThumbnail(800, {96, 54}, 55);
            QVERIFY(Spy.wait(2000));
            auto Second = Spy.last()[2].value<QImage>();
            qInfo() << "scene thumbnail" << First.size() << Second.size();
            QVERIFY(!First.isNull() && !Second.isNull());
            P->loseExport_ = 2;
            QVERIFY(capture(S.get()).isNull());
            QCOMPARE(P->loseExport_.load(), 0);
            QVERIFY(!capture(S.get()).isNull());
        }
        void styleEncoding()
        {
            auto Path = dir_.filePath("encoding.srt");
            QFile Text(Path);
            QVERIFY(Text.open(QIODevice::WriteOnly));
            Text.write("1\n00:00:00,000 --> 00:00:01,000\n\xb0\xa1\n\n");
            Text.close();
            EngineOptions Options{CreateSubtitleRenderer, SelectInitialSubtitle, DiscoverSubtitleFile,
                                  NextSubtitleChange};
            Options.noDevice_ = true;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            SubtitleStyle Style;
            Style.encoding_ = "ISO-8859-1";
            S->SetSubtitleStyle(Style);
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            S->AddSubtitleFile(Path);
            QTRY_VERIFY(S->Snapshot().subtitle_ >= 768);
            auto Before = S->Snapshot().subtitleEncoding_;
            Style.encoding_ = "CP949";
            S->SetSubtitleStyle(Style);
            QTest::qWait(200);
            qInfo() << "encoding" << Before << S->Snapshot().subtitleEncoding_;
            QVERIFY(!Before.isEmpty() && !S->Snapshot().subtitleEncoding_.isEmpty() &&
                    Before != S->Snapshot().subtitleEncoding_);
        }
        void lostDevice()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::atomic<int> Losses = 0;
            P->removeDevice_ = [&] { return Losses.fetch_sub(1) > 0; };
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 180});
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            auto First = S->CurrentSurface();
            Losses = 2;
            S->Play();
            QTRY_COMPARE(P->losses_.load(), 2);
            QTRY_VERIFY(S->Snapshot().positionMs_ > 500);
            QVERIFY(S->CurrentSurface() && First != S->CurrentSurface());
            QCOMPARE(P->warp_.load(), 1);
        }
        void catchUp()
        {
            Fixture F;
            F.frames_ = 110;
            auto Path = dir_.filePath("late.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            P->beforeDecode_ = [](qint64 Time)
            {
                if (Time == 400)
                    QThread::msleep(650);
                if (Time == 1400)
                    QThread::msleep(1400);
            };
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            S->Open(R);
            QVERIFY(End.wait(6500));
            QVERIFY(P->nonRef_ > 0);
            QVERIFY(P->jump_ > 0);
            QVERIFY(P->frames_ > 30);
        }
        void reconnectAfterDrain()
        {
            Fixture F;
            F.frames_ = 120;
            F.tracks_ = 1;
            auto Path = dir_.filePath("drain.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = true;
            Options.networkInput_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::atomic<bool> Once = false;
            Options.disconnect_ = [&](qint64) { return P->readMs_ > 0 && !Once.exchange(true); };
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            bool Retrying = false, Drained = false, Resumed = false;
            connect(S.get(), &IVideoSession::Notified, this,
                    [&](auto N)
                    {
                        if (N.kind_ == NoticeKind::Network && N.active_)
                            Retrying = true;
                    });
            connect(S.get(), &IVideoSession::SnapshotChanged, this,
                    [&](auto StateNow)
                    {
                        if (Retrying && StateNow.state_ == State::Buffering)
                            Drained = true;
                        if (Drained && StateNow.state_ == State::Playing)
                            Resumed = true;
                    });
            S->Open(R);
            QVERIFY(End.wait(9000));
            QVERIFY(Retrying && Drained && Resumed);
            QCOMPARE(S->Snapshot().positionMs_, 4800);
        }
        void idle()
        {
            auto S = session();
            auto R = request();
            R.start_ = Start::MutedPlay;
            S->Open(R);
            QTRY_VERIFY(S->Snapshot().positionMs_ > 100);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            QTest::qWait(250);
            auto Pos = S->Snapshot().positionMs_;
            auto Cpu = []()
            {
                FILETIME Created{}, Exit{}, Kernel{}, User{};
                if (!GetProcessTimes(GetCurrentProcess(), &Created, &Exit, &Kernel, &User))
                    return qint64(-1);
                return (qint64(Kernel.dwHighDateTime) + User.dwHighDateTime) * 4294967296LL + Kernel.dwLowDateTime +
                       User.dwLowDateTime;
            };
            auto Before = Cpu();
            QVERIFY(Before >= 0);
            QThread::msleep(1000);
            auto Used = Cpu() - Before;
            qInfo() << "paused CPU ms per second" << Used / 10000.;
            QVERIFY(Used < 500000);
            QCOMPARE(S->Snapshot().positionMs_, Pos);
        }
        void queuedRead()
        {
            Fixture F;
            F.frames_ = 150;
            F.tracks_ = 1;
            auto Path = dir_.filePath("queued.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            Options.noDevice_ = !qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK");
            Options.networkInput_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::atomic<bool> Stalled = false;
            Options.disconnect_ = [&](qint64)
            {
                if (P->readMs_ >= 2200 && !Stalled.exchange(true))
                    QThread::msleep(1500);
                return false;
            };
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            bool Buffered = false;
            connect(S.get(), &IVideoSession::SnapshotChanged, this,
                    [&](auto Snapshot) { Buffered |= Snapshot.state_ == State::Buffering; });
            S->SetViewport({320, 180});
            S->Open(R);
            QTRY_VERIFY(Stalled.load());
            QTRY_VERIFY(S->Snapshot().bufferedMs_ >= 2200 && S->Snapshot().positionMs_ > 300);
            QVERIFY(End.wait(7500));
            qInfo() << "stalled 1500 ms, drops gaps devices" << S->Snapshot().dropped_ << P->gaps_.load()
                    << P->devices_.load();
            QVERIFY(!Buffered);
            QCOMPARE(S->Snapshot().dropped_, 0);
            QCOMPARE(P->gaps_.load(), 0);
            if (!Options.noDevice_)
                QVERIFY(P->devices_ > 0);
        }
        void samplePlayback()
        {
            auto Path = qEnvironmentVariable("HC_ENGINE_SAMPLE");
            if (Path.isEmpty())
                return;
            EngineOptions Options;
            Options.noDevice_ = !qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK");
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            R.hardware_ = qEnvironmentVariableIsSet("HC_ENGINE_HW");
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            QSignalSpy End(S.get(), &IVideoSession::Ended);
            S->SetViewport({700, 394});
            S->Open(R);
            QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().state_ == State::Playing, 5000);
            QVERIFY(S->Snapshot().muted_);
            QVERIFY(End.wait(35000));
            qInfo() << "sample frames drops maxLag gaps devices skip jump hw" << P->frames_.load()
                    << S->Snapshot().dropped_ << P->maxLag_.load() << P->gaps_.load() << P->devices_.load()
                    << P->nonRef_.load() << P->jump_.load() << S->Snapshot().hardware_;
            QVERIFY(P->frames_ > 10);
            if (!Options.noDevice_ && !S->Info().audio_.isEmpty())
                QVERIFY(P->devices_ > 0);
            QCOMPARE(P->gaps_.load(), 0);
        }
        void mutedClock()
        {
            if (!qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK"))
                return;
            Fixture F;
            F.frames_ = 1550;
            F.tracks_ = 1;
            auto Path = dir_.filePath("minute.mkv");
            QVERIFY(F.Write(Path));
            EngineOptions Options;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            auto R = request(Path);
            R.start_ = Start::MutedPlay;
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->SetViewport({320, 180});
            S->Open(R);
            QTRY_VERIFY(P->clock_ > 0);
            QVERIFY(S->Snapshot().muted_);
            QElapsedTimer Time;
            Time.start();
            auto Origin = P->clock_.load();
            for (int I = 0; I < 6; ++I)
            {
                QTest::qWait(10000);
                qInfo() << "clock, wall delta, frame lag, max, gaps" << P->clock_.load()
                        << P->clock_.load() - Origin - Time.elapsed() << P->lag_.load() << P->maxLag_.load()
                        << P->gaps_.load();
            }
            QVERIFY(P->clock_ >= 59500);
            QCOMPARE(P->gaps_.load(), 0);
        }
        void controls()
        {
            EngineOptions Options;
            Options.noDevice_ = !qEnvironmentVariableIsSet("HC_ENGINE_MUTED_CLOCK");
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request();
            R.start_ = Start::MutedPlay;
            S->SetAudioDevice("missing endpoint");
            S->Open(R);
            QTRY_VERIFY(S->Snapshot().positionMs_ >= 200);
            QCOMPARE(S->Snapshot().audioDevice_, "missing endpoint");
            if (!Options.noDevice_)
                QVERIFY(P->devices_ > 0);
            auto Last = P->frames_.load();
            S->SelectAudio(S->Info().audio_.last().id_);
            S->SetAudioDelay(40);
            S->SetSubtitleDelay(-100);
            S->SetRate(1.5);
            S->SetAudioDevice({});
            QTRY_VERIFY(S->Snapshot().audioDevice_.isEmpty());
            QTRY_VERIFY(P->frames_ > Last + 5);
            QCOMPARE(S->Snapshot().rate_, 1.5);
            QCOMPARE(P->seekCount_.load(), 1);
            if (!Options.noDevice_)
                QTRY_VERIFY(P->devices_ > 1);
        }
        void relative()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            S->Open(request());
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QCOMPARE(S->Snapshot().positionMs_, 0);
            for (int I = 0; I < 100; ++I)
                S->SeekBy(10);
            QTRY_COMPARE(S->Snapshot().positionMs_, 1000);
            QCOMPARE(P->seekCount_.load(), 2);
        }
        void thumbnails()
        {
            EngineOptions Options;
            Options.noDevice_ = true;
            auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
            std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
            auto R = request(qEnvironmentVariable("HC_ENGINE_THUMBS"));
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Ready);
            QSignalSpy Spy(S.get(), &IVideoSession::ThumbnailReady);
            for (int I = 0; I < 6; ++I)
            {
                QElapsedTimer T;
                T.start();
                S->RequestThumbnail(I * S->Info().durationMs_ / 6, {256, 144}, I + 1);
                QVERIFY(Spy.wait(3000));
                qInfo() << "thumbnail ms" << T.elapsed() << S->Info().size_;
                QVERIFY(!Spy.last()[2].value<QImage>().isNull());
            }
            QCOMPARE(P->exportOpens_.load(), 1);
            QSignalSpy Closed(S.get(), &IVideoSession::FileReleased);
            S->ReleaseFile();
            QVERIFY(Closed.wait(2000));
        }
        void limiter()
        {
            QCOMPARE(LimitedSample(.5f, 100), .5f);
            QCOMPARE(LimitedSample(.3f, 200), .6f);
            QVERIFY(LimitedSample(.9f, 200) <= 1.f);
            QVERIFY(LimitedSample(-.9f, 200) >= -1.f);
        }
        void performance()
        {
            auto Network = qEnvironmentVariable("HC_ENGINE_READONLY");
            if (!Network.isEmpty())
            {
                av_log_set_level(AV_LOG_QUIET);
                EngineOptions Options;
                Options.noDevice_ = true;
                auto P = Options.probe_ = std::make_shared<PlaybackProbe>();
                std::unique_ptr<IVideoSession> S(CreateVideoSession(nullptr, Options));
                auto R = request(Network);
                R.hardware_ = true;
                R.temporary_ = true;
                S->SetViewport({1280, 720});
                QElapsedTimer T;
                T.start();
                S->Open(R);
                QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Ready, 15000);
                qInfo() << "network first stages open info seek decode" << P->openMs_.load() << P->infoMs_.load()
                        << P->seekMs_.load() << P->decodeMs_.load();
                qInfo() << "network first ms" << T.elapsed() << S->Info().codec_ << S->Info().size_ << S->Info().fps_
                        << "bits" << S->Info().bitDepth_ << "hardware" << S->Snapshot().hardware_;
                S->Play();
                QTest::qWait(5000);
                S->Pause();
                QTRY_COMPARE(S->Snapshot().state_, State::Paused);
                qInfo() << "network dropped" << S->Snapshot().dropped_;
                return;
            }
            int Width = qEnvironmentVariableIntValue("HC_ENGINE_BENCH");
            if (!Width)
                return;
            Fixture F{"h264_mf"};
            F.size_ = Width == 1920 ? QSize(1920, 1080) : QSize(3840, 2160);
            F.fps_ = 60;
            F.frames_ = Width == 1920 ? 120 : 1200;
            QString Path = dir_.filePath("perf.mp4");
            QVERIFY(F.Write(Path));
            auto S = session();
            S->SetViewport(F.size_);
            auto R = request(Path);
            R.hardware_ = true;
            for (int I = 0; I < 4; ++I)
            {
                QElapsedTimer T;
                T.start();
                QEventLoop Loop;
                auto Connection = connect(S.get(), &IVideoSession::SnapshotChanged, &Loop,
                                          [&](auto &P)
                                          {
                                              if (P.state_ == State::Ready || P.state_ == State::Failed)
                                                  Loop.quit();
                                          });
                S->Open(R);
                QTimer::singleShot(5000, &Loop, &QEventLoop::quit);
                Loop.exec();
                disconnect(Connection);
                qInfo() << "first ms" << T.elapsed() << "hardware" << S->Snapshot().hardware_ << "drops"
                        << S->Snapshot().dropped_;
                QCOMPARE(S->Snapshot().state_, State::Ready);
                QVERIFY(S->CurrentSurface());
                QVERIFY(S->Snapshot().hardware_);
            }
            if (Width > 1920)
            {
                QSignalSpy End(S.get(), &IVideoSession::Ended);
                S->SeekTo(0);
                QElapsedTimer T;
                T.start();
                S->Play();
                QVERIFY(End.wait(30000));
                qInfo() << "4K60 elapsed" << T.elapsed() << "frames" << F.frames_ << "dropped"
                        << S->Snapshot().dropped_;
                QVERIFY(S->Snapshot().dropped_ * 1000 < F.frames_);
            }
        }
    };
} // namespace hc::video
QTEST_MAIN(hc::video::EngineTests)
#include "engineTests.moc"
