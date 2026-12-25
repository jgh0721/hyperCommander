#pragma once
#include <QCborMap>
#include <QCborArray>
#include <optional>
#include "commonLibs/storage/storage.hpp"

namespace hc::remote
{
    // HCR1 + BE u16 major/minor/kind/flags, u32 length, u64 request/stream/seq.
    // Data is raw. All other bodies are definite, shortest CBOR maps, increasing
    // unsigned keys. V1 accepts signed 64-bit values. Zero ids are connection-wide.
    constexpr quint32 HeaderSize = 40, MaxBody = 1048576, MaxData = 262144, MaxPath = 32768, MaxText = 4096,
                      MaxSecret = 8192, FileWindow = 4194304, TotalWindow = 33554432;
    enum class Kind : quint16
    {
        Hello = 1,
        Welcome,
        Request,
        Response,
        Error,
        Open,
        Data,
        Credit,
        End,
        Event,
        Cancel,
        Prompt,
        Answer,
        Ping,
        Pong,
        Draining
    };
    struct Frame
    {
        Kind kind_;
        quint64 request_ = 0, stream_ = 0, seq_ = 0;
        QByteArray body_;
        ~Frame()
        {
            if (kind_ == Kind::Answer && body_.isDetached())
                Wipe(body_);
        }
        static void Wipe(QByteArray &Buffer)
        {
            volatile char *P = Buffer.data();
            for (qsizetype I = 0; I < Buffer.size(); ++I)
                P[I] = 0;
            Buffer.clear();
        }
        bool Final() const { return kind_ == Kind::Response || kind_ == Kind::Error; }
        QCborMap Fields() const;
    };
    QByteArray Encode(const QCborMap &Fields);
    std::optional<QCborMap> Decode(const QByteArray &Body);
    QByteArray Pack(const Frame &Value);
    class Decoder
    {
      public:
        ~Decoder() { Frame::Wipe(buffer_); }
        bool Feed(QByteArrayView Bytes, QList<Frame> &Output);
        bool Complete() const { return !failed_ && buffer_.isEmpty(); }

      private:
        QByteArray buffer_;
        bool failed_ = false;
    };
    struct Offer
    {
        QString product_, role_, instance_;
        QStringList features_, required_;
        quint32 frame_ = MaxBody, window_ = FileWindow;
        int major_ = 1, minMinor_ = 0, maxMinor_ = 0;
        QCborMap Fields() const;
        static std::optional<Offer> Parse(const QCborMap &Fields);
    };
    std::optional<Offer> Negotiate(const Offer &Local, const Offer &Peer);
    QStringList Features();
    struct Error
    {
        storage::ErrorCategory category_ = storage::ErrorCategory::Unavailable;
        QString code_;
        bool retryable_ = false;
        QString action_;
        qint64 native_ = 0;
        QCborMap Fields() const;
        static std::optional<Error> Parse(const QCborMap &Fields);
    };
} // namespace hc::remote
