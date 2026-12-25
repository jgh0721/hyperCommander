#pragma once
#include "valueCache.hpp"
#include "metadataColumns.hpp"
#include <QCache>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>

namespace hc::columns
{
    inline QString QueryFamily(const QString& Field)
    {
        if (Field.startsWith("lua.") && Field.count('.') == 2) return Field.section('.', 0, 1);
        if (IsTagField(Field)) return "tag";
        if (IsPluginField(Field)) return Field;
        if (Field.startsWith("file.image")) return "image";
        if (QStringList{"file.fileVersion", "file.productVersion", "file.productName", "file.company", "file.description"}.contains(Field)) return "version";
        // One OS read per family fills every field in it.
        if (Field == "file.allocatedSize" || Field == "file.hardlink.count") return "standard";
        if (Field == "file.linkTarget" || Field == "file.softlink.target" || Field == "file.junction.target") return "link";
        if (Field == "file.alternateDataStream.zone") return "zone";
        if (Field.startsWith("file.alternateDataStream.")) return "streams";
        return {};
    }
    // Settings → file panel → network field conditions (design 6.6): "off", "builtIn" (no plugin fields) or "all".
    inline bool NetworkFieldAllowed(const QString& Mode, bool Network, const QString& Field)
    {
        return Mode == "all" || !Network || (Mode == "builtIn" && !IsTagField(Field) && !IsPluginField(Field));
    }
    // Folders carry reparse data and named streams, but no payload, version resource or image header.
    // The Mark of the Web (Zone.Identifier) is written on downloaded files, not folders: a folder
    // reads as having no zone without opening a stream, so a folder-only listing queries nothing.
    inline bool QueriesFolders(const QString& Field)
    {
        const auto Family = QueryFamily(Field);
        return Family == "link" || Family == "streams" || IsPluginField(Field);
    }
    // GUI-owned cache and request set. Each engine runs its own worker loops on two process-lifetime
    // pools; a loop takes the next job from the shared queue itself and leaves the result in an inbox.
    // The GUI drains the inbox on one coarse timer: streamed results cost one low-priority timer
    // message per frame instead of several posted events per file, so queued user input is read
    // first. Destroying a tab never joins an OS metadata call or posts to a dead model.
    class QueryEngine final : public QObject
    {
    public:
        using Loader = std::function<FieldValues(const QString&, const QString&, std::stop_token)>;
        using TagLoader = std::function<QList<FieldValues>(const QStringList&, const QStringList&, std::stop_token)>;
        void SetTagLoader(TagLoader Load)
        {
            std::lock_guard Lock(shared_->lock_);
            shared_->tags_ = std::move(Load);
        }
        explicit QueryEngine(Loader Load, QObject* Parent = nullptr, ValueCache* Cache = nullptr)
            : QObject(Parent), shared_(std::make_shared<Shared>()), local_(Cache ? nullptr : std::make_unique<ValueCache>()), cache_(Cache ? *Cache : *local_)
        {
            shared_->loader_ = std::move(Load);
            // Scale each model's queue to the available logical CPUs; unknown/single CPU keeps two slots.
            shared_->limit_ = qMax(2, QThread::idealThreadCount());
            drain_.setTimerType(Qt::CoarseTimer); drain_.setInterval(16);
            connect(&drain_, &QTimer::timeout, this, [this] { drain(); });
        }
        ~QueryEngine() override { std::lock_guard Lock(shared_->lock_); shared_->stop_.request_stop(); shared_->clearQueues(); }
        std::function<void(const QSet<QString>&)> Changed;
        // While this returns true, finished values wait (at most MaxDeferMs) so pending input is handled first.
        std::function<bool()> DeferWhile;
        static constexpr int MaxDeferMs = 500;
        // Include the synchronous model/view notifications in the batch budget: 64
        // completions took 63 ms in the VM while a navigation key was queued.
        static constexpr int MaxApplyItems = 16;
        // Query families of the paths passed to the Changed call in progress.
        const QSet<QString>& ChangedFamilies() const { return reportedFamilies_; }
        int Pending() const { return int(pending_.size()); }
        quint64 Started() const { return started_; }
        bool Paused() const { return paused_; }
        static constexpr int MaxPending = 4096;
        void SetCollecting(bool Active) { collecting_ = Active; }
        bool Saturated() const { return pending_.size() >= MaxPending; }
        void SetLoader(Loader Load, bool Clear = true)
        {
            if (Clear) Reset(); else { Cancel(); Resume(); }
            std::lock_guard Lock(shared_->lock_); shared_->loader_ = std::move(Load);
        }
        void Reset() { Cancel(); if (local_) local_->Clear(); Resume(); }
        void Cancel()
        {
            {
                std::lock_guard Lock(shared_->lock_);
                shared_->stop_.request_stop(); ++shared_->epoch_; shared_->clearQueues(); shared_->done_.clear();
            }
            paused_ = true; pending_.clear(); changedPaths_.clear(); changedFamilies_.clear();
            statusDirty_ = false; deferred_.invalidate(); drain_.stop();
        }
        void Resume() { if (paused_) { std::lock_guard Lock(shared_->lock_); shared_->stop_ = std::stop_source{}; paused_ = false; } }
        void PrimeTags(const QString& Path, ValueRevision Revision, FieldValues Values)
        {
            const auto Key = Path+QChar(0)+"tag";
            if (pending_.contains(Key)) return;
            if (const auto* Old = cache_.Get(Key,Revision); Old && !Values.contains("__error") && !Old->contains("__error")) {
                auto Merged = *Old;
                Merged.insert(Values);
                Values = std::move(Merged);
            }
            cache_.Put(Key,cache_.Begin(Key,Revision),std::move(Values),false);
        }
        void InvalidateFamily(const QString& Path, const QString& Family)
        {
            if (Family.isEmpty()) return;
            const auto Key = Path + QChar(0) + Family;
            cache_.Invalidate(Key);
            if (!pending_.remove(Key)) return;
            std::lock_guard Lock(shared_->lock_);
            for (auto& Queue : shared_->queues_)
                Queue.removeIf([&](const Job& Item) { return Item.key_ == Key; });
        }
        CellValue Read(const QString& Path, const QString& Field, bool Request = true, bool Urgent = true, bool SlowStorage = false, ValueRevision Revision = {}, bool CacheFile = false, const QString& CachePath = {}, bool AllowFetch = true)
        {
            const auto Family = QueryFamily(Field); if (Family.isEmpty()) return CellValue::Missing(ValueState::Unsupported);
            const auto& Identity = CachePath.isEmpty() ? Path : CachePath;
            const auto Key = Identity + QChar(0) + Family;
            // A folder snapshot contains only its projected fields. A missing key
            // is a miss until a complete family (with fallback) has arrived.
            if (const auto* Values = cache_.Get(Key, Revision); Values &&
                (Family != "tag" || Values->contains(Field) || Values->contains("__error")))
                return Values->value(Field, Values->value("__error", CellValue::Missing(ValueState::Unsupported)));
            if (!AllowFetch) return CellValue::Missing(ValueState::OnDemand, "network-sort");
            if (const auto It = pending_.constFind(Key); It != pending_.cend() && It->revision_ != Revision)
                InvalidateFamily(Identity, Family);
            if (paused_) return CellValue::Missing(ValueState::OnDemand);
            if (Request && !pending_.contains(Key)) {
                if (Saturated()) return CellValue::Missing(ValueState::OnDemand, "query-budget");
                pending_.insert(Key, PendingJob{++started_, Revision}); statusDirty_ = true;
                const bool Network = ((Path.startsWith("\\\\") || Path.startsWith("//")) && !Path.startsWith("\\\\?\\") && !Path.startsWith("//?/"))
                    || Path.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive) || Path.startsWith("//?/UNC/", Qt::CaseInsensitive);
                const bool Slow = SlowStorage || Network ||
                    IsPluginField(Field) || Family.startsWith("lua.") || Family == "tag" || Family == "image" || Family == "version";
                {
                    std::lock_guard Lock(shared_->lock_);
                    auto& Queue = shared_->queues_[IsWfxField(Family) ? 2 : Slow ? 1 : 0];
                    const Job Next{Path, Family, Key, shared_->epoch_, started_, cache_.Begin(Key, Revision), !CacheFile && Family.startsWith("lua."), Field};
                    if (Urgent) Queue.prepend(Next); else Queue.append(Next);
                }
                schedule(shared_);
                if (!drain_.isActive()) drain_.start();
            }
            if (Request && Urgent) {
                std::lock_guard Lock(shared_->lock_);
                for (auto& Queue : shared_->queues_)
                    for (int Index = 1; Index < Queue.size(); ++Index) if (Queue[Index].key_ == Key) { Queue.prepend(Queue.takeAt(Index)); break; }
            }
            return CellValue::Missing(ValueState::Pending);
        }
    private:
        struct PendingJob { quint64 number_ = 0; ValueRevision revision_; };
        struct Job { QString path_, family_, key_; quint64 epoch_ = 0, request_ = 0; std::shared_ptr<ValueCache::Ticket> stamp_; bool shortLived_; QString field_; };
        struct Done { Job job_; FieldValues values_; };
        // Shared with the worker loops, which outlive the engine when an OS call is still running.
        struct Shared
        {
            std::mutex lock_;
            QList<Job> queues_[3];            // metadata, slow providers, mounted plugins
            QList<Done> done_;
            Loader loader_;
            TagLoader tags_;
            std::stop_source stop_;
            quint64 epoch_ = 0;
            int loops_[3]{0, 0, 0}, starting_[3]{0, 0, 0}, limit_ = 2;
            void clearQueues() { for (auto& Queue : queues_) Queue.clear(); }
        };
        static QThreadPool* pool(int Lane)
        {
            // Process-lifetime pools isolate metadata from slow providers and the colour evaluator.
            // No tab destructor waits for an uninterruptible OS call; workers capture no model.
            static auto* Metadata = new QThreadPool;
            static auto* Providers = new QThreadPool;
            static auto* Mounted = new QThreadPool;
            static const bool Initialized = [] {
                Metadata->setMaxThreadCount(qMax(2, QThread::idealThreadCount()));
                Providers->setMaxThreadCount(qMax(2, QThread::idealThreadCount()));
                Mounted->setMaxThreadCount(16);
                return true;
            }();
            (void)Initialized;
            return Lane == 2 ? Mounted : Lane == 1 ? Providers : Metadata;
        }
        // Starts a loop for each queued job not yet claimed, within the model budget. Slow providers
        // always leave one slot for metadata, including metadata that arrives later.
        static void schedule(const std::shared_ptr<Shared>& State)
        {
            std::lock_guard Lock(State->lock_);
            const auto Start = [&](int Lane) {
                ++State->loops_[Lane]; ++State->starting_[Lane];
                pool(Lane)->start([State, Lane] { run(State, Lane); });
            };
            while (State->queues_[0].size() > State->starting_[0] && State->loops_[0] + State->loops_[1] < State->limit_) Start(0);
            while (State->queues_[1].size() > State->starting_[1] && State->loops_[1] < State->limit_ - 1
                && State->loops_[0] + State->loops_[1] < State->limit_) Start(1);
            // 파일 시스템 플러그인은 한 번에 하나만 답한다. 멈춰도 다른 열의 자리를 쓰지 않는다.
            if (State->queues_[2].size() > State->starting_[2] && State->loops_[2] == 0) Start(2);
        }
        static void run(const std::shared_ptr<Shared>& State, int Lane)
        {
            for (bool First = true;; First = false) {
                Job Next; Loader Load; std::stop_token Stop;
                TagLoader Tags;
                QList<Job> Batch;
                {
                    std::lock_guard Lock(State->lock_);
                    if (First) --State->starting_[Lane];
                    if (State->queues_[Lane].isEmpty()) { --State->loops_[Lane]; break; }
                    auto& Queue = State->queues_[Lane];
                    Next = Queue.takeFirst(); Load = State->loader_; Stop = State->stop_.get_token();
                    if (Next.family_ == "tag" && State->tags_) {
                        Tags = State->tags_;
                        Batch.append(std::move(Next));
                        // Never cross a different provider or an epoch boundary.
                        while (Batch.size() < meta::limits::Files && !Queue.isEmpty() && Queue.first().family_ == "tag")
                            Batch.append(Queue.takeFirst());
                    }
                }
                if (Tags) {
                    QStringList Paths, Fields;
                    for (const auto& Item : Batch) {
                        Paths.append(Item.path_);
                        if (!Fields.contains(Item.field_)) Fields.append(Item.field_);
                    }
                    QList<FieldValues> Results;
                    if (!Stop.stop_requested()) {
                        try { Results = Tags(Paths,Fields,Stop); }
                        catch (...) { Results.clear(); }
                    }
                    std::lock_guard Lock(State->lock_);
                    if (Batch.first().epoch_ != State->epoch_) continue;
                    for (int I=0; I<Batch.size(); ++I) {
                        auto Values = I < Results.size() ? std::move(Results[I])
                            : FieldValues{{"__error",CellValue::Missing(ValueState::Error,"provider-exception")}};
                        State->done_.append(Done{std::move(Batch[I]),std::move(Values)});
                    }
                    continue;
                }
                FieldValues Values;
                if (!Stop.stop_requested()) {
                    try { Values = Load(Next.path_, Next.family_, Stop); }
                    catch (...) { Values = FieldValues{{"__error", CellValue::Missing(ValueState::Error, "provider-exception")}}; }
                }
                std::lock_guard Lock(State->lock_);
                if (Next.epoch_ == State->epoch_) State->done_.append(Done{std::move(Next), std::move(Values)});
            }
            // A finished metadata loop frees the slot a waiting slow job may need.
            schedule(State);
        }
        void drain()
        {
            bool HasFinished = false;
            {
                std::lock_guard Lock(shared_->lock_);
                HasFinished = !shared_->done_.isEmpty();
            }
            // Defer cache publication too: thousands of completed values must not be
            // installed in one timer callback while a navigation key waits.
            if (HasFinished && !collecting_ && DeferWhile && DeferWhile()) {
                if (!deferred_.isValid()) deferred_.start();
                if (deferred_.elapsed() < MaxDeferMs) return;
            }
            QList<Done> Finished; quint64 Epoch = 0; int Loops = 0;
            {
                std::lock_guard Lock(shared_->lock_);
                const auto Count = qMin(qsizetype(collecting_ ? 256 : MaxApplyItems), shared_->done_.size());
                Finished.reserve(Count);
                for (qsizetype At = 0; At < Count; ++At) Finished.append(shared_->done_.takeFirst());
                Epoch = shared_->epoch_; Loops = shared_->loops_[0] + shared_->loops_[1] + shared_->loops_[2];
            }
            for (auto& Item : Finished) {
                if (Item.job_.epoch_ != Epoch || pending_.value(Item.job_.key_).number_ != Item.job_.request_) continue;
                const auto Fallback = Item.values_.value("__error");
                if (Item.job_.family_ == "tag" && Item.values_.contains("__error") && Fallback.State()==ValueState::Pending) {
                    // Do not publish an incomplete family as an empty value. Retire
                    // this attempt until refresh, avoiding a loop on a changing file.
                    if (Fallback.Error() != "tag-budget")
                        Item.values_ = {{"__error",CellValue::Missing(ValueState::OnDemand,Fallback.Error())}};
                }
                if (Item.job_.family_ == "tag" && !Item.values_.contains("__error")) {
                    if (const auto* Old = cache_.Get(Item.job_.key_,Item.job_.stamp_->revision_); Old && !Old->contains("__error")) {
                        auto Merged = *Old;
                        Merged.insert(Item.values_);
                        Item.values_ = std::move(Merged);
                    }
                }
                if (Fallback.Error() != "tag-budget")
                    cache_.Put(Item.job_.key_, Item.job_.stamp_, std::move(Item.values_), Item.job_.shortLived_);
                pending_.remove(Item.job_.key_);
                changedPaths_.insert(Item.job_.path_); changedFamilies_.insert(Item.job_.family_);
            }
            if (!changedPaths_.isEmpty() || statusDirty_) {
                deferred_.invalidate(); statusDirty_ = false;
                const auto Paths = std::exchange(changedPaths_, {});
                reportedFamilies_ = std::exchange(changedFamilies_, {});
                if (Changed) Changed(Paths);
                reportedFamilies_.clear();
            }
            if (Loops == 0 && pending_.isEmpty() && changedPaths_.isEmpty() && !statusDirty_) drain_.stop();
        }
        std::shared_ptr<Shared> shared_;
        std::unique_ptr<ValueCache> local_;
        ValueCache& cache_;
        QHash<QString, PendingJob> pending_;
        QSet<QString> changedPaths_, changedFamilies_, reportedFamilies_;
        QTimer drain_;
        QElapsedTimer deferred_;
        quint64 started_ = 0;
        bool paused_ = false, statusDirty_ = false, collecting_ = false;
    };
}
