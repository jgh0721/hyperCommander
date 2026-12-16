#pragma once
#include "commonLibs/meta/journalStore.hpp"
#include "commonLibs/operations/jobScheduler.hpp"

namespace hc::components { class ComponentManager; }
namespace hc::operations { class FileJobService; }

namespace hc::meta
{
    enum class VideoPolicy { PreferPadding, Copy, PaddingOnly, ReadOnly };
    enum class WriteMode { Copy, Range, Hold };
    struct Id3Comparison {
        FileKey source_;
        int version_ = 0;
        bool removeApe_ = false;
        QStringList details_;
        bool versionApproved_ = false, apeApproved_ = false;
    };
    struct WriteOptions {
        QString config_, run_;
        int sequence_ = 0;
        int thresholdGiB_ = 2, recoveryDays_ = 0;
        VideoPolicy video_ = VideoPolicy::PreferPadding;
        bool preserveTime_ = true, unattended_ = false, confirmRange_ = true, rangeApproved_ = false;
        std::stop_token stop_;
        std::optional<Id3Comparison> id3_;
        QString libraries_;
        QHash<QByteArray,QByteArray> artwork_; // SHA-256 -> new image bytes, not persisted
        bool keepId3v1_ = false, backupOriginal_ = false, rule_ = false;
#ifdef HC_COMPONENT_TEST
        const components::ComponentManager* exif_=nullptr;
        const components::ComponentManager* xmp_=nullptr;
#endif
#ifdef HC_TAG_WRITE_TEST
        std::function<void(const QString&)> boundary_;
        std::optional<quint64> available_;
        bool tearRange_ = false, failProbe_ = false, forcePath_ = false;
#endif
    };

    class SafeTagWriter final
    {
    public:
        static std::optional<QList<TagValue>> Artwork(const FileKey& Key,
            QHash<QByteArray,QByteArray>* Images=nullptr, std::stop_token Stop={});
        static std::optional<Id3Comparison> CompareId3(const FileKey& Key, int Version, bool RemoveApe);
        static WriteMode Policy(const WriteOptions& Options, qint64 Size, bool PaddingProven);
        static storage::Result<operations::JobHandle> Submit(operations::FileJobService& Jobs, ChangeSet Edit, WriteOptions Options);
    };
}
