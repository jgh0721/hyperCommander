#pragma once

#include <QDateTime>
#include <QHash>
#include <QStringList>
#include <QUuid>
#include <optional>
#include <variant>

namespace hc::meta
{
    // Protocol and C ABI are negotiated independently. A peer must advertise
    // this exact protocol before accepting a v1 result or provider descriptor.
    inline constexpr int Protocol = 1;
    namespace limits
    {
        inline constexpr int Files = 32, ResponseBytes = 900 * 1024, Fields = 2000, PreviewBytes = 4096;
        inline constexpr int Pixels = 40000000, FileMs = 5000, CancelMs = 1000;
        inline constexpr int DictionaryKeyBytes = 200, DictionaryKeys = 20000;
        inline constexpr qint64 HostBytes = 512LL << 20, IndexReadBytes = 8LL << 20;
    }

    // Stable wire/database ordinals. Only Hit + absent requested field means empty.
    enum class IdSource { Ntfs128 = 0, Refs128 = 1, Index64 = 2, PathOnly = 3 };
    enum class ReadState { Hit = 0, Miss, Stale, Denied, Offline, Unsupported, Error };
    enum class Type { Text = 0, Integer, Real, DateTime, Binary };
    namespace error
    {
        inline constexpr auto Timeout = "tag-read-timeout", Crash = "tag-host-crash", Cancelled = "tag-cancelled";
        inline constexpr auto Invalid = "tag-invalid", Limit = "tag-limit", Version = "tag-version";
        inline constexpr auto Missing = "tag-exiftool-missing", Changed = "tag-write-changed", Verify = "tag-write-verify";
        inline constexpr auto HardLink = "tag-write-held-hardlink", Nas = "tag-write-held-nas";
    }

    struct Revision
    {
        qint64 size_ = 0, mtime_ = 0, ctime_ = 0; // bytes, FILETIME ticks, FILE_BASIC_INFO.ChangeTime
        bool operator==(const Revision&) const = default;
    };

    struct FileKey
    {
        QUuid volumeGuid_;
        quint64 volumeSerial_ = 0;
        QByteArray fileId_; // opaque bytes in native order, never a JSON number
        IdSource idSource_ = IdSource::PathOnly;
        QString path_; // one alias per key, normalized UNC for network paths
        Revision rev_;
        std::optional<Revision> sidecarRev_;
        bool operator==(const FileKey&) const = default;

        bool IsValid() const
        {
            if (path_.isEmpty() || path_.contains(QChar::Null) || rev_.size_ < 0
                || (sidecarRev_ && sidecarRev_->size_ < 0)) return false;
            switch (idSource_) {
            case IdSource::Ntfs128:
            case IdSource::Refs128: return fileId_.size() == 16;
            case IdSource::Index64: return fileId_.size() == 8;
            case IdSource::PathOnly: return fileId_.isEmpty();
            }
            return false;
        }
    };

    struct BinaryRef
    {
        QString id_, mime_; // opaque, valid only in this host epoch
        qint64 size_ = 0;
        QByteArray sha256_;
        bool operator==(const BinaryRef&) const = default;
    };
    struct TagValue
    {
        std::variant<QString, qint64, double, QDateTime, BinaryRef> value_;
        bool truncated_ = false; // preview only, never a writable replacement
        bool operator==(const TagValue&) const = default;
    };
    struct RawKey
    {
        QString scheme_, namespace_, name_;
        int target_ = 0, repeat_ = 0; // separate from the display name and dictionary ID
        bool operator==(const RawKey&) const = default;
    };
    struct FieldScope
    {
        QStringList fields_;
        bool raw_ = false, art256_ = false;
    };
    struct ReadResult
    {
        ReadState state_ = ReadState::Miss;
        FileKey key_;
        quint64 generation_ = 0;
        QHash<QString, QList<TagValue>> fields_; // ordered repeats, no null sentinel
        QString errorCode_; // unknown codes survive forwarding, never imply success
        bool truncated_ = false;
        bool operator==(const ReadResult&) const = default;
    };
    struct Change
    {
        QString key_;
        Type type_ = Type::Text;
        QList<TagValue> before_;
        QList<TagValue> values_; // empty list deletes, one empty string sets
        std::optional<RawKey> raw_;
    };
    struct ChangeSet
    {
        FileKey expected_;
        QList<Change> changes_;
    };
    struct ProviderField
    {
        QString field_;
        Type type_ = Type::Text;
        int cost_ = 0, lifetime_ = 0;
        bool writable_ = false;
    };
    struct ProviderDescriptor
    {
        QString id_;
        int version_ = 1, priority_ = 0;
        QStringList exts_;
        QList<ProviderField> fields_;
    };
}
