#include "stdafx.h"
#include "indexCatalog.hpp"
#include "content/contentNames.hpp"
#include "journal/directoryWatch.hpp"
#include "indexLog.hpp"
#include "UniqueLibs/indexStartup.hpp"
#include <QCryptographicHash>
#include "query/nameOrder.hpp"
#include <QDir>
#include <QScopeGuard>
#include <QFileInfo>
#include <QStorageInfo>
#include <QThread>
#include <QElapsedTimer>
#include <queue>
#include <winioctl.h>

namespace hc::index
{
    namespace
    {
        void LogState(const QString& Data, const QString& Level, const QString& Root, const QString& State, const QString& Reason)
        {
            if (Level == "off" || (Level == "error" && State != "error" && State != "stale")) return;
            QJsonObject Item{{"volume", Root.left(2)}, {"state", State}};
            if (!Reason.isEmpty()) Item.insert("reason", Reason);
            AppendIndexLog(Data, Item);
        }
        bool Within(const QString& Path, const QString& Root)
        {
            if (Path.isEmpty()) return false;
            if (Path.compare(Root, Qt::CaseInsensitive) == 0) return true;
            return Path.startsWith(Root.endsWith('/') ? Root : Root + '/', Qt::CaseInsensitive);
        }
        // 변경 알림으로 깨운 읽기. 첫 알림 뒤 잠깐 모아, 저장 하나가 남기는 만들기·쓰기·닫기 기록을 한 번에 읽는다.
        // 계속 바뀌는 볼륨에서는 읽기 사이를 WakeInterval만큼 띄운다. 변경을 적용할 때마다 VolumeView를 복사(분리)하므로
        // 읽기 빈도는 활성 주기 읽기(refsActiveMs 250 ms)의 2.5배까지만 늘린다.
        constexpr auto WakeGather = std::chrono::milliseconds(20);
        constexpr auto WakeInterval = std::chrono::milliseconds(100);
        // 쓰기·닫기에는 디렉터리 알림이 오지 않는다(실측: 만들기 알림만 오고, 연 채 쓰다 닫아도 크기·수정 시각 알림 없음 — NTFS·ReFS).
        // 그래서 읽은 기록에서 쓰는 중(마지막 기록에 닫힘 없음)인 파일을 보면 OpenWindow 동안 주기 읽기를 OpenPoll로 당겨 닫힘 기록을
        // 빨리 읽는다. 연 채 오래 쓰는 파일은 새 기록을 남기지 않으므로 OpenWindow가 지나면 놓는다(본문 쪽 상한 MaxPendingTime과 같다).
        constexpr auto OpenPoll = std::chrono::milliseconds(100);
        constexpr auto OpenWindow = std::chrono::milliseconds(2000);
    }

    void VolumeView::Apply(const QList<DeltaRecord>& Records)
    {
        const auto Account = [&](const SearchRow& Row, bool Base, bool Add) {
            if ((Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) || !Row.size_) return;
            for (auto Parent = order::Directory(Row.path_); Parent.size() >= 2; Parent = order::Directory(Parent)) {
                auto Key = Parent.toString().toCaseFolded();
                if (Key.size() == 2) Key += '/';
                if (!Within(Key, base_->Root())) break;
                auto& Delta = folderDeltas_[Key];
                auto& Bytes = Base ? Delta.removed_ : Delta.added_;
                if (Add) Bytes += Row.size_; else Bytes -= Row.size_;
                if (!Delta.added_ && !Delta.removed_) folderDeltas_.remove(Key);
            }
        };
        QSet<QString> RemovedPaths;
        QSet<FileKey> Updated;
        for (const auto& Record : Records) {
            const auto Base = base_->Find(Record.id_);
            for (const auto I : Base) if (!hidden_.contains(I)) {
                hidden_.insert(I);
                const auto Old = base_->Row(I);
                Account(Old, true, true);
                if (Old.attributes_ & FILE_ATTRIBUTE_DIRECTORY) removedDirectories_.insert(Old.path_.toCaseFolded());
            }
            if (const auto Previous = changes_.value(Record.id_)) {
                RemovedPaths.insert(Previous->path_);
                Account(*Previous, false, false);
                if (Previous->attributes_ & FILE_ATTRIBUTE_DIRECTORY) changedDirectories_.remove(Previous->path_.toCaseFolded());
            }
            if (Record.row_) {
                Account(*Record.row_, false, true);
                if (Record.row_->attributes_ & FILE_ATTRIBUTE_DIRECTORY)
                    changedDirectories_.insert(Record.row_->path_.toCaseFolded(), Record.row_->attributes_);
            }
            if (!Record.row_ && Base.empty()) changes_.remove(Record.id_);
            else changes_.insert(Record.id_, Record.row_);
            Updated.insert(Record.id_);
        }
        if (!RemovedPaths.empty()) sorted_.removeIf([&](const SearchRow& Row) { return RemovedPaths.contains(Row.path_); });
        const auto Existing = sorted_.size();
        for (const auto& Key : Updated) if (const auto Value = changes_.value(Key)) sorted_.append(*Value);
        if (sorted_.size() == Existing) return;
        const auto Less = [](const SearchRow& A, const SearchRow& B) { return order::FullName(A.path_, B.path_) < 0; };
        auto EndOfExisting = sorted_.begin() + Existing;
        std::sort(EndOfExisting, sorted_.end(), Less);
        std::inplace_merge(sorted_.begin(), EndOfExisting, sorted_.end(), Less);
    }

    std::optional<quint64> VolumeView::Folder(const QString& Path) const
    {
        auto Bytes = base_->FolderSize(Path);
        if (changes_.empty()) return Bytes;
        const auto Target = QDir::cleanPath(QDir::fromNativeSeparators(Path));
        const auto Key = Target.toCaseFolded();
        if (const auto Attributes = changedDirectories_.constFind(Key); Attributes != changedDirectories_.cend()) {
            if (Attributes.value() & FILE_ATTRIBUTE_REPARSE_POINT) return {};
            if (!Bytes) Bytes = 0;
        } else if (removedDirectories_.contains(Key)) return {};
        if (!Bytes) return {};
        const auto Delta = folderDeltas_.value(Key);
        return *Bytes - std::min(*Bytes, Delta.removed_) + Delta.added_;
    }

    namespace
    {
        // Bound the journal record and the cost of falling back when a subtree is too large.
        constexpr quint32 SubtreeLimit = 4096;

        bool AppendSubtreeChange(const VolumeView& View, const FileChange& Change, std::optional<SearchRow> Current,
            const ScopeRules& Filter, const std::atomic_bool& Stop, QList<DeltaRecord>& Records)
        {
            if (Change.reason_ & (USN_REASON_SECURITY_CHANGE | USN_REASON_HARD_LINK_CHANGE)) return false;
            const auto PreviousRows = View.base_->Find(Change.id_);
            if (PreviousRows.size() > 1) return false;
            auto Previous = View.changes_.value(Change.id_);
            if (!Previous && !PreviousRows.empty() && !View.hidden_.contains(PreviousRows.front()))
                Previous = View.base_->Row(PreviousRows.front());
            if (!Current && !Previous) return true;

            QSet<FileKey> PreviousIds;
            if (Previous) {
                PreviousIds.insert(Change.id_);
                if (const auto OldRoot = View.base_->Locate(Previous->path_)) {
                    auto Descendants = View.base_->Subtree(*OldRoot, SubtreeLimit, Stop);
                    if (!Descendants) return false;
                    for (const auto I : *Descendants) if (!View.hidden_.contains(I)) PreviousIds.insert(View.base_->FileId(I));
                }
                for (auto It = View.changes_.cbegin(); It != View.changes_.cend(); ++It)
                    if (It.value() && Within(It.value()->path_, Previous->path_)) PreviousIds.insert(It.key());
                if (PreviousIds.size() > SubtreeLimit) return false;
            }

            if (Current) {
                if (Current->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) return false;
                CollectedTree Tree;
                if (!CollectDirectory(Current->path_, Filter, Tree, Stop, SubtreeLimit, 2) || Tree.skippedDirectories_) return false;
                QStringList Paths;
                Paths.reserve(qsizetype(Tree.Count()));
                const auto Directory = Current->path_;
                Records.append({Change.id_, std::move(Current)});
                PreviousIds.remove(Change.id_);
                QSet<FileKey> Seen{Change.id_};
                qsizetype PathUnits = Directory.size();
                for (size_t I = 0; I < Tree.Count(); ++I) {
                    const auto Item = Tree.Row(I);
                    if (Stop || Seen.contains(Item.id_)) return false;
                    Seen.insert(Item.id_);
                    const bool WasHere = PreviousIds.remove(Item.id_);
                    const auto BaseRows = View.base_->Find(Item.id_);
                    const auto Existing = View.changes_.value(Item.id_);
                    if (BaseRows.size() > 1 || (!WasHere && (Existing || (!BaseRows.empty() && !View.hidden_.contains(BaseRows.front())))))
                        return false;
                    const auto Parent = Item.parent_ == VolumeRoot ? Directory : Paths.at(Item.parent_);
                    auto Path = Parent + '/' + QString::fromUtf8(Tree.Name(I));
                    PathUnits += Path.size();
                    if (PathUnits > 4 * 1024 * 1024) return false;
                    Paths.append(Path);
                    Records.append({Item.id_, SearchRow{std::move(Path), Item.size_, Item.modified_, Item.attributes_}});
                }
            }
            for (const auto& Key : PreviousIds) {
                if (View.base_->Find(Key).size() > 1) return false;
                Records.append({Key, {}});
            }
            return true;
        }
    }

    namespace
    {
        std::shared_ptr<const ContentNames> NamesOf(const std::shared_ptr<const VolumeView>& View) { return ContentNamesOf(View); }
    }

    IndexCatalog::~IndexCatalog() { stop(); }
    void IndexCatalog::stop()
    {
        {
            std::lock_guard Lock(mutex_);
            stopping_ = true;
            for (const auto Event : journalWakes_) if (Event) SetEvent(Event);
        }
        wake_.notify_all();
        builder_.waitForDone();
        std::shared_ptr<ContentIndex> Old;
        {
            std::lock_guard Lock(mutex_);
            for (const auto Event : journalWakes_) if (Event) CloseHandle(Event);
            journalWakes_.clear();
            Old.swap(content_);
        }
        if (Old) Old->Stop();
    }
    void IndexCatalog::Reconfigure(const QJsonObject& Config)
    {
        stop();
        Start(explicitRoots_, data_, Config);
    }
    void IndexCatalog::Start(const QStringList& Requested, const QString& Data, const QJsonObject& Config)
    {
        explicitRoots_ = Requested;
        data_ = Data;
        config_ = Config;
        const auto Options = Config["volumes"].toObject();
        auto Roots = Requested;
        if (Roots.empty()) {
            const auto Include = Options["include"].toArray().toVariantList();
            const auto Exclude = Options["exclude"].toArray().toVariantList();
            for (const auto& Root : LocalRoots(Options["removable"].toBool())) {
                const auto Guid = VolumeId(Root);
                if (!Exclude.contains(Guid) && (Options["auto"].toBool() || Include.contains(Guid))) Roots.append(Root);
            }
        }
        std::lock_guard Lock(mutex_);
        const auto Content = Config["content"].toObject();
        if (Content["enabled"].toBool()) {
            // 이름 색인 볼륨의 본문은 이름 색인 스냅샷과 변경 키를 받아 쓴다(NamesChanged). 덮이지 않은 루트만 폴더를 훑는다.
            content_ = std::make_shared<ContentIndex>(Data, Content, Roots, Roots);
            content_->SetMigrationDone([this] { emit ContentMigrated(); });
            content_->Refresh();
        }
        states_ = {};
        rebuilds_.clear();
        volumes_.clear();
        stopping_ = false;
        for (const auto& Root : Roots) states_.append(QJsonObject{{"root", Root}, {"state", "building"}});
        volumes_.resize(Roots.size());
        for (qsizetype I = 0; I < Roots.size(); ++I) journalWakes_.push_back(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        builder_.setThreadPriority(Config["initialPriority"] == "normal" ? QThread::NormalPriority : QThread::LowPriority);
        builder_.setMaxThreadCount(std::max(1, int(Roots.size())));
        for (qsizetype I = 0; I < Roots.size(); ++I)
            builder_.start([this, I, Root = QDir::cleanPath(Roots[I]), Data] { track(I, Root, Data); });
    }
    void IndexCatalog::track(qsizetype Slot, const QString& Root, const QString& Data)
    {
        QString Guid;
        bool Reconnected = false;
        while (!stopping_) {
            const auto Current = VolumeId(Root);
            if (Guid.isEmpty()) Guid = Current;
            const bool Mounted = !Current.isEmpty() && QStorageInfo(Root).isReady();
            if (Mounted && Guid == Current)
                trackMounted(Slot, Root, Data, Guid, Reconnected);
            if (stopping_) return;
            std::unique_lock Lock(mutex_);
            volumes_[Slot].reset();
            if (!Mounted || VolumeId(Root) != Guid) {
                states_[Slot] = QJsonObject{{"root", Root}, {"volume", Guid}, {"state", "offline"}};
                Reconnected = true;
            }
            wake_.wait_for(Lock, std::chrono::seconds(1), [&] { return stopping_.load(); });
        }
    }

    void IndexCatalog::trackMounted(qsizetype Slot, const QString& Root, const QString& Data, const QString& Guid, bool Reconnected)
    {
        const auto Scope = Root.size() <= 3 ? QString{} : "-" + QString::fromLatin1(QCryptographicHash::hash(Root.mid(2).toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
        const auto Rules = config_.value("exclude").toArray();
        const auto Signature = QCryptographicHash::hash(QJsonDocument(Rules).toJson(QJsonDocument::Compact)
            + QByteArray::number(int(config_["hiddenAndSystem"].toBool())), QCryptographicHash::Sha256).toHex().left(16);
        const auto Prefix = QDir(Data).filePath("vol-" + Guid + Scope + "-" + QString::fromLatin1(Signature));
        const auto File = [&](quint64 Generation) { return Prefix + "-g" + QString::number(Generation) + ".hcix"; };
        QStringList Exclude{QDir::cleanPath(Data)};
        for (const auto& Rule : Rules) Exclude.append(QDir::fromNativeSeparators(Rule.toString()));
        const ScopeRules Filter(Exclude, config_["hiddenAndSystem"].toBool(), unsigned(config_["threads"].toInt()));
        const auto Tracking = config_["tracking"].toObject();
        auto Delay = std::chrono::milliseconds(Tracking["refsActiveMs"].toInt());
        const auto Wait = [&] {
            std::unique_lock Lock(mutex_);
            wake_.wait_for(Lock, Delay, [&] { return stopping_.load() || rebuilds_.contains(Root); });
        };
        DeltaFile Log(Prefix + ".hcj");
        ChangeJournal Journal(Root, service_, Tracking["ntfsWait"].toBool(), journalWakes_[Slot]);
        // 대기 읽기를 못 하는 경로(일반 권한 전부, 서비스의 ReFS)는 루트를 재귀 감시해 알림이 오면 바로 읽는다. 진실의 원천은 계속
        // 변경 기록이고 알림은 깨우기 신호로만 쓴다(경로를 색인에 넣지 않는다). 주기 읽기(refsActiveMs/refsIdleMs)는 놓친 알림의
        // 안전망으로 남는다. 색인기가 스스로 쓰는 데이터·본문 색인 폴더와 제외 규칙에 걸린 알림으로는 깨지 않는다(자기 쓰기 고리).
        // 감시 핸들은 Journal의 루트 핸들(volume_)과 같은 볼륨 루트 디렉터리이고 수명도 같다: 이 함수가 끝날 때(마운트 변경·오류·
        // 멈춤) 닫는다. 그래서 볼륨 잠금·꺼내기를 막는 정도는 지금과 같다(이미 volume_가 열려 있다). 볼륨이 강제로 분리되면 걸어 둔
        // 읽기가 실패로 끝나 바로 깨어나고, 이어지는 변경 기록 읽기 실패·VolumeId 재확인이 루프를 끝낸다.
        const bool NotifyWake = Tracking["notifyWake"].toBool(true) && !Journal.WaitsForChanges();
        QStringList NotifyExclude = Exclude;
        if (content_) NotifyExclude.append(QDir::cleanPath(QDir::fromNativeSeparators(content_->Folder())));
        std::unique_ptr<DirectoryWatch> Notify;
        bool NotifyTried = false, Woken = false;
        quint64 Wakes = 0, Polls = 0, IgnoredWakes = 0;
        std::chrono::steady_clock::time_point LastRead{};
        QHash<FileKey, std::chrono::steady_clock::time_point> Writing;   // 쓰는 중으로 본 파일 → 그 기록을 읽은 시각(OpenPoll)
        Checkpoint Point{};
        auto View = std::make_shared<VolumeView>();
        const auto FileSystem = QString::fromLatin1(QStorageInfo(Root).fileSystemType());
        bool Ready = false;
        qint64 BuildMs = 0;
        QString Published;
        const auto Publish = [&](const QString& State, const QString& Reason = {}) {
            Ready = State == "ready";
            Published = State;
            std::lock_guard Lock(mutex_);
            if (states_[Slot].toObject()["state"] != State) LogState(Data, config_["log"].toObject()["level"].toString(), Root, State, Reason);
            states_[Slot] = QJsonObject{{"root", Root}, {"volume", Guid}, {"state", State}, {"generation", qint64(Point.generation_)},
                {"filesystem", FileSystem}, {"collector", View->base_ ? View->base_->Collector() : QString{}},
                {"buildMs", BuildMs}, {"waitJournal", Journal.WaitsForChanges()}, {"pollMs", qint64(Delay.count())},
                {"segmentBytes", View->base_ ? QFileInfo(File(Point.generation_)).size() : 0},
                {"tracking", Point.cursor_.id_ ? "usn" : "directory"}, {"entries", View->base_ ? qint64(View->base_->Count()) - View->hidden_.size() + View->sorted_.size() : 0},
                // 알림 깨우기: notify = 감시가 걸려 있음, wakes = 알림으로 깨어 읽은 수, polls = 주기 읽기 수, ignoredWakes = 제외 경로만 바뀐 알림.
                {"notify", Notify && Notify->Active()}, {"wakes", qint64(Wakes)}, {"polls", qint64(Polls)}, {"ignoredWakes", qint64(IgnoredWakes)}};
            volumes_[Slot] = State == "error" ? nullptr : View;
        };
        // 다음 주기 읽기(Delay)까지 기다린다. 제외되지 않은 변경 알림이 오면 참, 시간이 다 됐거나 멈춤·재구축 요청(journalWakes_)이면 거짓.
        const auto WaitForJournal = [&] {
            const auto Until = std::chrono::steady_clock::now() + Delay;
            for (;;) {
                const auto Remaining = std::chrono::ceil<std::chrono::milliseconds>(Until - std::chrono::steady_clock::now()).count();
                if (Remaining <= 0) { ++Polls; return false; }
                const HANDLE Events[]{journalWakes_[Slot], Notify ? Notify->Event() : nullptr};
                const auto Result = WaitForMultipleObjects(Notify && Notify->Active() ? 2 : 1, Events, FALSE, DWORD(Remaining));
                if (Result == WAIT_TIMEOUT) { ++Polls; return false; }
                if (Result != WAIT_OBJECT_0 + 1) return false;
                if (Notify->Changed()) { ++Wakes; return true; }
                ++IgnoredWakes;
                // 상태(Stats)의 셈을 바로 보이게 한다. 상태 문자열은 마지막으로 알린 것 그대로다.
                Publish(Published);
            }
        };
        if (Guid.isEmpty()) { Publish("error"); return; }
        auto Position = Journal.Position();
        QList<DeltaRecord> Saved;
        if (Log.Load(Point, Saved) && !Reconnected && Point.generation_ && Position && Point.cursor_.id_ == Position->id_
            && Point.cursor_.next_ >= Position->first_ && Point.cursor_.next_ <= Position->next_) {
            auto Base = std::make_shared<NameIndex>();
            if (Base->Open(File(Point.generation_), Root)) {
                View->base_ = std::move(Base);
                View->Apply(Saved);
                Publish("catching-up");
                // 시작할 때: 꺼져 있던 동안·비정상 종료 뒤의 변경을 본문 쪽이 이 볼륨만 맞춘다(Reconcile).
                if (content_) content_->NamesChanged(Root, NamesOf(View), {}, true);
            }
        }
        Saved.clear();
        std::unique_ptr<DirectoryWatch> Watch;
        QStringList Retired;
        bool Rebuild = !View->base_;
        bool Merge = false;
        QString RebuildReason;
        // Unsupported structural changes and journal gaps require a fresh walk.
        // Coalesce bursts in proportion to the cost of that walk.
        std::chrono::steady_clock::time_point NextAutomaticRebuild{};
        qint64 SavedUsn = Point.cursor_.next_;
        QElapsedTimer LastSave;
        LastSave.start();
        while (!stopping_) {
            if (VolumeId(Root) != Guid) return;
            {
                std::lock_guard Lock(mutex_);
                if (rebuilds_.remove(Root)) { Rebuild = true; Merge = false; NextAutomaticRebuild = {}; RebuildReason = "requested"; }
            }
            if (Rebuild || Merge) {
                if (View->base_ && !Merge) {
                    Publish("stale", RebuildReason);
                    std::unique_lock Lock(mutex_);
                    wake_.wait_until(Lock, NextAutomaticRebuild, [&] { return stopping_.load() || rebuilds_.contains(Root); });
                    if (stopping_) return;
                    rebuilds_.remove(Root);
                    Lock.unlock();
                    if (VolumeId(Root) != Guid) return;
                }
                {
                    std::unique_lock Lock(mutex_);
                    wake_.wait(Lock, [&] { return stopping_.load() || activeBuilds_ < 2; });
                    if (stopping_) return;
                    ++activeBuilds_;
                }
                const auto ReleaseBuild = qScopeGuard([&] {
                    { std::lock_guard Lock(mutex_); --activeBuilds_; }
                    wake_.notify_all();
                });
                const auto Started = std::chrono::steady_clock::now();
                Position = Journal.Position();
                if (!Position) Watch = std::make_unique<DirectoryWatch>(Root, Exclude);
                const auto Old = Point.generation_;
                quint64 Generation = Old;
                do { if (++Generation == 0) { Publish("error"); return; } } while (QFileInfo::exists(File(Generation)));
                auto Base = std::make_shared<NameIndex>();
                if (Merge && !View->base_->Compact(File(Generation), View->hidden_, View->changes_, stopping_)) {
                    Merge = false;
                    Rebuild = true;
                    RebuildReason = "compact-failed";
                    continue;
                }
                QElapsedTimer Timer;
                Timer.start();
                if ((!Merge && !NameIndex::Build(Root, File(Generation), Filter, stopping_, service_)) || !Base->Open(File(Generation), Root)) {
                    Publish("error"); return;
                }
                if (!Merge) {
                    BuildMs = Timer.elapsed();
                    const auto Elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Started);
                    NextAutomaticRebuild = std::chrono::steady_clock::now() + std::clamp(4 * Elapsed,
                        std::chrono::milliseconds(1000), std::chrono::milliseconds(300000));
                }
                Point = {Generation, Merge ? Point.cursor_ : Position.value_or(JournalPosition{})};
                SavedUsn = Point.cursor_.next_;
                if (!Log.Reset(Point)) { Publish("error"); return; }
                View = std::make_shared<VolumeView>();
                View->base_ = std::move(Base);
                if (Old) Retired.append(File(Old));
                // 다시 만든 볼륨만 본문 쪽에 알린다(v1은 여기서 본문 루트 전체를 다시 훑었다). 파일 키는 그대로이므로 본문 쪽은
                // 크기·수정 시각이 다른 파일만 다시 읽는다. 병합(Merge)은 내용이 같으므로 이름 스냅샷만 바꾼다.
                if (content_) content_->NamesChanged(Root, NamesOf(View), {}, !Merge);
                if (Old && !Merge) emit Updated(Root, {}, true);
                Rebuild = Merge = false;
                Publish(Position ? "catching-up" : "ready");
            }
            for (qsizetype I = Retired.size(); I-- > 0;)
                if (!QFileInfo::exists(Retired[I]) || QFile::remove(Retired[I])) Retired.removeAt(I);
            if (!Point.cursor_.id_) {
                Wait();
                // The tracking loop drops its snapshot on failure. Report that it cannot serve this root.
                if (!Watch || !Watch->Active()) { Publish("error"); return; }
                Rebuild = Watch->Changed() || Journal.Position().has_value();
                if (Rebuild) RebuildReason = "directory-watch";
                continue;
            }
            const auto Before = Point.cursor_.next_;
            QList<FileChange> Changes;
            LastRead = std::chrono::steady_clock::now();
            if (!Journal.Read(Point.cursor_, Changes, Ready)) { Rebuild = true; RebuildReason = "journal-read"; continue; }
            QHash<FileKey, FileChange> Folded;
            // 마지막 기록이 닫힘(USN_REASON_CLOSE)인 파일: 쓰기가 끝났으므로 본문 쪽이 바로 읽어도 된다. 닫힘 뒤에 다시 열려 쓰는
            // 중이면(이어지는 기록에 닫힘이 없으면) 빠진다. USN 사유는 열린 동안 누적되므로 닫힘 기록이 그 세션의 사유를 모두 담는다.
            QSet<FileKey> Closed;
            for (const auto& Change : Changes) {
                auto& Item = Folded[Change.id_];
                Item.id_ = Change.id_;
                Item.attributes_ = Change.attributes_;
                Item.reason_ |= Change.reason_;
                if (Change.reason_ & USN_REASON_CLOSE) Closed.insert(Change.id_);
                else Closed.remove(Change.id_);
            }
            constexpr auto DataChanged = USN_REASON_DATA_OVERWRITE | USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION;
            // 닫혔거나 지워진 파일은 놓고, 오래된 것은 버린다. 새로 쓰는 중인 파일은 아래에서 색인 대상일 때만 넣는다.
            Writing.removeIf([&](const auto& Entry) {
                const auto Folding = Folded.constFind(Entry.key());
                return Entry.value() + OpenWindow <= LastRead
                    || (Folding != Folded.cend() && (Closed.contains(Entry.key()) || (Folding->reason_ & USN_REASON_FILE_DELETE)));
            });
            QList<DeltaRecord> Delta, Structural;
            QList<ContentKeyChange> ContentKeys;
            constexpr auto KnownMetadataReasons = DataChanged | USN_REASON_BASIC_INFO_CHANGE | USN_REASON_CLOSE;
            bool HaveStructuralChange = false;
            for (const auto& Change : std::as_const(Folded)) {
                const auto Existing = View->base_->Find(Change.id_);
                const auto Previous = View->changes_.constFind(Change.id_);
                const bool HasDelta = Previous != View->changes_.cend();
                const bool Known = !Existing.empty() || HasDelta;
                bool MultipleLinks = false;
                auto Current = Journal.Current(Change.id_, MultipleLinks);
                const bool Resolved = Current.has_value();
                if (Current && (!Within(Current->path_, Root) || !Current->path_.compare(Root, Qt::CaseInsensitive)
                    || Filter.Excludes(Current->path_, QFileInfo(Current->path_).fileName(), Current->attributes_, true))) Current.reset();
                if (!Current && !Known) continue;
                if (Notify && Current && !Closed.contains(Change.id_) && (Change.reason_ & (DataChanged | USN_REASON_FILE_CREATE))
                    && !(Change.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) Writing.insert(Change.id_, LastRead);
                if (MultipleLinks || Existing.size() > 1 || (Change.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
                    if (Change.reason_ & (USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE | USN_REASON_RENAME_OLD_NAME
                        | USN_REASON_RENAME_NEW_NAME | USN_REASON_HARD_LINK_CHANGE | USN_REASON_SECURITY_CHANGE)) {
                        const bool Directory = Change.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
                        if (Directory && !HaveStructuralChange && (Resolved || (Change.reason_ & USN_REASON_FILE_DELETE))
                            && AppendSubtreeChange(*View, Change, std::move(Current), Filter, stopping_, Structural)) {
                            HaveStructuralChange = true;
                            continue;
                        }
                        Rebuild = true;
                        RebuildReason = Directory ? "directory-change" : "hard-link-change";
                        break;
                    }
                    if (Change.attributes_ & FILE_ATTRIBUTE_DIRECTORY) continue;
                }
                if (!MultipleLinks && Existing.size() <= 1 && !(Change.reason_ & ~KnownMetadataReasons)) {
                    if (!Current && HasDelta && !Previous.value()) continue;
                    if (Current) {
                        const bool Same = HasDelta ? Previous.value() && Previous.value()->path_ == Current->path_
                            && Previous.value()->size_ == Current->size_ && Previous.value()->modified_ == Current->modified_
                            && Previous.value()->attributes_ == Current->attributes_
                            : !Existing.empty() && View->base_->MatchesRow(Existing.front(), *Current);
                        if (Same) {
                            // A write can change the text while preserving size and last-write time.
                            if (content_ && (Change.reason_ & DataChanged)) ContentKeys.append({Change.id_, true, Closed.contains(Change.id_)});
                            continue;
                        }
                    }
                }
                Delta.append({Change.id_, std::move(Current)});
            }
            if (Rebuild) continue;
            const bool IncludesSubtree = !Structural.empty();
            if (IncludesSubtree) {
                QSet<FileKey> Covered;
                for (const auto& Record : std::as_const(Structural)) Covered.insert(Record.id_);
                Delta.removeIf([&](const auto& Record) { return Covered.contains(Record.id_); });
                Delta.append(std::move(Structural));
            }
            if (!Delta.empty()) {
                if (!Log.Append(Point.cursor_.next_, Delta, IncludesSubtree)) { Publish("error"); return; }
                {
                    QStringList Paths;
                    for (const auto& Record : Delta) {
                        for (const auto I : View->base_->Find(Record.id_)) Paths.append(View->base_->PathOf(I));
                        if (const auto Previous = View->changes_.value(Record.id_)) Paths.append(Previous->path_);
                        if (Record.row_) Paths.append(Record.row_->path_);
                        // 본문 쪽은 파일 키로 받는다. 같은 볼륨 안의 이름 변경·이동은 키가 같으므로 경로 없이도 따라간다.
                        // 내용이 바뀌지 않은 변경(이름 바꾸기·이동·특성)은 본문 쪽이 카탈로그 메타와 같으면 파일을 열지 않는다.
                        if (content_) {
                            constexpr auto Content = DataChanged | USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE | USN_REASON_STREAM_CHANGE
                                | USN_REASON_NAMED_DATA_OVERWRITE | USN_REASON_NAMED_DATA_EXTEND | USN_REASON_NAMED_DATA_TRUNCATION;
                            const auto Folding = Folded.constFind(Record.id_);
                            // 하위 트리 변경으로 함께 들어온 항목(USN 사유 없음)은 내용 변경으로 보고, 폴더를 훑어 얻었으므로 닫힌 것으로 본다.
                            ContentKeys.append({Record.id_, Folding == Folded.cend() || (Folding->reason_ & Content),
                                Folding == Folded.cend() || Closed.contains(Record.id_)});
                        }
                    }
                    emit Updated(Root, Paths, false);
                }
                auto New = std::make_shared<VolumeView>(*View);
                New->Apply(Delta);
                View = std::move(New);
                SavedUsn = Point.cursor_.next_;
                LastSave.restart();
                Merge = View->changes_.size() >= config_["merge"].toObject()["deltaEntries"].toInt();
            }
            // 바뀐 뷰를 함께 넘겨, 본문 쪽이 공개(Publish) 전에도 새 경로로 키를 풀게 한다.
            if (content_ && !ContentKeys.empty()) content_->NamesChanged(Root, NamesOf(View), ContentKeys, false);
            if (LastSave.elapsed() >= 60000 && SavedUsn != Point.cursor_.next_) {
                if (!Log.Append(Point.cursor_.next_, {})) { Publish("error"); return; }
                SavedUsn = Point.cursor_.next_;
                LastSave.restart();
            }
            const auto End = Journal.Position();
            Publish(End && End->id_ == Point.cursor_.id_ && End->next_ <= Point.cursor_.next_ ? "ready" : "catching-up");
            // 깨운 읽기 뒤에도 주기는 그대로 둔다. 변경 기록은 알림과 같은 때 남고(실측 0.1~0.6 ms), 쓰는 중인 파일은 OpenPoll이 맡는다.
            // 깨울 때마다 다음 주기를 당기면 D: 유휴 10분에 주기 읽기가 300 → 453회로 늘었다.
            const bool Active = FileSystem.compare("ReFS", Qt::CaseInsensitive) == 0 ? IndexWindowActive() : !Changes.empty();
            Delay = std::chrono::milliseconds(Tracking[Active ? "refsActiveMs" : "refsIdleMs"].toInt());
            if (!Writing.empty()) Delay = std::min<std::chrono::milliseconds>(Delay, OpenPoll);
            if (!Journal.WaitsForChanges() && (Before == Point.cursor_.next_ || Changes.empty())) {
                if (NotifyWake && !std::exchange(NotifyTried, true)) {
                    // 감시는 볼륨 루트(Journal의 volume_와 같은 디렉터리)에 건다. 루트가 하위 폴더면 그 폴더 밖 알림은 거른다.
                    auto Mount = QDir::cleanPath(QStorageInfo(Root).rootPath());
                    if (Mount.isEmpty()) Mount = Root;
                    Notify = std::make_unique<DirectoryWatch>(Mount, NotifyExclude, Mount.compare(Root, Qt::CaseInsensitive) ? Root : QString{});
                    if (!Notify->Active()) Notify.reset();
                    // 감시를 건 뒤 한 번 더 읽는다. 앞선 읽기와 감시 사이의 변경은 알림이 오지 않기 때문이다.
                    else { Woken = false; continue; }
                }
                Woken = Notify ? WaitForJournal() : (Wait(), false);
                if (!Notify) ++Polls;
                if (Woken) {
                    const auto Now = std::chrono::steady_clock::now();
                    const auto At = std::max(Now + WakeGather, LastRead + WakeInterval);
                    // 모으는 동안에도 멈춤·재구축 요청은 받는다(루프 머리에서 다시 확인한다).
                    WaitForSingleObject(journalWakes_[Slot], DWORD(std::chrono::ceil<std::chrono::milliseconds>(At - Now).count()));
                }
            }
        }
        // A structural change advanced the reader but was never applied to this segment.
        if (!Rebuild && SavedUsn != Point.cursor_.next_) Log.Append(Point.cursor_.next_, {});
    }
    std::vector<std::shared_ptr<const VolumeView>> IndexCatalog::snapshot() const
    {
        std::lock_guard Lock(mutex_);
        return volumes_;
    }
    bool IndexCatalog::RequestRebuild(const QString& Root)
    {
        std::lock_guard Lock(mutex_);
        if (stopping_) return false;
        for (qsizetype I = 0; I < states_.size(); ++I) {
            const auto V = states_[I].toObject();
            if (V["root"] == Root && (V["state"] == "ready" || V["state"] == "catching-up" || V["state"] == "stale")) {
                rebuilds_.insert(Root);
                if (journalWakes_[I]) SetEvent(journalWakes_[I]);
                wake_.notify_all();
                return true;
            }
        }
        return false;
    }

    bool IndexCatalog::RefreshContent(bool Rebuild)
    {
        std::lock_guard Lock(mutex_);
        if (!content_) return false;
        content_->Refresh(Rebuild);
        return true;
    }

    bool IndexCatalog::RelocateContent(const QString& Location, bool Move)
    {
        std::shared_ptr<ContentIndex> Content;
        {
            std::lock_guard Lock(mutex_);
            Content = content_;
        }
        return Content && Content->Relocate(Location, Move);
    }

    QJsonObject IndexCatalog::Stats() const
    {
        std::lock_guard Lock(mutex_);
        return {{"volumes", states_}, {"data", data_}, {"content", content_ ? content_->Status() : QJsonObject{{"state", "disabled"}}}};
    }
    std::optional<ContentSnapshot> IndexCatalog::SnapshotContent(const SearchRequest& Request, const std::atomic_bool& Stop,
        std::shared_ptr<std::atomic_bool> CursorCancel) const
    {
        if (service_) return {};
        std::shared_ptr<ContentIndex> Content;
        {
            std::lock_guard Lock(mutex_);
            Content = content_;
        }
        return Content ? Content->Snapshot(Request, Stop, std::move(CursorCancel)) : std::nullopt;
    }

    void NameCursor::advance(size_t SourceIndex, bool Delta, const std::atomic_bool& Stop)
    {
        auto& Source = sources_[SourceIndex];
        const auto& Selection = Source.selection_;
        const auto& Index = *Source.view_->base_;
        const auto Order = Selection.orderedRows_.empty() ? Index.Sorted(request_.sort_) : std::span<const quint32>(Selection.orderedRows_);
        auto& At = Delta ? Source.deltaAt_ : Source.baseAt_;
        const qsizetype Count = Delta ? Selection.delta_.size() : qsizetype(Order.size());
        while (At < Count && !Stop) {
            const auto Rank = request_.descending_ ? Count - 1 - At : At;
            ++At;
            if (Delta) { heads_.push({SourceIndex, true, Selection.delta_[Rank]}); return; }
            if (Selection.nameRanks_ && !request_.descending_ && Rank % 8 == 0 && Rank + 8 <= Count
                && !Selection.base_.bits()[Rank / 8]) { At += 7; continue; }
            const auto I = Order[Rank];
            if (I < Selection.base_.size() && Selection.base_.testBit(Selection.nameRanks_ ? Rank : I)) {
                heads_.push({SourceIndex, false, Index.Row(I)});
                return;
            }
        }
    }

    bool NameCursor::Build(const std::vector<std::shared_ptr<const VolumeView>>& Views, const std::atomic_bool& Stop,
        const std::function<bool(const SearchRow&)>& Visible)
    {
        qsizetype Bytes = 0;
        for (const auto& View : Views) {
            if (Stop) return false;
            if (!View || !View->base_) continue;
            auto Selected = View->base_->Select(request_, Stop, View->hidden_, View->sorted_, Visible);
            if (!Selected.count_) continue;
            Bytes += (Selected.base_.size() + 7) / 8 + qsizetype(Selected.orderedRows_.capacity() * sizeof(quint32))
                + Selected.delta_.capacity() * sizeof(SearchRow);
            for (const auto& Row : Selected.delta_) Bytes += Row.path_.size() * sizeof(QChar);
            if (Bytes > 32 * 1024 * 1024) return false;
            total_ += Selected.count_;
            sources_.push_back({View, std::move(Selected)});
            advance(sources_.size() - 1, false, Stop);
            advance(sources_.size() - 1, true, Stop);
        }
        return !Stop;
    }

    std::optional<SearchPage> NameCursor::Read(quint32 Offset, quint32 Limit, const std::atomic_bool& Stop,
        const std::function<bool(const SearchRow&)>& Visible)
    {
        if (Offset < position_) return {};
        SearchPage Page{total_};
        if (Offset >= total_) return Page;
        qsizetype Bytes = 20;
        while (!heads_.empty() && Page.rows_.size() < Limit && !Stop) {
            const auto Item = heads_.top();
            if (position_ >= Offset) {
                Bytes += 24 + Item.row_.path_.toUtf8().size();
                if (Bytes > MaxPayload) break;
                if (Visible && !Visible(Item.row_)) return {};
                Page.rows_.append(Item.row_);
            }
            heads_.pop();
            ++position_;
            advance(Item.source_, Item.delta_, Stop);
        }
        return Stop ? std::nullopt : std::optional(std::move(Page));
    }

    SearchPage SearchVolumes(const std::vector<std::shared_ptr<const VolumeView>>& Views, const SearchRequest& Request,
        const std::atomic_bool& Stop, const std::function<bool(const SearchRow&)>& Visible)
    {
        NameCursor Cursor(Request);
        if (!Cursor.Build(Views, Stop, Visible)) return {};
        return Cursor.Read(Request.offset_, Request.limit_, Stop).value_or(SearchPage{});
    }
    std::optional<quint64> IndexCatalog::Folder(const QString& Path) const
    {
        for (const auto& View : snapshot()) {
            if (View && View->base_) if (const auto Size = View->Folder(Path)) return Size;
        }
        return {};
    }
}
