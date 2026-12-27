#pragma once
#include "subtitleText.hpp"
struct AVCodecContext;
namespace hc::video::subtitle
{
    std::unique_ptr<ISubtitleRenderer> WithCacheBudget(qint64 Bytes);
    struct VobIndex
    {
        QByteArray header_;
        QStringList languages_;
        QSize size_;
        QList<SubtitlePacket> packets_;
    };
    VobIndex VobSub(const QString &Path, const QByteArray &Index, const QString &Language, bool Inspect);
    class Decoder
    {
      public:
        Decoder() = default;
        Decoder(const Decoder &) = delete;
        ~Decoder();
        bool Open(const SubtitleStream &Stream);
        void Flush();
        std::optional<Cue> Decode(const SubtitlePacket &Packet);

      private:
        AVCodecContext *context_ = nullptr;
    };
    QList<SubtitleLayer> ScaleImages(const Cue &C, QSize Size, const SubtitleStyle &Style, bool Secondary);
} // namespace hc::video::subtitle
