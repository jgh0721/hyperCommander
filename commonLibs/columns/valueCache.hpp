#pragma once

#include "columnContracts.hpp"
#include <QJsonObject>
#include <list>
#include <QElapsedTimer>
#include <QTimer>
#include <QCoreApplication>
#include <QThread>
#include <memory>
#include <functional>

namespace hc::columns
{
    using FieldValues = QMap<QString, CellValue>;
    struct ValueRevision
    {
        quint64 size_ = 0;
        qint64 modified_ = 0;
        QByteArray scriptInput_;
        bool operator==(const ValueRevision&) const = default;
    };

    // GUI 스레드에서만 접근한다. 작업 스레드는 요청 당시 발급한 표식을 결과와 함께 돌려준다.
    class ValueCache final
    {
        struct Entry {
            FieldValues values_;
            ValueRevision revision_;
            qint64 last_, created_;
            bool shortLived_;
            qsizetype cost_;
            std::list<QString>::iterator position_;
        };
    public:
        struct Ticket { ValueRevision revision_; };
        explicit ValueCache(std::function<qint64()> Now = {}) : now_(std::move(Now))
        {
            clock_.start();
            QObject::connect(&sweep_, &QTimer::timeout, &sweep_, [this] { Sweep(); });
            if (auto* App = QCoreApplication::instance()) {
                QObject::connect(App, &QCoreApplication::aboutToQuit, &sweep_, &QTimer::stop);
                sweep_.start(30000);
            }
        }
        static ValueCache& Shared()
        {
            Q_ASSERT(QThread::isMainThread());
            static ValueCache Cache;
            return Cache;
        }
        void Configure(int Minutes, int MaxMB, int ApplyMs)
        {
            const auto Lifetime = qint64(qMax(0, Minutes)) * 60000;
            applyMs_ = qMax(0, ApplyMs);
            if (Lifetime != lifetimeMs_) {
                lifetimeMs_ = Lifetime;
                Sweep();
            }
            limit_ = qBound(1, MaxMB, 1024) * 1024 * 1024;
            trim();
        }
        void Configure(const QJsonObject& Options)
        {
            Configure(Options["columnValueCacheMinutes"].toInt(10), Options["columnValueCacheMaxMB"].toInt(256),
                Options["columnSortApplyMs"].toInt(1000));
        }
        int ApplyMs() const { return applyMs_; }
        qsizetype Used() const { return used_; }
        qsizetype Limit() const { return limit_; }
        qsizetype Count() const { return entries_.size(); }
        void Clear() { entries_.clear(); tickets_.clear(); lru_.clear(); used_ = 0; }
        void Invalidate(const QString& Key) { erase(Key); tickets_.remove(Key); }
        void Sweep()
        {
            const auto Current = now();
            for (auto It = entries_.begin(); It != entries_.end();) {
                if (!expired(*It, Current)) { ++It; continue; }
                used_ -= It->cost_;
                lru_.erase(It->position_);
                It = entries_.erase(It);
            }
            for (auto It = tickets_.begin(); It != tickets_.end();)
                if (It.value().expired()) It = tickets_.erase(It); else ++It;
        }
        std::shared_ptr<Ticket> Begin(const QString& Key, ValueRevision Revision)
        {
            auto& Slot = tickets_[Key];
            auto Stamp = Slot.lock();
            if (!Stamp || Stamp->revision_ != Revision) Slot = Stamp = std::make_shared<Ticket>(Ticket{Revision});
            return Stamp;
        }
        bool Put(const QString& Key, const std::shared_ptr<Ticket>& Stamp, FieldValues Values, bool ShortLived)
        {
            if (!Stamp || Stamp != tickets_.value(Key).lock()) return false;
            erase(Key);
            tickets_.remove(Key);
            qsizetype Cost = sizeof(Entry) + 128 + Key.size() * 2 + Stamp->revision_.scriptInput_.size();
            for (auto It = Values.cbegin(); It != Values.cend(); ++It) {
                const auto& Value = It.value();
                Cost += sizeof(CellValue) + 64 + (It.key().size() + Value.Display().size() + Value.Error().size()) * 2;
                if (Value.Type() == FieldType::Text) Cost += std::get<QString>(*Value.Value()).size() * 2;
            }
            const auto Current = now();
            if (Cost > limit_) return false;
            lru_.push_front(Key);
            entries_.insert(Key, Entry{std::move(Values), Stamp->revision_, Current, Current, ShortLived, Cost, lru_.begin()});
            used_ += Cost;
            trim();
            return true;
        }
        const FieldValues* Get(const QString& Key, ValueRevision Revision)
        {
            auto Item = entries_.find(Key);
            if (Item == entries_.end()) return nullptr;
            const auto Current = now();
            if (Item->revision_ != Revision || expired(*Item, Current)) {
                erase(Key);
                return nullptr;
            }
            lru_.splice(lru_.begin(), lru_, Item->position_);
            Item->last_ = Current;
            return &Item->values_;
        }
    private:
        qint64 now() const { return now_ ? now_() : clock_.elapsed(); }
        bool expired(const Entry& Item, qint64 Now) const
        {
            return Item.shortLived_ ? Now - Item.created_ >= 30000 : lifetimeMs_ && Now - Item.last_ >= lifetimeMs_;
        }
        void erase(const QString& Key)
        {
            const auto It = entries_.find(Key);
            if (It == entries_.end()) return;
            used_ -= It->cost_;
            lru_.erase(It->position_);
            entries_.erase(It);
        }
        void trim() { while (used_ > limit_) erase(lru_.back()); }
        qsizetype used_ = 0, limit_ = 256 * 1024 * 1024;
        std::list<QString> lru_;
        QHash<QString, Entry> entries_;
        QHash<QString, std::weak_ptr<Ticket>> tickets_;
        QTimer sweep_;
        QElapsedTimer clock_;
        std::function<qint64()> now_;
        qint64 lifetimeMs_ = 600000;
        int applyMs_ = 1000;
    };
}
