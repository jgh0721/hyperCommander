#include "stdafx.h"
#include "videoInput.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "commonLibs/storage/nativePath.hpp"
#include <algorithm>
extern "C"
{
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/imgutils.h>
}
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    namespace
    {
        QString tag(AVDictionary *Meta, const char *Key)
        {
            auto Entry = av_dict_get(Meta, Key, nullptr, 0);
            return Entry ? QString::fromUtf8(Entry->value).left(1024) : QString{};
        }
        qint64 milliseconds(int64_t Time, AVRational Base)
        {
            return av_rescale_q(Time, Base, {1, 1000});
        }
        AVPixelFormat chooseHardware(AVCodecContext *Context, const AVPixelFormat *Formats)
        {
            for (; *Formats != AV_PIX_FMT_NONE; ++Formats)
                if (*Formats == AV_PIX_FMT_D3D11)
                    return *Formats;
            // Reopen with a software decoder. AV1 may need an entirely different codec.
            if (Context->opaque)
                *static_cast<bool *>(Context->opaque) = true;
            return AV_PIX_FMT_NONE;
        }
        bool encrypted(AVCodecParameters *P)
        {
            return P->codec_tag == MKTAG('e', 'n', 'c', 'v') || P->codec_tag == MKTAG('e', 'n', 'c', 'a') ||
                   av_packet_side_data_get(P->coded_side_data, P->nb_coded_side_data, AV_PKT_DATA_ENCRYPTION_INIT_INFO);
        }
    } // namespace
    VideoInput::~VideoInput()
    {
        avformat_free_context(streams_);
        avformat_close_input(&format_);
        if (io_)
            av_freep(&io_->buffer);
        avio_context_free(&io_);
        cancelRead();
        if (file_ != INVALID_HANDLE_VALUE)
            CloseHandle(file_);
        CloseHandle(completed_);
    }
    void VideoInput::cancelRead()
    {
        if (aheadOffset_ < 0)
            return;
        if (!ready_)
        {
            CancelIoEx(file_, &pending_);
            DWORD Ignored = 0;
            GetOverlappedResult(file_, &pending_, &Ignored, TRUE);
        }
        aheadOffset_ = -1;
        ready_ = 0;
    }
    bool VideoInput::prefetch()
    {
        if (offset_ >= size_ || token_->Stopped())
            return false;
        pending_ = {};
        pending_.Offset = DWORD(offset_);
        pending_.OffsetHigh = DWORD(offset_ >> 32);
        pending_.hEvent = completed_;
        ResetEvent(completed_);
        DWORD Count = readAhead_ ? DWORD(ahead_.size()) : 256 * 1024;
        if (!ReadFile(file_, ahead_.data(), Count, nullptr, &pending_) && GetLastError() != ERROR_IO_PENDING)
            return false;
        aheadOffset_ = offset_;
        return true;
    }
    bool VideoInput::readBlock(uint8_t *Data, int Count, DWORD &Bytes)
    {
        if (local_)
        {
            OVERLAPPED Op{};
            Op.Offset = DWORD(offset_);
            Op.OffsetHigh = DWORD(offset_ >> 32);
            Op.hEvent = completed_;
            if (ReadFile(file_, Data, Count, &Bytes, &Op))
                return Bytes != 0;
            if (GetLastError() != ERROR_IO_PENDING)
                return false;
            HANDLE Events[] = {token_->stop_, completed_, interrupt_.stop_};
            if (WaitForMultipleObjects(3, Events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            {
                CancelIoEx(file_, &Op);
                GetOverlappedResult(file_, &Op, &Bytes, TRUE);
                return false;
            }
            return GetOverlappedResult(file_, &Op, &Bytes, FALSE) && Bytes;
        }
        // Keep one SMB request outstanding while the demuxer consumes the AVIO
        // buffer.
        if (aheadOffset_ < 0 && !prefetch())
            return false;
        if (!ready_)
        {
            HANDLE Events[] = {token_->stop_, completed_, interrupt_.stop_};
            if (WaitForMultipleObjects(3, Events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1 ||
                !GetOverlappedResult(file_, &pending_, &ready_, FALSE) || !ready_)
            {
                cancelRead();
                return false;
            }
        }
        auto At = offset_ - aheadOffset_;
        if (At < 0 || At >= ready_)
        {
            cancelRead();
            return false;
        }
        Bytes = DWORD(qMin<qint64>(Count, ready_ - At));
        memcpy(Data, ahead_.constData() + At, Bytes);
        if (At + Bytes == ready_)
        {
            aheadOffset_ = -1;
            ready_ = 0;
        }
        return Bytes != 0;
    }
    bool VideoInput::reopen()
    {
        cancelRead();
        if (window_ || token_->Stopped() || interrupt_.Stopped())
            return false;
        HANDLE Next = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (Next == INVALID_HANDLE_VALUE)
            return false;
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(Next, &Info))
        {
            CloseHandle(Next);
            return false;
        }
        auto Size = qint64((quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow);
        // A network reconnect must not redirect this session or its readers to a
        // replacement.
        if (Size < offset_ ||
            (file_ != INVALID_HANDLE_VALUE &&
             (Size != size_ || Info.dwVolumeSerialNumber != identity_.dwVolumeSerialNumber ||
              Info.nFileIndexHigh != identity_.nFileIndexHigh || Info.nFileIndexLow != identity_.nFileIndexLow ||
              CompareFileTime(&Info.ftLastWriteTime, &identity_.ftLastWriteTime) != 0)))
        {
            CloseHandle(Next);
            return false;
        }
        {
            std::lock_guard Lock(handleMutex_);
            std::swap(Next, file_);
            identity_ = Info;
            size_ = Size;
        }
        if (Next != INVALID_HANDLE_VALUE)
            CloseHandle(Next);
        return true;
    }
    int VideoInput::read(uint8_t *Data, int Count)
    {
        if (offset_ >= size_)
            return AVERROR_EOF;
        for (int Attempt = 0; Attempt <= 3; ++Attempt)
        {
            if (token_->Stopped() || interrupt_.Stopped())
                return AVERROR_EXIT;
            if (Attempt)
            {
                int Seconds = 1 << Attempt;
                if (notify_)
                    notify_({NoticeKind::Network, {}, Seconds, Attempt, 3});
                HANDLE Cancel[] = {token_->stop_, interrupt_.stop_};
                if (WaitForMultipleObjects(2, Cancel, FALSE, Seconds * 1000) != WAIT_TIMEOUT)
                    return AVERROR_EXIT;
                if (!reopen())
                    continue;
            }
            DWORD Bytes = 0;
            if (!(disconnect_ && disconnect_(offset_)) && readBlock(Data, Count, Bytes))
            {
                if (Attempt && notify_)
                    notify_({NoticeKind::Network, {}, 0, 0, 0, false});
                // MOV demuxers may replace the original sample entry with its unprotected format.
                if (!encrypted_ && Bytes > 12)
                {
                    QByteArrayView Block(reinterpret_cast<char *>(Data), Bytes);
                    auto Index = Block.indexOf("stsd");
                    if (Index >= 0 && Index + 20 <= Bytes)
                    {
                        auto Type = Block.sliced(Index + 16, 4);
                        encrypted_ = Type == "encv" || Type == "enca";
                    }
                }
                offset_ += Bytes;
                if (readAhead_ && !local_ && aheadOffset_ < 0)
                    prefetch();
                return int(Bytes);
            }
            if (window_ || (local_ && !disconnect_))
                break;
        }
        return AVERROR(EIO);
    }
    int64_t VideoInput::seek(int64_t Offset, int Whence)
    {
        Whence &= ~AVSEEK_FORCE;
        if (Whence == AVSEEK_SIZE)
            return size_;
        if (Whence < SEEK_SET || Whence > SEEK_END || token_->Stopped())
            return AVERROR(EINVAL);
        // Duplicated handles share a file pointer. Each AVIO stream uses only
        // explicit offsets.
        qint64 Base = Whence == SEEK_CUR ? offset_ : Whence == SEEK_END ? size_ : 0;
        if (Offset > INT64_MAX - Base || Offset < -Base)
            return AVERROR(EINVAL);
        auto Actual = Base + Offset;
        if (aheadOffset_ >= 0 && (Actual < aheadOffset_ || Actual >= aheadOffset_ + ready_))
            cancelRead();
        return offset_ = Actual;
    }
    bool VideoInput::OpenWindow(VideoInput &Source)
    {
        QElapsedTimer Stage;
        Stage.start();
        window_ = true;
        local_ = Source.local_;
        {
            std::lock_guard Lock(Source.handleMutex_);
            // No pathname lookup or synchronous network open. Only the handle swap and
            // duplication are serialized, never a read, reconnect or demuxer operation.
            HANDLE Copy = nullptr;
            if (token_->Stopped() || !DuplicateHandle(GetCurrentProcess(), Source.file_, GetCurrentProcess(), &Copy, 0,
                                                      FALSE, DUPLICATE_SAME_ACCESS))
                return false;
            file_ = Copy;
            size_ = Source.size_;
        }
        return !token_->Stopped() && initDemux(Stage);
    }
    bool VideoInput::Open(const QString &Path, bool NetworkInput)
    {
        QElapsedTimer Stage;
        Stage.start();
        if (!IsMediaPath(Path))
            return false;
        path_ = storage::native::ExtendedPath(Path.toStdWString());
        local_ = !NetworkInput && !QDir::fromNativeSeparators(Path).startsWith("//") &&
                 GetDriveTypeW((Path.left(2) + "\\").toStdWString().c_str()) == DRIVE_FIXED;
        if (!reopen())
        {
            error_.detail_ = QStringLiteral("Windows %1").arg(GetLastError());
            return false;
        }
        return initDemux(Stage);
    }
    bool VideoInput::initDemux(QElapsedTimer &Stage)
    {
        if (!local_)
            ahead_.resize(512 * 1024);
        if (!size_)
        {
            error_.kind_ = FailureKind::Incomplete;
            return false;
        }
        constexpr int BufferSize = 256 * 1024;
        auto Buffer = static_cast<uint8_t *>(av_malloc(BufferSize));
        if (!Buffer)
            return false;
        io_ = avio_alloc_context(
            Buffer, BufferSize, 0, this,
            [](void *Self, uint8_t *Data, int Count) { return static_cast<VideoInput *>(Self)->read(Data, Count); },
            nullptr, [](void *Self, int64_t Offset, int Whence)
            { return static_cast<VideoInput *>(Self)->seek(Offset, Whence); });
        if (!io_)
        {
            av_free(Buffer);
            return false;
        }
        format_ = avformat_alloc_context();
        if (!format_)
            return false;
        format_->pb = io_;
        format_->flags |= AVFMT_FLAG_CUSTOM_IO;
        format_->interrupt_callback = {[](void *Token) -> int { return static_cast<Cancellation *>(Token)->Stopped(); },
                                       token_.get()};
        format_->io_open = [](AVFormatContext *, AVIOContext **, const char *, int, AVDictionary **)
        { return AVERROR(EACCES); };
        AVDictionary *Options = nullptr;
        av_dict_set(&Options, "protocol_whitelist", "file", 0);
        av_dict_set(&Options, "max_streams", "512", 0);
        if (!local_)
        {
            av_dict_set(&Options, "analyzeduration", "400000", 0);
            av_dict_set(&Options, "probesize", "1048576", 0);
        }
        result_ = avformat_open_input(&format_, nullptr, nullptr, &Options);
        av_dict_free(&Options);
        if (probe_)
            probe_->openMs_ = Stage.restart();
        if (result_ >= 0 && !encrypted_)
            result_ = avformat_find_stream_info(format_, nullptr);
        if (probe_)
            probe_->infoMs_ = Stage.elapsed();
        if (encrypted_)
        {
            error_.kind_ = FailureKind::Protected;
            return false;
        }
        if (result_ < 0)
        {
            error_ = {result_ == AVERROR(EIO) ? FailureKind::Unreadable : FailureKind::Incomplete,
                      media::AvError(result_)};
            return false;
        }
        if (!inspect())
            return false;
        // Demuxers may update parameters or grow the stream array in av_read_frame.
        // Workers use an immutable copy throughout this Open.
        streams_ = avformat_alloc_context();
        if (!streams_)
            return false;
        for (unsigned I = 0; I < format_->nb_streams; ++I)
        {
            auto In = format_->streams[I], Out = avformat_new_stream(streams_, nullptr);
            if (!Out || avcodec_parameters_copy(Out->codecpar, In->codecpar) < 0)
                return false;
            Out->time_base = In->time_base;
            av_dict_copy(&Out->metadata, In->metadata, 0);
        }
        return true;
    }
    bool CompatibleBaseLayer(const AVCodecParameters &P)
    {
        auto Data = av_packet_side_data_get(P.coded_side_data, P.nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
        if (!Data)
            return true;
        if (Data->size < sizeof(AVDOVIDecoderConfigurationRecord))
            return false;
        auto Config = reinterpret_cast<const AVDOVIDecoderConfigurationRecord *>(Data->data);
        // Profile 5 uses IPT-PQ rather than conventional YCbCr. A transfer curve alone cannot recover it.
        return Config->dv_profile != 5;
    }
    QString CodecLabel(AVCodecID Id, int Profile)
    {
        switch (Id)
        {
        case AV_CODEC_ID_H264:
            return QStringLiteral("H.264");
        case AV_CODEC_ID_HEVC:
            return QStringLiteral("HEVC");
        case AV_CODEC_ID_AV1:
            return QStringLiteral("AV1");
        case AV_CODEC_ID_VP9:
            return QStringLiteral("VP9");
        case AV_CODEC_ID_VP8:
            return QStringLiteral("VP8");
        case AV_CODEC_ID_MPEG2VIDEO:
            return QStringLiteral("MPEG-2");
        case AV_CODEC_ID_MPEG4:
            return QStringLiteral("MPEG-4");
        case AV_CODEC_ID_VC1:
            return QStringLiteral("VC-1");
        case AV_CODEC_ID_VVC:
            return QStringLiteral("VVC");
        case AV_CODEC_ID_PRORES:
            return QStringLiteral("ProRes");
        case AV_CODEC_ID_AAC:
        case AV_CODEC_ID_AAC_LATM:
            return QStringLiteral("AAC");
        case AV_CODEC_ID_EAC3:
            return QStringLiteral("E-AC-3");
        case AV_CODEC_ID_AC3:
            return QStringLiteral("AC-3");
        case AV_CODEC_ID_DTS:
            if (Profile == AV_PROFILE_DTS_HD_HRA || Profile == AV_PROFILE_DTS_HD_MA ||
                Profile == AV_PROFILE_DTS_HD_MA_X || Profile == AV_PROFILE_DTS_HD_MA_X_IMAX)
                return QStringLiteral("DTS-HD");
            return QStringLiteral("DTS");
        case AV_CODEC_ID_TRUEHD:
            return QStringLiteral("TrueHD");
        case AV_CODEC_ID_FLAC:
            return QStringLiteral("FLAC");
        case AV_CODEC_ID_OPUS:
            return QStringLiteral("Opus");
        case AV_CODEC_ID_VORBIS:
            return QStringLiteral("Vorbis");
        case AV_CODEC_ID_MP3:
            return QStringLiteral("MP3");
        case AV_CODEC_ID_SRT:
        case AV_CODEC_ID_SUBRIP:
            return QStringLiteral("SRT");
        case AV_CODEC_ID_ASS:
            return QStringLiteral("ASS");
        case AV_CODEC_ID_SSA:
            return QStringLiteral("SSA");
        case AV_CODEC_ID_WEBVTT:
            return QStringLiteral("VTT");
        case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
            return QStringLiteral("PGS");
        case AV_CODEC_ID_DVD_SUBTITLE:
            return QStringLiteral("VobSub");
        case AV_CODEC_ID_DVB_SUBTITLE:
            return QStringLiteral("DVB");
        case AV_CODEC_ID_MOV_TEXT:
            return QStringLiteral("TX3G");
        default:
            const auto Name = QString::fromLatin1(avcodec_get_name(Id));
            return Name.startsWith("pcm_") ? QStringLiteral("PCM") : Name.toUpper();
        }
    }

    QString ChannelLabel(const AVChannelLayout &Layout)
    {
        if (Layout.nb_channels <= 0)
            return {};
        // Matroska PCM often carries only the channel count. Mono and stereo have
        // conventional defaults, while a larger count alone cannot identify e.g. 5.1.
        if (Layout.order == AV_CHANNEL_ORDER_UNSPEC && Layout.nb_channels <= 2)
            return Layout.nb_channels == 1 ? QObject::tr("모노") : QObject::tr("스테레오");
        char Buffer[128]{};
        int Length = av_channel_layout_describe(&Layout, Buffer, sizeof(Buffer));
        if (Length > 0 && Length < int(sizeof(Buffer)))
        {
            auto Name = QString::fromLatin1(Buffer).section('(', 0, 0);
            if (Name == "mono")
                return QObject::tr("모노");
            if (Name == "stereo")
                return QObject::tr("스테레오");
            // Keep numeric layouts, including height speakers, without the speaker placement suffix.
            if (Name.contains('.') && std::ranges::all_of(Name, [](QChar C) { return C.isDigit() || C == '.'; }))
                return Name;
        }
        return QObject::tr("%1채널").arg(Layout.nb_channels);
    }

    bool VideoInput::inspect()
    {
        start_ = format_->start_time == AV_NOPTS_VALUE ? 0 : format_->start_time;
        info_.container_ = QString::fromLatin1(format_->iformat->name).section(',', 0, 0);
        info_.bitRate_ = qMax<int64_t>(0, format_->bit_rate);
        if (format_->duration > 0)
            info_.durationMs_ = qMin(MaxTimeMs, milliseconds(format_->duration, AV_TIME_BASE_Q));
        for (unsigned I = 0; I < format_->nb_streams; ++I)
        {
            auto S = Stream(I);
            auto P = S->codecpar;
            if (encrypted(P))
            {
                error_.kind_ = FailureKind::Protected;
                return false;
            }
            QString Language = tag(S->metadata, "language"), Title = tag(S->metadata, "title");
            bool Default = S->disposition & AV_DISPOSITION_DEFAULT;
            if (P->codec_type == AVMEDIA_TYPE_AUDIO && info_.audio_.size() < 256)
            {
                info_.audio_.append({int(I), Language, CodecLabel(P->codec_id, P->profile), ChannelLabel(P->ch_layout),
                                     Title, Default});
            }
            if (P->codec_type == AVMEDIA_TYPE_SUBTITLE && info_.subtitles_.size() < 256)
            {
                auto Desc = avcodec_descriptor_get(P->codec_id);
                info_.subtitles_.append({int(I),
                                         Language,
                                         CodecLabel(P->codec_id, P->profile),
                                         Title,
                                         {},
                                         bool(Desc && (Desc->props & AV_CODEC_PROP_BITMAP_SUB)),
                                         Default,
                                         bool(S->disposition & AV_DISPOSITION_FORCED)});
            }
            if (P->codec_type == AVMEDIA_TYPE_VIDEO && !(S->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
                (video_ < 0 || Default))
                video_ = int(I);
        }
        if (video_ < 0)
        {
            error_.kind_ = FailureKind::Unsupported;
            return false;
        }
        auto S = Stream(video_);
        auto P = S->codecpar;
        if (!CompatibleBaseLayer(*P))
        {
            error_ = {FailureKind::Unsupported, QStringLiteral("Dolby Vision")};
            return false;
        }
        info_.size_ = {P->width, P->height};
        if (info_.size_.isEmpty() ||
            av_image_check_size2(P->width, P->height, 67108864, AV_PIX_FMT_NONE, 0, nullptr) < 0)
        {
            error_.kind_ = FailureKind::Unsupported;
            return false;
        }
        if (info_.container_ == "matroska" && start_ > 0 && info_.durationMs_ > start_ / 1000)
            info_.durationMs_ -= start_ / 1000;
        if (S->duration > 0 && (format_->nb_streams == 1 || info_.durationMs_ == 0))
            info_.durationMs_ = qMin(MaxTimeMs, milliseconds(S->duration, S->time_base));
        info_.codec_ = CodecLabel(P->codec_id, P->profile);
        if (auto Desc = av_pix_fmt_desc_get(AVPixelFormat(P->format)))
            info_.bitDepth_ = Desc->comp[0].depth;
        auto Rate = av_guess_frame_rate(format_, S, nullptr);
        if (Rate.den)
            info_.fps_ = qBound(0., av_q2d(Rate), 10000.);
        auto Sar = av_guess_sample_aspect_ratio(format_, S, nullptr);
        info_.aspect_ = qMin(1000., double(P->width) / P->height * (Sar.num > 0 && Sar.den > 0 ? av_q2d(Sar) : 1.));
        if (auto Side = av_packet_side_data_get(P->coded_side_data, P->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
            Side && Side->size >= 9 * sizeof(int32_t))
        {
            double Rotation = -av_display_rotation_get(reinterpret_cast<const int32_t *>(Side->data));
            if (std::isfinite(Rotation))
                info_.rotation_ = ((qRound(Rotation / 90) + 4) % 4) * 90;
        }
        info_.transfer_ = P->color_trc == AVCOL_TRC_SMPTE2084      ? Transfer::PQ
                          : P->color_trc == AVCOL_TRC_ARIB_STD_B67 ? Transfer::HLG
                                                                   : Transfer::SDR;
        info_.interlaced_ = P->field_order != AV_FIELD_UNKNOWN && P->field_order != AV_FIELD_PROGRESSIVE;
        for (unsigned I = 0; I < qMin(4096u, format_->nb_chapters); ++I)
        {
            auto C = format_->chapters[I];
            info_.chapters_.append({qBound<qint64>(0, milliseconds(C->start, C->time_base) - start_ / 1000, MaxTimeMs),
                                    tag(C->metadata, "title")});
        }
        return true;
    }
    SubtitleStream VideoInput::Subtitle(int Index) const
    {
        auto P = Stream(Index)->codecpar;
        SubtitleStream Result;
        Result.codecId_ = P->codec_id;
        Result.extradata_ = QByteArray(reinterpret_cast<char *>(P->extradata), P->extradata_size);
        Result.canvas_ = {P->width, P->height};
        Result.local_ = local_;
        for (unsigned I = 0; I < streams_->nb_streams; ++I)
        {
            auto A = Stream(I)->codecpar;
            if (A->codec_type == AVMEDIA_TYPE_ATTACHMENT &&
                (A->codec_id == AV_CODEC_ID_TTF || A->codec_id == AV_CODEC_ID_OTF))
                Result.fonts_.append({tag(Stream(I)->metadata, "filename"),
                                      QByteArray(reinterpret_cast<char *>(A->extradata), A->extradata_size)});
        }
        return Result;
    }
    bool VideoInput::Seek(qint64 Ms)
    {
        io_->error = io_->eof_reached = 0;
        // MPEG-TS seeks by packet timestamps without a random-access index. The first
        // decodable picture may otherwise be the next GOP, well past the requested frame.
        if (info_.container_ == "mpegts" || info_.container_ == "mpeg")
        {
            Ms = qMax<qint64>(0, Ms - 2000);
            if (!Ms && av_seek_frame(format_, -1, 0, AVSEEK_FLAG_BYTE) >= 0)
            {
                result_ = 0;
                return true;
            }
        }
        auto Time = av_rescale_q(start_ + Ms * 1000, AV_TIME_BASE_Q, Stream(video_)->time_base);
        result_ = av_seek_frame(format_, video_, Time, AVSEEK_FLAG_BACKWARD);
        return result_ >= 0;
    }
    qint64 VideoInput::Ms(int StreamIndex, int64_t Timestamp) const
    {
        return milliseconds(Timestamp, Stream(StreamIndex)->time_base) - start_ / 1000;
    }
    Packet VideoInput::Read()
    {
        Packet P(av_packet_alloc());
        result_ = P ? av_read_frame(format_, P.get()) : AVERROR(ENOMEM);
        if (result_ == AVERROR_EOF && io_->error < 0 && io_->error != AVERROR_EOF)
            result_ = io_->error;
        if (result_ < 0)
            return {};
        if (av_packet_get_side_data(P.get(), AV_PKT_DATA_ENCRYPTION_INFO, nullptr))
        {
            error_.kind_ = FailureKind::Protected;
            result_ = AVERROR(EACCES);
            return {};
        }
        return P;
    }
    Decoder VideoInput::Decode(int Index, AVBufferRef *Hardware) const
    {
        auto S = Stream(Index);
        auto P = S->codecpar;
        auto Codec = Hardware && P->codec_id == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("av1")
                                                                : avcodec_find_decoder(P->codec_id);
        if (!Codec)
            return {};
        Decoder D(avcodec_alloc_context3(Codec));
        if (!D || avcodec_parameters_to_context(D.get(), P) < 0)
            return {};
        D->pkt_timebase = S->time_base;
        D->max_pixels = 67108864;
        D->thread_count = Hardware ? 1 : 4;
        if (Hardware)
        {
            D->get_format = chooseHardware;
            D->hw_device_ctx = av_buffer_ref(Hardware);
            D->extra_hw_frames = 8;
        }
        if (avcodec_open2(D.get(), Codec, nullptr) < 0)
            return {};
        return D;
    }
    bool FieldFilter::Push(AVFrame *Input, qint64 Pts, qint64 Duration, std::deque<Picture> &Output)
    {
        if (Input && (!graph_ || size_ != QSize(Input->width, Input->height) || format_ != Input->format))
        {
            graph_.reset(avfilter_graph_alloc());
            if (!graph_)
                return false;
            size_ = {Input->width, Input->height};
            format_ = Input->format;
            graph_->nb_threads = 3;
            auto Args = QString("video_size=%1x%2:pix_fmt=%3:time_base=1/1000:pixel_aspect=1/1")
                            .arg(Input->width)
                            .arg(Input->height)
                            .arg(format_)
                            .toLatin1();
            AVFilterContext *Filter = nullptr;
            auto Create = [&](AVFilterContext **FilterCtx, const char *Name, const char *Params)
            {
                auto Type = avfilter_get_by_name(Name);
                return Type && avfilter_graph_create_filter(FilterCtx, Type, Name, Params, nullptr, graph_.get()) >= 0;
            };
            if (!Create(&source_, "buffer", Args.constData()) ||
                !Create(&Filter, "bwdif", "mode=send_field:parity=auto") || !Create(&sink_, "buffersink", nullptr) ||
                avfilter_link(source_, 0, Filter, 0) < 0 || avfilter_link(Filter, 0, sink_, 0) < 0 ||
                avfilter_graph_config(graph_.get(), nullptr) < 0)
                return false;
        }
        if (!graph_)
            return true;
        if (Input)
        {
            Input->pts = Pts;
            Input->duration = Duration;
            fieldDuration_ = qMax<qint64>(1, (Duration + 1) / 2);
        }
        if (av_buffersrc_add_frame_flags(source_, Input, AV_BUFFERSRC_FLAG_KEEP_REF) < 0)
            return false;
        for (;;)
        {
            Frame F(av_frame_alloc());
            int Code = av_buffersink_get_frame(sink_, F.get());
            if (Code == AVERROR(EAGAIN))
                return true;
            if (Code == AVERROR_EOF)
            {
                graph_.reset();
                return true;
            }
            if (Code < 0)
                return false;
            auto Time = milliseconds(F->pts, av_buffersink_get_time_base(sink_));
            Output.push_back({std::move(F), Time, fieldDuration_});
        }
    }
    bool VideoDecoder::Start(AVBufferRef *Hardware)
    {
        hardware_ = Hardware != nullptr;
        codec_ = file_.Decode(file_.video_, Hardware);
        if (codec_ && Hardware)
            codec_->opaque = &formatError_;
        return bool(codec_);
    }
    void VideoDecoder::Reset(qint64 Position)
    {
        next_ = Position;
        damaged_ = formatError_ = false;
        firstError_.reset();
        fields_ = {};
        frames_.clear();
        avcodec_flush_buffers(codec_.get());
    }
    bool VideoDecoder::Push(AVPacket *Packet, bool Skip)
    {
        codec_->skip_frame = Skip ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
        auto Recover = [&](int Code)
        {
            if (formatError_ || Code != AVERROR_INVALIDDATA)
                return false;
            if (!firstError_)
                firstError_ = next_;
            return true;
        };
        if (firstError_ && Packet)
        {
            auto Time = Packet->dts == AV_NOPTS_VALUE ? Packet->pts : Packet->dts;
            if (Time != AV_NOPTS_VALUE && file_.Ms(file_.video_, Time) - *firstError_ >= 5000)
            {
                damaged_ = true;
                return false;
            }
        }
        auto Sent = avcodec_send_packet(codec_.get(), Packet);
        if (Sent < 0)
            return Recover(Sent);
        for (;;)
        {
            Frame F(av_frame_alloc());
            int Code = avcodec_receive_frame(codec_.get(), F.get());
            if (Code == AVERROR_EOF)
                return fields_.Push(nullptr, 0, 0, frames_);
            if (Code == AVERROR(EAGAIN))
                return true;
            if (Code < 0)
                return Recover(Code);
            firstError_.reset();
            if (hardware_ && F->format != AV_PIX_FMT_D3D11)
                return false;
            qint64 Pts =
                F->best_effort_timestamp == AV_NOPTS_VALUE ? next_ : file_.Ms(file_.video_, F->best_effort_timestamp);
            qint64 Duration = F->duration > 0 ? milliseconds(F->duration, file_.Stream(file_.video_)->time_base)
                                              : qRound64(1000. / qMax(1., file_.info_.fps_));
            next_ = Pts + qMax<qint64>(1, Duration);
            if (!(F->flags & AV_FRAME_FLAG_INTERLACED))
            {
                if (!fields_.Push(nullptr, 0, 0, frames_))
                    return false;
                frames_.push_back({std::move(F), Pts, Duration});
            }
            else if (hardware_)
            {
                Frame Second(av_frame_clone(F.get()));
                if (!Second)
                    return false;
                auto Half = qMax<qint64>(1, (Duration + 1) / 2);
                frames_.push_back({std::move(F), Pts, Half, 0});
                frames_.push_back({std::move(Second), Pts + Half, qMax<qint64>(1, Duration - Half), 1});
            }
            else if (!fields_.Push(F.get(), Pts, Duration, frames_))
                return false;
        }
    }
    bool Selection::Take(std::deque<Picture> &Frames, bool End)
    {
        while (!Frames.empty())
        {
            auto &Front = Frames.front();
            if (current_.frame_ && Front.pts_ > target_)
                return true;
            current_ = std::move(Front);
            Frames.pop_front();
            if (fast_ || current_.pts_ >= target_)
                return true;
        }
        return End && current_.frame_;
    }
} // namespace hc::video
