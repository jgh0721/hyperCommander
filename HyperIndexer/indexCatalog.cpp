#include "stdafx.h"
#include "indexCatalog.hpp"
#include "content/contentNames.hpp"
#include "indexConfig.hpp"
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
#include <limits>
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

    namespace
    {
        constexpr auto DataChanged = USN_REASON_DATA_OVERWRITE | USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION;
        constexpr auto ContentChanged = DataChanged | USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE | USN_REASON_STREAM_CHANGE
            | USN_REASON_NAMED_DATA_OVERWRITE | USN_REASON_NAMED_DATA_EXTEND | USN_REASON_NAMED_DATA_TRUNCATION;
        constexpr auto RenameReasons = USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME;

        QString ParentPath(const QString& Path)
        {
            auto Parent = order::Directory(Path).toString();
            if (Parent.size() == 2 && Parent[1] == ':') Parent += '/';
            return Parent;
        }

        bool HasHiddenAncestor(const QString& Path, const QString& Root, QHash<QString, bool>& Known)
        {
            QStringList Checked;
            bool Hidden = false;
            for (auto Parent = ParentPath(Path); Within(Parent, Root) && Parent.compare(Root, Qt::CaseInsensitive);
                Parent = ParentPath(Parent)) {
                const auto Cached = Known.constFind(Parent);
                if (Cached != Known.cend()) {
                    Hidden = *Cached;
                    break;
                }
                Checked.append(Parent);
                const auto Native = QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(Parent);
                const auto Attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(Native.utf16()));
                if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) {
                    Hidden = true;
                    break;
                }
            }
            for (const auto& Parent : Checked) Known.insert(Parent, Hidden);
            return Hidden;
        }

        TreeEntry EntryOf(const SearchRow& Row, FileKey Parent, EntryKind Kind = EntryKind::Present)
        {
            return {Parent, order::Leaf(Row.path_).toUtf8(), Row.size_, Row.modified_, Row.attributes_, Kind};
        }

        struct PendingEntry {
            FileChange event_;
            std::optional<SearchRow> old_, current_;
            bool directory_ = false, excluded_ = false, inheritedExclusion_ = false;
        };

        bool AddEnumeration(const VolumeView& View, const PendingEntry& Folder, const ScopeRules& Filter, const ChangeJournal& Journal,
            QHash<FileKey, DeltaRecord>& Delta, const QHash<FileKey, QString>& CurrentPaths, const std::atomic_bool& Stop)
        {
            const auto Key = Folder.event_.id_;
            const auto& Path = Folder.current_->path_;
            CollectedTree Tree;
            const bool Read = (Folder.current_->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)
                || CollectDirectory(Path, Filter, Tree, Stop, VolumeRoot, UINT_MAX, Key);
            if (!Read && (Stop || Tree.Count())) return false;
            if (!Read) {
                bool MultipleLinks = false;
                const auto Current = Journal.Current(Key, MultipleLinks);
                if (Current && Current->path_ != Path) {
                    // The old pathname can name a different directory now.
                    // Preserve children for the next update of this subtree.
                    Delta[Key].entry_.size_ = IncompleteFolder;
                    return true;
                }
            }
            if (Read && Tree.skippedDirectories_ && !Stop) {
                // A child can be renamed after its parent listed it. Retry
                // the incomplete walk once before dropping unseen rows.
                CollectedTree Retry;
                if (CollectDirectory(Path, Filter, Retry, Stop, VolumeRoot, UINT_MAX, Key)
                    && Retry.skippedDirectories_ < Tree.skippedDirectories_)
                    Tree = std::move(Retry);
            }
            Delta[Key].entry_.size_ = Read ? 0 : IncompleteFolder;
            for (const auto I : Tree.incomplete_) Tree.sizes_[I] = IncompleteFolder;
            QSet<FileKey> Seen{Key};
            for (size_t I = 0; I < Tree.Count(); ++I) {
                const auto Item = Tree.Row(I);
                if (Stop || Seen.contains(Item.id_) || View.base_->Find(Item.id_).size() > 1) return false;
                Seen.insert(Item.id_);
                const auto Current = CurrentPaths.constFind(Item.id_);
                if (Current != CurrentPaths.cend() && !Within(Current.value(), Path)) continue;
                const auto Parent = Item.parent_ == VolumeRoot ? Key : Tree.Row(Item.parent_).id_;
                Delta.insert(Item.id_, {Item.id_, {Parent, Tree.Name(I).toByteArray(), Item.size_, Item.modified_, Item.attributes_}});
            }
            return View.VisitTree(Key, [&](VolumeView::Node Child) {
                if (!Seen.contains(Child.key_) && !Delta.contains(Child.key_)) {
                    const auto Current = CurrentPaths.constFind(Child.key_);
                    if (Current == CurrentPaths.cend() || Within(*Current, Path))
                        Delta.insert(Child.key_, {Child.key_, {{}, {}, 0, 0, 0, EntryKind::Deleted}});
                }
                return !Stop;
            }, Stop, true);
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
        std::shared_ptr<ContentIndex> Old, Props;
        {
            std::lock_guard Lock(mutex_);
            for (const auto Event : journalWakes_) if (Event) CloseHandle(Event);
            journalWakes_.clear();
            Old.swap(content_);
            Props.swap(props_);
        }
        if (Old) Old->Stop();
        if (Props) Props->Stop();
    }
    void IndexCatalog::publishNames(const QString& Root, const std::shared_ptr<const ContentNames>& Names,
        const QList<ContentKeyChange>& Changes, bool Rebuilt)
    {
        if (content_) content_->NamesChanged(Root, Names, Changes, Rebuilt);
        if (props_) props_->NamesChanged(Root, Names, Changes, Rebuilt);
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
        props_ = std::make_shared<ContentIndex>(Data, IndexConfig::Properties(Data), Roots, Roots, ContentIndex::Kind::Properties);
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
                const auto Last = states_[Slot].toObject();
                states_[Slot] = QJsonObject{{"root", Root}, {"volume", Guid}, {"state", "offline"},
                    {"publication", Last["publication"].toInteger() + (Last["state"] != "offline")}};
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
        const bool IncludeHidden = config_["hiddenAndSystem"].toBool();
        const ScopeRules Filter(Exclude, IncludeHidden, unsigned(config_["threads"].toInt()));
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
        // catching-up ↔ ready는 변경 묶음을 처리하는 동안 변경 기록이 더 쌓였는지만 본다(색인 범위 밖의 쓰기도 포함). 바쁜 볼륨에서는
        // 읽을 때마다 바뀌어 호스트 C:에서 분당 350~520줄이 기록되었다. 기록에는 5초 넘게 이어진 따라잡기와 그 끝(ready)만 남긴다.
        // 그 밖의 상태(building·stale·error 등)는 지금처럼 바뀔 때마다 남긴다(재구축 사유 집계가 stale 줄을 센다).
        QString Logged = QStringLiteral("building");
        std::optional<std::chrono::steady_clock::time_point> BehindSince;
        const auto Publish = [&](const QString& State, const QString& Reason = {}) {
            Ready = State == "ready";
            Published = State;
            const auto Now = std::chrono::steady_clock::now();
            if (State != "catching-up") BehindSince.reset();
            else if (!BehindSince) BehindSince = Now;
            std::lock_guard Lock(mutex_);
            const bool Log = State == "catching-up" ? Logged != State && Now - *BehindSince >= std::chrono::seconds(5)
                : State == "ready" ? Logged != State : states_[Slot].toObject()["state"] != State;
            if (Log) {
                LogState(Data, config_["log"].toObject()["level"].toString(), Root, State, Reason);
                Logged = State;
            }
            // 체크포인트 세대는 증분 게시 때 바뀌지 않는다. 통계만 갱신하는 깨우기는 제외한다.
            const auto Next = State == "error" ? nullptr : View;
            const auto Publication = states_[Slot].toObject()["publication"].toInteger() + (volumes_[Slot] != Next);
            states_[Slot] = QJsonObject{{"root", Root}, {"volume", Guid}, {"state", State}, {"generation", qint64(Point.generation_)},
                {"publication", Publication},
                {"filesystem", FileSystem}, {"collector", View->base_ ? View->base_->Collector() : QString{}},
                {"buildMs", BuildMs}, {"waitJournal", Journal.WaitsForChanges()}, {"pollMs", qint64(Delay.count())},
                {"segmentBytes", View->base_ ? QFileInfo(File(Point.generation_)).size() : 0},
                {"tracking", Point.cursor_.id_ ? "usn" : "directory"}, {"entries", View->base_ ? qint64(View->EntryCount()) : 0},
                // 알림 깨우기: notify = 감시가 걸려 있음, wakes = 알림으로 깨어 읽은 수, polls = 주기 읽기 수, ignoredWakes = 제외 경로만 바뀐 알림.
                {"notify", Notify && Notify->Active()}, {"wakes", qint64(Wakes)}, {"polls", qint64(Polls)}, {"ignoredWakes", qint64(IgnoredWakes)}};
            volumes_[Slot] = Next;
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
                View->ApplyTree(Saved);
                Publish("catching-up");
                // 시작할 때: 꺼져 있던 동안·비정상 종료 뒤의 변경을 본문 쪽이 이 볼륨만 맞춘다(Reconcile).
                publishNames(Root, NamesOf(View), {}, true);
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
                if (Merge && !View->Compact(File(Generation), stopping_)) {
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
                publishNames(Root, NamesOf(View), {}, !Merge);
                if (Old && !Merge) emit Updated(Root, {}, true, {});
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
                if (Change.parent_ != ScopeRootKey && (!(Change.reason_ & USN_REASON_RENAME_OLD_NAME)
                    || (Change.reason_ & USN_REASON_RENAME_NEW_NAME) || Item.parent_ == ScopeRootKey))
                    Item.parent_ = Change.parent_;
                Item.reason_ |= Change.reason_;
                if (Change.reason_ & USN_REASON_CLOSE) Closed.insert(Change.id_);
                else Closed.remove(Change.id_);
            }
            // 닫혔거나 지워진 파일은 놓고, 오래된 것은 버린다. 새로 쓰는 중인 파일은 아래에서 색인 대상일 때만 넣는다.
            Writing.removeIf([&](const auto& Entry) {
                const auto Folding = Folded.constFind(Entry.key());
                return Entry.value() + OpenWindow <= LastRead
                    || (Folding != Folded.cend() && (Closed.contains(Entry.key()) || (Folding->reason_ & USN_REASON_FILE_DELETE)));
            });

            QList<PendingEntry> Pending;
            QList<ContentKeyChange> ContentKeys;
            QHash<QString, FileKey> CurrentDirectories;
            QHash<FileKey, QString> CurrentPaths;
            QHash<QString, bool> HiddenAncestors;
            for (const auto& Change : std::as_const(Folded)) {
                if (stopping_) return;
                const auto BaseRows = View->base_->Find(Change.id_);
                const auto Prior = View->entries_.constFind(Change.id_);
                const auto Known = !BaseRows.empty() || Prior != View->entries_.cend();
                bool MultipleLinks = false;
                auto Current = Journal.Current(Change.id_, MultipleLinks);
                if (!Current && (Change.reason_ & (USN_REASON_FILE_CREATE | USN_REASON_RENAME_NEW_NAME))
                    && !(Change.reason_ & USN_REASON_FILE_DELETE))
                    Current = Journal.Current(Change.id_, MultipleLinks);
                auto Old = Known ? View->ActualRow(Change.id_) : std::nullopt;
                if (Current && !Current->path_.compare(Root, Qt::CaseInsensitive)) continue;
                const bool Directory = (Change.attributes_ & FILE_ATTRIBUTE_DIRECTORY)
                    || (Current && (Current->attributes_ & FILE_ATTRIBUTE_DIRECTORY))
                    || (Old && (Old->attributes_ & FILE_ATTRIBUTE_DIRECTORY));
                if (!Current && Old && Directory && (Change.reason_ & USN_REASON_SECURITY_CHANGE)
                    && !(Change.reason_ & USN_REASON_FILE_DELETE))
                    Current = Old;
                const bool InRoot = Current && Within(Current->path_, Root);
                bool Excluded = Current && (!InRoot
                    || Filter.Excludes(Current->path_, order::Leaf(Current->path_).toString(), Current->attributes_, true)
                    || (!IncludeHidden && HasHiddenAncestor(Current->path_, Root, HiddenAncestors)));
                bool InheritedExclusion = false;
                if (Excluded && InRoot && (!Directory || !Known)
                    && (Change.reason_ & (USN_REASON_FILE_CREATE | RenameReasons | DataChanged))) {
                    const auto Leaf = order::Leaf(Current->path_).toUtf8();
                    const auto Parent = Prior != View->entries_.cend() ? Prior->parent_
                        : BaseRows.empty() ? ScopeRootKey : View->BaseParent(BaseRows.front());
                    const auto PreviousLeaf = Prior != View->entries_.cend() ? QByteArrayView(Prior->name_)
                        : BaseRows.empty() ? QByteArrayView{} : View->base_->FileName(BaseRows.front());
                    const bool Changed = !Known || (Change.reason_ & (USN_REASON_FILE_CREATE | DataChanged))
                        || (Parent != Change.parent_ || PreviousLeaf != Leaf);
                    // If only an ancestor excludes a newly observed child, keep its
                    // parent link. A later move of that ancestor can reveal the child
                    // without a second journal record for the child itself.
                    InheritedExclusion = Changed
                        && !Filter.Excludes(Current->path_, order::Leaf(Current->path_).toString(), Current->attributes_, false);
                    if (InheritedExclusion) Excluded = false;
                }
                // A rename or an open handle can make the ID temporarily
                // unavailable. Only the deletion record can retire a missing row.
                if (!Current && !(Change.reason_ & (USN_REASON_FILE_DELETE | USN_REASON_HARD_LINK_CHANGE))) continue;
                if (!Known && (!Current || Excluded)) continue;
                if (Excluded && !Old) {
                    if (Prior != View->entries_.cend() && Prior->kind_ != EntryKind::Present) continue;
                    const auto Parent = Prior != View->entries_.cend() ? Prior->parent_ : View->BaseParent(BaseRows.front());
                    // Suppression inherited from a parent can disappear later in this
                    // batch. Keep an explicit record for a child that moved or is
                    // excluded by its own current attributes, name or path.
                    if (Parent != ScopeRootKey && Parent == Change.parent_ && !(Change.reason_ & RenameReasons)
                        && !Filter.Excludes(Current->path_, order::Leaf(Current->path_).toString(), Current->attributes_, false))
                        continue;
                }
                const bool FileClosed = Closed.contains(Change.id_);
                if (Notify && Current && !Excluded && !InheritedExclusion && !Directory && !FileClosed
                    && (Change.reason_ & (DataChanged | USN_REASON_FILE_CREATE))) Writing.insert(Change.id_, LastRead);
                if (!Directory && (Change.reason_ & ContentChanged))
                    ContentKeys.append({Change.id_, true, FileClosed});
                // ReFS can report HARD_LINK_CHANGE for data changes on a
                // single-link file. Rebuild only when aliases are observed.
                const bool Aliases = MultipleLinks || BaseRows.size() > 1;
                if (Aliases && (Change.reason_ & (USN_REASON_HARD_LINK_CHANGE | USN_REASON_FILE_CREATE
                    | USN_REASON_FILE_DELETE | RenameReasons))) {
                    Rebuild = true;
                    RebuildReason = "hard-link-change";
                    continue;
                }
                // Metadata shared by multiple existing names still requires a new base to preserve all aliases.
                if ((MultipleLinks || BaseRows.size() > 1) && Current && Old &&
                    (Old->size_ != Current->size_ || Old->modified_ != Current->modified_ || Old->attributes_ != Current->attributes_)) {
                    Rebuild = true;
                    RebuildReason = "hard-link-change";
                    continue;
                }
                if (MultipleLinks || BaseRows.size() > 1) continue;
                if (Current) {
                    CurrentPaths.insert(Change.id_, Current->path_);
                    if (Directory && !Excluded) CurrentDirectories.insert(Current->path_, Change.id_);
                }
                const bool RetryWalk = Directory && (Change.reason_ & (RenameReasons | USN_REASON_FILE_CREATE))
                    && View->HasIncompleteTree(Change.id_);
                if (Current && Old && !Excluded && Current->path_ == Old->path_ && Current->size_ == Old->size_
                    && Current->modified_ == Old->modified_ && Current->attributes_ == Old->attributes_
                    && !RetryWalk && (!Directory || !(Change.reason_ & USN_REASON_SECURITY_CHANGE))) continue;
                Pending.append({Change, std::move(Old), std::move(Current), Directory, Excluded, InheritedExclusion});
            }
            const auto PublishInterim = [&] {
                QHash<FileKey, std::optional<SearchRow>> Files;
                for (const auto& Item : std::as_const(Pending)) {
                    if (Item.directory_) continue;
                    const auto Key = Item.event_.id_;
                    Files.insert(Key, (Item.excluded_ || Item.inheritedExclusion_) ? std::nullopt : Item.current_);
                    ContentKeys.append({Key, false, Closed.contains(Key)});
                }
                if (ContentKeys.isEmpty()) return;
                // A pending full rebuild can wait several minutes. Give content the
                // current file metadata, including files in new directories, while
                // the journal and public name view remain at their checkpoint.
                publishNames(Root, ContentNamesOf(View, std::move(Files)), ContentKeys, false);
            };
            if (Rebuild) {
                PublishInterim();
                continue;
            }

            std::stable_sort(Pending.begin(), Pending.end(), [](const PendingEntry& A, const PendingEntry& B) {
                const auto Depth = [](const PendingEntry& Item) {
                    return Item.directory_ && Item.current_ ? Item.current_->path_.count('/') : std::numeric_limits<qsizetype>::max();
                };
                return Depth(A) < Depth(B);
            });
            QHash<QString, QString> ExcludedBranches;
            for (const auto& Item : std::as_const(Pending))
                if (Item.directory_ && Item.excluded_ && Item.old_)
                    ExcludedBranches.insert(Item.old_->path_.toCaseFolded(), Item.current_->path_);

            QHash<FileKey, DeltaRecord> ChangesById;
            QList<const PendingEntry*> Enumerations;
            QSet<FileKey> Structural;
            for (const auto& Item : std::as_const(Pending)) {
                const auto Key = Item.event_.id_;
                const auto& Row = Item.current_;
                const bool AtNewPath = Row && (!Item.old_ || Row->path_ != Item.old_->path_);
                if (!Row || Item.excluded_) {
                    // A shell move into an excluded tree can also produce records for
                    // its descendants. The folder already hides their old rows, and a
                    // later return enumerates the directory as it then exists.
                    bool Covered = false;
                    if (Item.old_ && !ExcludedBranches.isEmpty()) {
                        for (auto Parent = ParentPath(Item.old_->path_); Within(Parent, Root) && Parent.compare(Root, Qt::CaseInsensitive);
                            Parent = ParentPath(Parent)) {
                            const auto Branch = ExcludedBranches.constFind(Parent.toCaseFolded());
                            if (Branch != ExcludedBranches.cend() && (!Row || Within(Row->path_, *Branch))) {
                                Covered = true;
                                break;
                            }
                        }
                    }
                    if (Covered) continue;

                    TreeEntry Entry;
                    Entry.kind_ = Item.excluded_ ? EntryKind::Excluded : EntryKind::Deleted;
                    Entry.attributes_ = Item.event_.attributes_;
                    ChangesById.insert(Key, {Key, std::move(Entry)});
                    if (Item.directory_) Structural.insert(Key);
                    continue;
                }
                const auto Directory = ParentPath(Row->path_);
                FileKey Parent = ScopeRootKey;
                if (Directory.compare(Root, Qt::CaseInsensitive)) {
                    const auto BatchParent = CurrentDirectories.constFind(Directory);
                    if (BatchParent != CurrentDirectories.cend()) Parent = *BatchParent;
                    else if (Item.event_.parent_ != ScopeRootKey
                        && !View->ActualPath(Item.event_.parent_).compare(Directory, Qt::CaseInsensitive))
                        Parent = Item.event_.parent_;
                    // The old snapshot can still resolve a different directory at
                    // this pathname after a move or replacement in the same batch.
                    else if (const auto CurrentParent = Journal.KeyAt(Directory)) Parent = *CurrentParent;
                    else if (const auto Found = View->Locate(Directory)) Parent = Found->key_;
                    else Parent = Item.event_.parent_;
                    // A zero key is reserved for the configured root, never an unresolved parent.
                    if (Parent == ScopeRootKey) continue;
                }
                auto Entry = EntryOf(*Row, Parent);
                if (Item.directory_) {
                    const auto Previous = View->entries_.constFind(Key);
                    if (Previous != View->entries_.cend() && Previous->Incomplete()) Entry.size_ = IncompleteFolder;
                    else {
                        const auto BaseRows = View->base_->Find(Key);
                        const auto& Incomplete = View->base_->IncompleteFolders();
                        if (!BaseRows.empty() && std::binary_search(Incomplete.begin(), Incomplete.end(), BaseRows.front()))
                            Entry.size_ = IncompleteFolder;
                    }
                }
                const bool IncompleteMove = (AtNewPath || (Item.event_.reason_ & RenameReasons))
                    && (Entry.Incomplete() || View->HasIncompleteTree(Key));
                ChangesById.insert(Key, {Key, std::move(Entry)});
                if (!Item.directory_) continue;

                const auto OldPath = Item.old_ ? Item.old_->path_ : QString{};
                const auto Prior = View->entries_.constFind(Key);
                const bool Rediscovered = !Item.old_ && ((Item.event_.reason_ & (RenameReasons | USN_REASON_BASIC_INFO_CHANGE))
                    || (Prior != View->entries_.cend() && Prior->kind_ != EntryKind::Present));
                const bool RuleChanged = AtNewPath && !OldPath.isEmpty() &&
                    (Filter.RulesBelow(OldPath) || Filter.RulesBelow(Row->path_));
                const bool WildcardReveal = AtNewPath && Filter.WildcardBelow(OldPath);
                const bool ReparseChanged = Item.old_ && ((Item.old_->attributes_ ^ Row->attributes_) & FILE_ATTRIBUTE_REPARSE_POINT);
                // A directory can move again between reading its journal record and
                // opening it for enumeration. A following rename can complete that walk.
                const bool Walk = Rediscovered || RuleChanged || WildcardReveal || ReparseChanged || IncompleteMove
                    || (Item.event_.reason_ & USN_REASON_SECURITY_CHANGE);
                if (AtNewPath || Walk) Structural.insert(Key);
                if (Walk) {
                    Enumerations.append(&Item);
                } else if (AtNewPath && !OldPath.isEmpty() && Filter.HasWildcards()) {
                    View->VisitTree(Key, [&](VolumeView::Node Child) {
                        if (ChangesById.contains(Child.key_) || CurrentPaths.contains(Child.key_)) return !stopping_;
                        const auto Old = Child.baseRow_ == VolumeRoot ? View->ActualRow(Child.key_)
                            : std::optional(View->ActualRow(Child.baseRow_));
                        if (!Old) return !stopping_;
                        const auto Path = Row->path_ + Old->path_.mid(OldPath.size());
                        if (Filter.Excludes(Path, order::Leaf(Path).toString(), Old->attributes_, true))
                            ChangesById.insert(Child.key_, {Child.key_, {{}, {}, 0, 0, Old->attributes_, EntryKind::Excluded}});
                        return !stopping_;
                    }, stopping_);
                }
            }
            if (!Enumerations.empty()) {
                // Leave the committed cursor at the batch read before enumeration.
                // The next read replays every event that occurred during the walk.
                const auto Fence = Journal.Position();
                if (!Fence || Fence->id_ != Point.cursor_.id_ || Fence->first_ > Point.cursor_.next_) {
                    Rebuild = true;
                    RebuildReason = "journal-read";
                    PublishInterim();
                    continue;
                }
                for (const auto* Item : Enumerations) {
                    if (AddEnumeration(*View, *Item, Filter, Journal, ChangesById, CurrentPaths, stopping_)) continue;
                    if (stopping_) return;
                    Rebuild = true;
                    RebuildReason = "hard-link-change";
                    break;
                }
                if (Rebuild) {
                    PublishInterim();
                    continue;
                }
            }
            // A walk proves which children still exist. Retain their unchanged
            // base rows so a restored subtree does not become a large query delta.
            ChangesById.removeIf([&](const auto& Change) {
                const auto& Record = Change.value();
                const auto& Entry = Record.entry_;
                if (Entry.kind_ != EntryKind::Present || (Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) return false;
                const auto Prior = View->entries_.constFind(Record.id_);
                if (Prior != View->entries_.cend()) {
                    return Prior->kind_ == EntryKind::Present && Prior->parent_ == Entry.parent_ && Prior->name_ == Entry.name_
                        && Prior->size_ == Entry.size_ && Prior->modified_ == Entry.modified_ && Prior->attributes_ == Entry.attributes_;
                }
                const auto Rows = View->base_->Find(Record.id_);
                if (Rows.size() != 1) return false;
                const auto I = Rows.front();
                return View->BaseParent(I) == Entry.parent_ && View->base_->FileName(I) == Entry.name_
                    && View->base_->Size(I) == Entry.size_ && View->base_->Modified(I) == Entry.modified_
                    && View->base_->Attributes(I) == Entry.attributes_;
            });
            QStringList Paths, Subtrees;
            if (!ChangesById.empty()) {
                QList<DeltaRecord> Delta = ChangesById.values();
                auto NextView = std::make_shared<VolumeView>(*View);
                NextView->ApplyTree(Delta);
                if (!Log.Append(Point.cursor_.next_, Delta)) { Publish("error"); return; }

                for (const auto& Record : std::as_const(Delta)) {
                    const auto Key = Record.id_;
                    const bool Subtree = Structural.contains(Key);
                    // The enclosing folder notification covers enumerated descendants.
                    if (!Subtree && !Folded.contains(Key)) continue;
                    auto& Changed = Subtree ? Subtrees : Paths;
                    if (const auto Before = View->ActualPath(Key); !Before.isEmpty()) Changed.append(Before);
                    if (const auto After = NextView->ActualPath(Key); !After.isEmpty()) Changed.append(After);
                    ContentKeys.append({Key, false, Subtree || Closed.contains(Key), Subtree});
                }
                Paths.removeDuplicates();
                Subtrees.removeDuplicates();
                View = std::move(NextView);
                SavedUsn = Point.cursor_.next_;
                LastSave.restart();
                const auto Policy = config_["merge"].toObject();
                Merge = View->entries_.size() >= Policy["deltaEntries"].toInt(100000)
                    || (View->displacedCount_ && quint64(View->displacedCount_) * 100
                        >= quint64(View->base_->Count()) * Policy["displacedPercent"].toInt(20));
            }
            // 바뀐 뷰를 함께 넘겨, 본문 쪽이 공개(Publish) 전에도 새 경로로 키를 풀게 한다.
            if (!ContentKeys.empty()) publishNames(Root, NamesOf(View), ContentKeys, false);
            if (LastSave.elapsed() >= 60000 && SavedUsn != Point.cursor_.next_) {
                if (!Log.Append(Point.cursor_.next_, {})) { Publish("error"); return; }
                SavedUsn = Point.cursor_.next_;
                LastSave.restart();
            }
            const auto End = Journal.Position();
            Publish(End && End->id_ == Point.cursor_.id_ && End->next_ <= Point.cursor_.next_ ? "ready" : "catching-up");
            if (!Paths.isEmpty() || !Subtrees.isEmpty()) emit Updated(Root, Paths, false, Subtrees);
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
                // 새 이름 뷰를 게시할 때 해당 볼륨의 태그만 대조한다. 이전 뷰로 전체 볼륨을 다시 읽지 않는다.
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

    bool IndexCatalog::Named(const meta::FileKey& File) const
    {
        for (const auto& View : snapshot()) {
            if (!View || !View->base_) continue;
            if (const auto Node = View->Locate(File.path_))
                return File.fileId_ == QByteArrayView(reinterpret_cast<const char*>(&Node->key_), sizeof(FileKey));
        }
        return false;
    }

    std::shared_ptr<const ContentIndex> IndexCatalog::Bodies() const
    {
        std::lock_guard Lock(mutex_);
        return service_ ? nullptr : content_;
    }

    std::shared_ptr<const ContentIndex> IndexCatalog::Properties() const
    {
        std::lock_guard Lock(mutex_);
        return props_;
    }

    QJsonObject IndexCatalog::Stats() const
    {
        std::lock_guard Lock(mutex_);
        return {{"volumes", states_}, {"data", data_}, {"properties", props_ ? props_->Status()["state"].toString() : QStringLiteral("disabled")},
            {"content", content_ ? content_->Status() : QJsonObject{{"state", "disabled"}}}};
    }
    std::optional<ContentSnapshot> IndexCatalog::SnapshotContent(const SearchRequest& Request, const std::atomic_bool& Stop,
        std::shared_ptr<std::atomic_bool> CursorCancel) const
    {
        const auto Content = Bodies();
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
            const auto I = request_.sort_ == SortColumn::Path && Selection.orderedRows_.empty() && !Source.view_->PathParts().empty()
                ? Source.view_->PathRowAt(size_t(Rank)) : Order[Rank];
            if (I < Selection.base_.size() && Selection.base_.testBit(Selection.nameRanks_ ? Rank : I)) {
                auto Row = Source.view_->displacedCount_ ? Source.view_->ActualRow(I) : Index.Row(I);
                heads_.push({SourceIndex, false, std::move(Row)});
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
            auto Selected = View->Select(request_, Stop, Visible);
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
