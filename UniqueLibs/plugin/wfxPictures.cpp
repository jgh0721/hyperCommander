#include "stdafx.h"
#include "wfxPictures.hpp"

/// 고유 라이브러리
#include "wfxMount.hpp"

namespace hc::wfx
{
    using namespace storage;
    namespace
    {
        struct Reply { QImage image_; bool delayed_ = false, keep_ = false; };
        QImage decode(const QJsonObject& Value)
        {
            const int Width = Value["width"].toInt(), Height = Value["height"].toInt();
            if (Width < 1 || Height < 1 || Width > 384 || Height > 384) return {};
            const auto Bytes = QByteArray::fromBase64Encoding(Value["rgba"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!Bytes || Bytes.decoded.size() != qsizetype(Width) * Height * 4) return {};
            // 응답 버퍼는 곧 사라진다. 그림이 자기 픽셀을 갖게 한다.
            return QImage(reinterpret_cast<const uchar*>(Bytes.decoded.constData()), Width, Height, Width * 4, QImage::Format_RGBA8888).copy();
        }
    }
    Pictures& Pictures::Shared() { static auto* Value = new Pictures(qApp); return *Value; }
    Pictures::Pictures(QObject* Parent) : QObject(Parent) {}
    Pictures::Shown& Pictures::shown(QObject* Owner)
    {
        if (!owners_.contains(Owner)) connect(Owner, &QObject::destroyed, this, [this, Owner] { Drop(Owner); });
        return owners_[Owner];
    }
    void Pictures::Drop(QObject* Owner)
    {
        owners_.remove(Owner);
        queue_.removeIf([&](const Request& Item) { return Item.owner_ == Owner; });
    }
    void Pictures::Begin(QObject* Owner)
    {
        if (!owners_.contains(Owner)) return;
        auto& State = owners_[Owner];
        State.wanted_.clear();
        for (const auto& Item : queue_) if (Item.owner_ == Owner) State.pending_.remove(Item.key_);
        queue_.removeIf([&](const Request& Item) { return Item.owner_ == Owner; });
    }
    void Pictures::End(QObject* Owner)
    {
        if (!owners_.contains(Owner)) return;
        auto& State = owners_[Owner];
        State.images_.removeIf([&](const auto& Item) { return !State.wanted_.contains(Item.key()); });
    }
    QImage Pictures::Icon(const storage::Locator& At, bool Small, QObject* Owner)
    {
        const auto Connection = Mounts::Shared().Find(At);
        if (!Connection || !Connection->Has("FsExtractCustomIcon")) return {};
        const auto Text = QString::fromStdString(At.root_);
        const auto Key = "icon:" + QString::number(Small) + ':' + Text;
        auto& State = shown(Owner);
        State.wanted_.insert(Key);
        // 빈 그림은 플러그인이 기본 아이콘을 쓰라고 한 것이다. 보이는 동안 다시 묻지 않는다.
        if (const auto It = State.images_.constFind(Key); It != State.images_.cend()) return *It;
        if (!State.pending_.contains(Key)) enqueue({Owner, Key, Connection->Key(), Text, Small ? 1 : 0, 0});
        return {};
    }
    bool Pictures::HasPreview(const storage::Locator& At) const
    {
        const auto Connection = Mounts::Shared().Find(At);
        return Connection && Connection->Has("FsGetPreviewBitmap");
    }
    Pictures::Art Pictures::Preview(const EntrySnapshot& Entry, int Pixels, QObject* Owner)
    {
        if (!HasPreview(Entry.locator_)) return {};
        Pixels = std::clamp(Pixels, 16, 384);
        const auto Text = QString::fromStdString(Entry.locator_.root_);
        const auto Key = QString("preview:%1:%2:%3:").arg(Pixels).arg(Entry.modifiedUtcMs_).arg(Entry.size_) + Text;
        if (const auto* Image = kept_.object(Key)) return {*Image};
        auto& State = shown(Owner);
        if (const auto It = State.images_.constFind(Key); It != State.images_.cend()) return {*It};
        if (!State.pending_.contains(Key)) enqueue({Owner, Key, Mounts::Shared().Find(Text)->Key(), Text, -1, Pixels});
        return {{}, true};
    }
    void Pictures::enqueue(Request Next)
    {
        shown(Next.owner_).pending_.insert(Next.key_);
        // 가장 최근에 보인 것부터 읽는다. 오래 밀린 요청은 다시 보일 때 새로 들어온다.
        if (Next.pixels_) queue_.prepend(std::move(Next)); else queue_.append(std::move(Next));
        while (queue_.size() > MaxQueue) {
            const auto Late = queue_.takeLast();
            if (owners_.contains(Late.owner_)) owners_[Late.owner_].pending_.remove(Late.key_);
        }
        pump();
    }
    void Pictures::pump()
    {
        for (qsizetype At = 0; At < queue_.size() && active_ < Together;) {
            if (running_.value(queue_[At].connection_) >= PerConnection) { ++At; continue; }
            const auto Next = queue_.takeAt(At);
            const auto Connection = Mounts::Shared().Find(Next.path_);
            if (!Connection) { finish(Next, {}, false, false); continue; }
            ++active_; ++running_[Next.connection_];
            peak_ = std::max(peak_, active_);
            Later(this, [Connection, Next]() -> Reply {
                OperationContext Context;
                Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                Context.workload_.intent_ = WorkloadIntent::Automatic;
                const auto Path = RemotePath(Next.path_);
                const auto Answer = Connection->Query(Next.pixels_
                    ? QJsonObject{{"action", "preview"}, {"path", Path}, {"width", Next.pixels_}, {"height", Next.pixels_}}
                    : QJsonObject{{"action", "icon"}, {"path", Path}, {"flags", Next.flags_}}, Context);
                if (!Answer.HasValue()) return {};
                if (Answer.Value()["delayed"].toBool()) return {{}, !(Next.flags_ & 2)};
                return {decode(Answer.Value()), false, Answer.Value()["cache"].toBool()};
            }, [this, Next](const Reply& Value) {
                --active_;
                if (--running_[Next.connection_] <= 0) running_.remove(Next.connection_);
                finish(Next, Value.image_, Value.delayed_, Value.keep_);
                pump();
            });
        }
    }
    void Pictures::finish(const Request& Done, QImage Image, bool Delayed, bool Keep)
    {
        if (!owners_.contains(Done.owner_)) return;
        auto& State = owners_[Done.owner_];
        State.pending_.remove(Done.key_);
        if (!Done.pixels_ && !State.wanted_.contains(Done.key_)) return;
        if (Delayed) {
            auto Next = Done; Next.flags_ |= 2;
            enqueue(std::move(Next));
            return;
        }
        if (Keep && !Image.isNull()) kept_.insert(Done.key_, new QImage(Image), std::max<qsizetype>(1, Image.sizeInBytes() / 1024));
        else {
            // 보관하지 말라는 그림은 화면에 보이는 만큼만 들고 있는다.
            State.images_.insert(Done.key_, std::move(Image));
            State.order_.removeOne(Done.key_); State.order_.append(Done.key_);
            while (State.order_.size() > MaxShown) State.images_.remove(State.order_.takeFirst());
        }
        emit Ready(Done.owner_, Done.path_);
    }
}
