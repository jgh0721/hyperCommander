#pragma once

#include "../byteSource.hpp"
#include "../tagSchema.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include <QDeadlineTimer>
#include <QtEndian>

namespace hc::tag
{
    class Input final : public IByteSource
    {
    public:
        explicit Input(const HcTagSource& Source, bool Sparse)
            : source_(Source), size_(Source.length(Source.context)), block_(Sparse ? 4096 : 65536) {}
        qint64 Size() const override { return size_; }
        int LastError() const override { return error_; }
        qint64 ReadAt(qint64 Offset, char* Buffer, qint64 Length) override;
        QByteArray Bytes(qint64 Offset, qint64 Count);
        int Status();
        void SetFooterOnly() { footerOnly_ = true; }
        bool FooterOnly() const { return footerOnly_; }
        // Diagnostics are restricted to internal categories and numeric library
        // codes. Never forward provider messages (they can contain user data).
        bool Reject(const QByteArray& Code)
        {
#ifdef HC_TAG_METRICS
            reason_ = Code;
#else
            Q_UNUSED(Code);
#endif
            return false;
        }
#ifdef HC_TAG_METRICS
        template<class F>
        bool Measure(const char* Id, F Read)
        {
            if (source_.size != sizeof(HcTagMeasuredSource)) return Read();
            const auto* Measured = reinterpret_cast<const HcTagMeasuredSource*>(&source_);
            const auto Start = std::chrono::steady_clock::now();
            const auto Bytes = remaining_;
            const int Calls = logical_, Io = requests_;
            reason_.clear();
            const auto Ok = Read();
            if (Measured->observe) Measured->observe(source_.context,Id,Bytes-remaining_,logical_-Calls,
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-Start).count(),requests_-Io,reason_.constData());
            return Ok;
        }
#endif
        const HcTagMediaSource* Media() const
        {
            return source_.size >= sizeof(HcTagMediaSource) ? reinterpret_cast<const HcTagMediaSource*>(&source_) : nullptr;
        }
        int Picture(const QByteArray& Mime, const QByteArray& Data);
        int Fail(int Code = HC_TAG_ERROR) { if (!error_) error_ = Code; return error_; }
    private:
#ifdef HC_TAG_METRICS
        QByteArray reason_;
#endif
        const HcTagSource& source_;
        qint64 size_, remaining_ = meta::limits::IndexReadBytes;
        // WIC probes PNG chunk headers about 8 KiB apart. Keep the small
        // probes sparse instead of pulling IDAT payload into the cache.
        const qint64 block_;
        bool footerOnly_ = false;
        QHash<qint64,QByteArray> blocks_;
        int error_ = 0, requests_ = 0, logical_ = 0;
        QDeadlineTimer deadline_{meta::limits::FileMs};
    };

    struct Fields {
        QJsonObject values_;
        bool truncated_ = false;
        int count_ = 0;
        void Add(const QString& Key, meta::TagValue Value, bool Repeat = false);
        void Text(const QString& Key, const QString& Value, bool Repeat = false);
        void Raw(const QString& Scheme, const QString& Name, const QString& Value,
            const QString& Group = {}, int Target = 0);
        bool Dimensions(qint64 Width, qint64 Height, Input& Source);
    };

    struct Movie { qint64 begin_ = 0, end_ = 0; };
    Movie MovieBox(Input& Source);
    using Reader = bool (*)(Input&, const QString&, Fields&);
    bool AudioTagLib(Input&, const QString&, Fields&);
    bool ImageWic(Input&, const QString&, Fields&);
    bool ImageTinyExif(Input&, const QString&, Fields&);
    bool ImageHeif(Input&, const QString&, Fields&);
    bool RawLibRaw(Input&, const QString&, Fields&);
    bool VideoMediaInfo(Input&, const QString&, Fields&);
    bool XmpSidecar(Input&, const QString&, Fields&);
    bool Xmp(const QByteArray&, Fields&);
    void Exif(QByteArray, Fields&);
    QString Detect(Input&, const QString&);
    QJsonArray Descriptors(const QString& Format = {});
    bool Collect(Input&, const QString&, Fields&);
}
