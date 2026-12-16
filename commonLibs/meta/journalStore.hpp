#pragma once
#include "metaTypes.hpp"
#include <functional>
#include <memory>
#include <stop_token>

namespace hc::sqlite { class Connection; }
class QLockFile;

namespace hc::meta
{
    enum class Phase { Prepared, Replaced, Verified, Done, Failed };
    enum class Evidence { Original, Replacement, RecoverableRange, External, Unavailable };
    struct RangeBackup {
        qint64 offset_ = 0;
        QByteArray original_, replacement_;
    };
    struct JournalEntry {
        QString run_;
        int seq_ = 0;
        ChangeSet edit_;
        FileKey after_;
        QByteArray beforeHash_, afterHash_;
        QString recovery_, copy_;
        QList<RangeBackup> ranges_;
        Phase phase_ = Phase::Prepared;
        qint64 expires_ = 0;
        quint32 attributes_ = 0; // Zero denotes a legacy entry without attribute evidence.
    };

    // All offsets refer to the original file. An invalid read never yields a partial digest.
    QString NetworkShare(const QString& Path);
    std::optional<FileKey> OpenedKey(void* File, const QString& Path, IdSource NetworkId = IdSource::PathOnly);
    QByteArray FileDigest(void* File, const QList<RangeBackup>& Overlay = {}, std::stop_token Stop = {});

    struct RuleRecord
    {
        QString run_;
        int seq_ = 0, group_ = 0;
        QString action_, target_, reason_;
        FileKey source_, after_, backup_;
        bool undone_ = false;
    };

    class JournalStore final
    {
    public:
        explicit JournalStore(const QString& Database);
        ~JournalStore();
        bool Ready() const { return db_ != nullptr; }
        bool Prepare(const JournalEntry& Entry, const QString& Actor = "user");
        bool Candidate(const JournalEntry& Entry);
        bool Advance(JournalEntry& Entry, Phase Next);
        std::optional<QList<JournalEntry>> Entries(const QString& Run = {}) const;
        Evidence Inspect(const JournalEntry& Entry) const;
        // Restart never replays a write. Unknown or torn results remain pending.
        bool Reconcile();
        bool Undo(const QString& Run, const std::function<bool(const JournalEntry&)>& Restore);
        bool Expire(qint64 Now);
        // A prepared record without an after-key is evidence only. Never retry it.
        bool BeginRule(const QString& Run);
        bool Record(const RuleRecord& Entry);
        bool Finish(const RuleRecord& Entry);
        std::optional<QList<RuleRecord>> Records(const QString& Run) const;
        bool DiscardVerified(const JournalEntry& Entry);
    private:
        bool expireOne(const JournalEntry& Entry);
        std::unique_ptr<QLockFile> lock_;
        std::unique_ptr<sqlite::Connection> db_;
    };
}
