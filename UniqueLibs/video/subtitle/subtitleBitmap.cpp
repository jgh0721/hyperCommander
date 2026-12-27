#include "stdafx.h"
#include "subtitleBitmap.hpp"
/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
extern "C"
{
#include <libavcodec/avcodec.h>
}
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video::subtitle
{
    namespace
    {
        // VobSub index points at MPEG-PS packs. Collect only this language's PRIVATE_STREAM_1 fragments.
        QByteArray dvdPacket(SidecarFile &File, qint64 Pos, int Index, qint64 &Remaining)
        {
            QByteArray Packet;
            for (int I = 0; I < 128; ++I)
            {
                if (File.Cancelled() || Remaining < 2048 || Pos >= File.Size())
                    return {};
                Remaining -= 2048;
                const auto Pack = File.Chunk(Pos, 2048);
                Pos += Pack.size();
                if (Pack.size() < 14 || !Pack.startsWith(QByteArrayView("\0\0\1\xba", 4)))
                    return {};
                int Off = 14 + (Pack.at(13) & 7);
                while (Off + 9 <= Pack.size() && !memcmp(Pack.constData() + Off, "\0\0\1", 3))
                {
                    const auto *B = reinterpret_cast<const uchar *>(Pack.constData() + Off);
                    int Len = 6 + qFromBigEndian<quint16>(B + 4);
                    if (Off + Len > Pack.size())
                        return {};
                    int Skip = 9 + B[8];
                    if (B[3] == 0xbd && Skip < Len && B[Skip] == 0x20 + Index)
                    {
                        Packet.append(Pack.constData() + Off + Skip + 1, Len - Skip - 1);
                        if (Packet.size() >= 2)
                        {
                            const auto Need = qFromBigEndian<quint16>(Packet.constData());
                            if (Packet.size() >= Need)
                                return Packet.left(Need);
                        }
                    }
                    Off += Len;
                }
            }
            return {};
        }
    } // namespace

    VobIndex VobSub(const QString &Path, const QByteArray &Index, const QString &Selector, bool Inspect)
    {
        VobIndex Result;
        SidecarFile File(Path.left(Path.lastIndexOf('.')) + ".sub");
        if (File.Size() <= 0)
            return {};
        static const QRegularExpression Id(R"(^id:\s*([\w-]+),\s*index:\s*(\d+))");
        static const QRegularExpression Size(R"(^size:\s*(\d+)x(\d+))");
        static const QRegularExpression Stamp(
            R"(^timestamp:\s*(\d{1,4}):([0-5]\d):([0-5]\d):(\d{3}),\s*filepos:\s*([0-9a-f]+))");
        int Selected = -1;
        // Charge even invalid offsets and packs that never contain a matching stream.
        int Attempts = 0;
        qint64 Remaining = 128 * 1024 * 1024;
        const QString Text = QString::fromLatin1(Index);
        for (auto Raw : QStringView(Text).tokenize(u'\n'))
        {
            if (File.Cancelled())
                return {};
            auto Line = Raw.trimmed().left(512).toString().toLower();
            if (Line.startsWith("size:") || Line.startsWith("palette:"))
            {
                Result.header_ += Line.toLatin1() + "\n";
                const auto M = Size.match(Line);
                if (M.hasMatch())
                    Result.size_ = {M.capturedView(1).toInt(), M.capturedView(2).toInt()};
            }
            else if (auto M = Id.match(Line); M.hasMatch())
            {
                auto Code = Language(M.captured(1));
                if (Result.languages_.size() >= 32)
                    break;
                Result.languages_ += Code;
                Selected = Code == (Selector.isEmpty() ? Result.languages_.first() : Language(Selector))
                               ? M.capturedView(2).toInt()
                               : -1;
            }
            else if (!Inspect && Selected >= 0 && Selected < 32)
            {
                const auto T = Stamp.match(Line);
                if (!T.hasMatch())
                    continue;
                if (++Attempts > MaxCues || !Remaining)
                    return {};
                bool Ok = false;
                const auto Pos = T.capturedView(5).toLongLong(&Ok, 16);
                if (!Ok)
                    continue;
                auto Packet = dvdPacket(File, Pos, Selected, Remaining);
                if (Packet.isEmpty())
                    continue;
                const auto Time = ((T.capturedView(1).toLongLong() * 60 + T.capturedView(2).toInt()) * 60 +
                                   T.capturedView(3).toInt()) *
                                      1000 +
                                  T.capturedView(4).toInt();
                Result.packets_.append({Time, 0, std::move(Packet)});
            }
        }
        if (File.Cancelled())
            return {};
        return Result;
    }

    Decoder::~Decoder()
    {
        avcodec_free_context(&context_);
    }
    bool Decoder::Open(const SubtitleStream &Stream)
    {
        avcodec_free_context(&context_);
        const auto *Codec = avcodec_find_decoder(AVCodecID(Stream.codecId_));
        if (!Codec || Codec->type != AVMEDIA_TYPE_SUBTITLE || Stream.extradata_.size() > MaxBytes)
            return false;
        context_ = avcodec_alloc_context3(Codec);
        if (!context_)
            return false;
        context_->pkt_timebase = {1, 1000};
        context_->max_pixels = 33554432;
        if (!Stream.canvas_.isEmpty())
        {
            context_->width = Stream.canvas_.width();
            context_->height = Stream.canvas_.height();
        }
        if (!Stream.extradata_.isEmpty())
        {
            context_->extradata_size = int(Stream.extradata_.size());
            context_->extradata =
                static_cast<uint8_t *>(av_mallocz(context_->extradata_size + AV_INPUT_BUFFER_PADDING_SIZE));
            if (!context_->extradata)
                return false;
            memcpy(context_->extradata, Stream.extradata_.constData(), context_->extradata_size);
        }
        return avcodec_open2(context_, Codec, nullptr) >= 0;
    }
    void Decoder::Flush()
    {
        if (context_)
            avcodec_flush_buffers(context_);
    }

    std::optional<Cue> Decoder::Decode(const SubtitlePacket &Packet)
    {
        if (!context_ || Packet.data_.isEmpty() || Packet.data_.size() > MaxBytes)
            return {};
        auto *Av = av_packet_alloc();
        if (!Av)
            return {};
        AVSubtitle Sub{};
        auto Guard = qScopeGuard([&] {
            av_packet_free(&Av);
            avsubtitle_free(&Sub);
        });
        if (av_new_packet(Av, int(Packet.data_.size())) < 0)
            return {};
        memcpy(Av->data, Packet.data_.constData(), Av->size);
        Av->pts = Packet.startMs_;
        Av->duration = Packet.durationMs_;
        int Got = 0;
        if (avcodec_decode_subtitle2(context_, &Sub, &Got, Av) < 0 || !Got)
            return {};

        Cue C;
        C.start_ = Packet.startMs_ + Sub.start_display_time;
        const auto Stop = Sub.end_display_time;
        C.untilNext_ = (!Stop || Stop == UINT32_MAX) && !Packet.durationMs_;
        C.end_ = C.untilNext_ ? MaxTimeMs : Packet.startMs_ + (Stop && Stop != UINT32_MAX ? Stop : Packet.durationMs_);
        C.canvas_ = {context_->width, context_->height};
        if (C.canvas_.isEmpty())
            C.canvas_ = context_->codec_id == AV_CODEC_ID_HDMV_PGS_SUBTITLE ? QSize(1920, 1080) : QSize(720, 576);
        qint64 Area = 0;
        for (unsigned I = 0; I < Sub.num_rects; ++I)
        {
            const auto &R = *Sub.rects[I];
            if (R.type != SUBTITLE_BITMAP || !R.data[0] || !R.data[1] || R.w <= 0 || R.h <= 0 || R.linesize[0] < R.w ||
                R.nb_colors <= 0 || R.nb_colors > 256)
                continue;
            Area += qint64(R.w) * R.h;
            if (Area > 16777216)
                return {};
            // FFmpeg has already expanded the YCbCr range into native-endian ARGB. Keep the index plane until scaling.
            QImage Img(R.w, R.h, QImage::Format_Indexed8);
            if (Img.isNull())
                return {};
            QList<QRgb> Table(256, 0);
            memcpy(Table.data(), R.data[1], R.nb_colors * sizeof(QRgb));
            Img.setColorTable(Table);
            for (int Y = 0; Y < R.h; ++Y)
                memcpy(Img.scanLine(Y), R.data[0] + Y * R.linesize[0], R.w);
            C.images_.append({{R.x, R.y}, std::move(Img)});
        }
        // An empty PGS display set clears the preceding open-ended picture.
        return C;
    }

    QList<SubtitleLayer> ScaleImages(const Cue &C, QSize Size, const SubtitleStyle &Style, bool Secondary)
    {
        QList<SubtitleLayer> Result;
        if (C.canvas_.isEmpty())
            return {};
        const double Sx = double(Size.width()) / C.canvas_.width(), Sy = double(Size.height()) / C.canvas_.height();
        // Bitmap tracks use the original integer style scale, independent of text sizing.
        const auto Zoom = qRound(Style.size_) / 56. * (Secondary ? .75 : 1.);
        for (const auto &L : C.images_)
        {
            const auto &Image = L.pixels_;
            auto W = qBound(1, qRound(Image.width() * Sx * Zoom), Size.width());
            auto H = qBound(1, qRound(Image.height() * Sy * Zoom), Size.height());
            auto X = qRound((L.origin_.x() + Image.width() * .5) * Sx - W * .5);
            auto Y = qRound((L.origin_.y() + Image.height()) * Sy - H - (qRound(Style.bottom_) - 65) * Size.height() / 1080.);
            auto Pixels = Image.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                              .scaled(W, H, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            Result.append({{qBound(0, X, Size.width() - W), qBound(0, Y, Size.height() - H)}, Pixels});
        }
        return Result;
    }
} // namespace hc::video::subtitle
