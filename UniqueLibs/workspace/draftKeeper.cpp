#include "stdafx.h"
#include "draftKeeper.hpp"
#include "finishBy.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/unifiedConfig.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QLockFile>
#include <QtConcurrentRun>

namespace hc::workspace {
namespace {
// 시간과 크기가 같은 교체도 구별해야 한다. 암호문만 읽고 UI 스레드에서는 파일을 열지 않는다.
QByteArray version(const QString& Path) {
    QFile File(Path);
    if (!File.exists()) return "missing";
    QCryptographicHash Hash(QCryptographicHash::Sha256);
    if (!File.open(QIODevice::ReadOnly) || !Hash.addData(&File)) return {};
    return Hash.result();
}

void remember(QList<DraftKey>& Keys, const DraftKey& Key) {
    if (!Keys.contains(Key)) Keys.append(Key);
}
}

DraftKeeper::DraftKeeper(QString File, int Days, QObject* Parent, Clock Now)
    : QObject(Parent), file_(std::move(File)), days_(Days), now_(std::move(Now)), batch_{DraftStore(file_, Days)} {
    timer_.setSingleShot(true);
    save_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &DraftKeeper::CheckTime);
    connect(&save_, &QTimer::timeout, this, &DraftKeeper::write);
    connect(&worker_, &QFutureWatcher<Batch>::finished, this, &DraftKeeper::finish);
}

DraftKeeper::~DraftKeeper() {
    if (running_) worker_.waitForFinished();
}

void DraftKeeper::Start(QStringList Open) {
    if (nextCheck_.isValid()) return;
    SetOpenTabs(std::move(Open));
    expire();
    schedule();
}

void DraftKeeper::SetOpenTabs(QStringList Open) { open_ = std::move(Open); }

void DraftKeeper::Watch(DraftKey Key, Reader Read, QObject* Owner) {
    Unwatch(Key.tab_, Key.kind_);
    Watcher Item{Key, std::move(Read)};
    if (Owner) Item.owner_ = connect(Owner, &QObject::destroyed, this, [this, Key] { Unwatch(Key.tab_, Key.kind_); });
    watches_.append(std::move(Item));
}

void DraftKeeper::Unwatch(const QString& Tab, const QString& Kind) {
    watches_.removeIf([&](const Watcher& Item) {
        if (Item.key_.tab_ != Tab || Item.key_.kind_ != Kind) return false;
        disconnect(Item.owner_);
        return true;
    });
}

void DraftKeeper::Changed(const QString& Tab, const QString& Kind) {
    for (auto& Item : watches_) {
        if (Item.key_.tab_ != Tab || Item.key_.kind_ != Kind) continue;
        Item.due_ = now_().addSecs(1);
        schedule();
        break;
    }
}

std::optional<Draft> DraftKeeper::Get(const DraftKey& Key) const { return batch_.store_.Get(Key); }

void DraftKeeper::Touch(const DraftKey& Key) {
    enqueue([Key, Now = now_()](Batch& B) {
        if (auto Value = B.store_.Get(Key)) {
            Value->touched_ = Now;
            if (B.store_.Put(*Value)) B.rejected_.removeAll(Key);
            else remember(B.rejected_, Key);
            remember(B.pending_, Key);
        }
    });
}

void DraftKeeper::forget(const QString& Tab, const QString& Workspace) {
    const auto Matches = [=](const DraftKey& Key) {
        return Tab.isEmpty() ? Key.workspace_ == Workspace : Key.tab_ == Tab;
    };
    watches_.removeIf([&](const Watcher& Item) {
        if (!Matches(Item.key_)) return false;
        disconnect(Item.owner_);
        return true;
    });
    enqueue([=](Batch& B) {
        if (Tab.isEmpty()) B.store_.RemoveWorkspace(Workspace);
        else B.store_.RemoveTab(Tab);
        B.pending_.removeIf(Matches);
        B.rejected_.removeIf(Matches);
    });
}

void DraftKeeper::RemoveTab(const QString& Tab) {
    open_.removeAll(Tab);
    forget(Tab, {});
}

void DraftKeeper::RemoveWorkspace(const QString& Workspace) { forget({}, Workspace); }

void DraftKeeper::MoveTab(const QString& Tab, const QString& Workspace) {
    for (auto& Item : watches_) if (Item.key_.tab_ == Tab) Item.key_.workspace_ = Workspace;
    enqueue([=](Batch& B) {
        B.store_.MoveTab(Tab, Workspace);
        for (auto* Keys : {&B.pending_, &B.rejected_})
            for (auto& Key : *Keys) if (Key.tab_ == Tab) Key.workspace_ = Workspace;
        for (const auto& Item : B.store_.All()) if (Item.key_.tab_ == Tab) remember(B.pending_, Item.key_);
    });
}

void DraftKeeper::SetDays(int Days) {
    const bool Toggle = (days_ == 0) != (Days == 0);
    days_ = Days;
    enqueue([Days](Batch& B) { B.store_.SetDays(Days); });
    if (Toggle) {
        for (auto& Item : watches_) Item.due_ = now_();
        collect(true);
    }
    expire();
    schedule();
}

void DraftKeeper::Clear() {
    // 보관본만 지운다. 아직 화면에서 고치는 중이면 종료 확인 대상으로 남긴다.
    QList<DraftKey> Active;
    for (auto& Item : watches_) {
        Item.due_ = {};
        if (Item.read_()) Active.append(Item.key_);
    }
    enqueue([Active](Batch& B) {
        B.rejected_ = Active;
        B.store_.Clear();
        B.expired_.clear();
    });
}

void DraftKeeper::collect(bool All) {
    const auto Now = now_();
    for (auto& Item : watches_) {
        if (!Item.due_.isValid() || (!All && Item.due_ > Now)) continue;
        Item.due_ = {};
        auto Value = Item.read_();
        if (Value) {
            Value->key_ = Item.key_;
            Value->touched_ = Now;
        }
        enqueue([Key = Item.key_, Value = std::move(Value)](Batch& B) {
            B.rejected_.removeAll(Key);
            if (!Value) B.store_.Remove(Key);
            else if (!B.store_.Put(*Value)) remember(B.rejected_, Key);
            remember(B.pending_, Key);
        });
    }
}

void DraftKeeper::expire() {
    const auto Now = now_();
    nextCheck_ = Now.addDays(1);
    auto Open = open_;
    for (const auto& Item : std::as_const(watches_)) Open.append(Item.key_.tab_);
    enqueue([Now, Open, Days = days_](Batch& B) {
        if (Days <= 0) return;
        for (const auto& Item : B.store_.Expire(Now, Open))
            B.expired_.append({{Item.key_, Item.title_, {}, {}}, Days});
    });
}

void DraftKeeper::schedule() {
    auto Next = nextCheck_;
    for (const auto& Item : std::as_const(watches_))
        if (Item.due_.isValid() && (!Next.isValid() || Item.due_ < Next)) Next = Item.due_;
    if (!Next.isValid()) return;
    const int Delay = int(std::clamp<qint64>(now_().msecsTo(Next), 0, 86400000));
    timer_.setTimerType(Delay <= 1000 ? Qt::PreciseTimer : Qt::CoarseTimer);
    timer_.start(Delay);
}

void DraftKeeper::CheckTime() {
    collect(false);
    if (nextCheck_.isValid() && now_() >= nextCheck_) expire();
    schedule();
}

void DraftKeeper::enqueue(Change Edit) {
    edits_.append(std::move(Edit));
    if (!running_) save_.start(0);
}

void DraftKeeper::write() {
    if (running_) return;
    save_.stop();
    running_ = true;
    worker_.setFuture(QtConcurrent::run([File = file_, B = batch_, Edits = std::exchange(edits_, {})]() mutable {
        if (!B.loaded_) {
            B.version_ = version(File);
            B.store_.Load();
            B.loaded_ = true;
        }
        for (const auto& Edit : Edits) Edit(B);
        B.error_.clear();
        if (B.store_.Status() == DraftStore::State::OtherAccount) B.error_ = "draft-other-account";
        else if (B.store_.Status() == DraftStore::State::Damaged) B.error_ = "draft-damaged";
        else {
            // JsonStore와 같이 먼저 쓴 창을 우선한다. 비교부터 원자적 교체가 끝날 때까지 잠근다.
            QLockFile Lock(File + ".lock");
            Lock.setStaleLockTime(0);
            if (!QDir().mkpath(QFileInfo(File).absolutePath()) || !Lock.tryLock(hc::settings::SaveWaitMs)) B.error_ = "draft-lock-failed";
            else if (B.version_.isEmpty() || version(File) != B.version_) B.error_ = "draft-changed-in-another-window";
            else if (!B.store_.Flush()) B.error_ = B.store_.Status() == DraftStore::State::EncryptFailed
                ? "draft-encrypt-failed" : "draft-write-failed";
            else {
                B.version_ = version(File);
                B.pending_.clear();
            }
        }
        return B;
    }));
}

void DraftKeeper::finish() {
    if (!running_ || !worker_.isFinished()) return;
    const bool First = !batch_.loaded_;
    batch_ = worker_.future().takeResult();
    running_ = false;
    if (!edits_.isEmpty()) save_.start(0);
    if (First) emit loaded();
    if (batch_.error_ == "draft-other-account") {
        if (First) emit unreadable(batch_.store_.Unreadable());
    } else if (!batch_.error_.isEmpty()) emit failed(batch_.error_);
    else for (const auto& Item : std::exchange(batch_.expired_, {})) emit expired(Item.first, Item.second);
}

bool DraftKeeper::FlushNow(QDeadlineTimer Until) {
    collect(true);
    if (!running_ && !batch_.error_.isEmpty() && edits_.isEmpty()) write();
    while (running_ || !edits_.isEmpty()) {
        if (!running_) write();
        if (!FinishBy(worker_, Until)) return false;
        finish();
    }
    return batch_.error_.isEmpty() && Unkept().isEmpty();
}

QList<DraftKey> DraftKeeper::Unkept() const {
    auto Keys = batch_.rejected_;
    for (const auto& Key : batch_.pending_) remember(Keys, Key);
    return Keys;
}
}
