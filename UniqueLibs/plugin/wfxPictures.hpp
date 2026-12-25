#pragma once
#include "commonLibs/storage/storage.hpp"
#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>

// 플러그인이 주는 아이콘과 미리 보기 그림. GUI 스레드에서만 쓴다.
// 채널 하나를 목록 · 전송과 나눠 쓰므로 연결마다 한 번에 하나, 모두 합쳐 넷까지만 부른다.
namespace hc::wfx
{
    class Pictures final : public QObject
    {
        Q_OBJECT
    public:
        struct Art { QImage image_; bool pending_ = false; };
        static constexpr int PerConnection = 1, Together = 4, MaxQueue = 256, MaxShown = 256;
        static Pictures& Shared();
        // 보이는 행을 새로 알리기 시작한다. End까지 다시 묻지 않은 행의 요청과 그림은 버린다.
        void Begin(QObject* Owner);
        void End(QObject* Owner);
        QImage Icon(const storage::Locator& At, bool Small, QObject* Owner);
        Art Preview(const storage::EntrySnapshot& Entry, int Pixels, QObject* Owner);
        bool HasPreview(const storage::Locator& At) const;
        void Drop(QObject* Owner);
        // 시험이 동시에 부른 최대 수를 본다.
        int Peak() const { return peak_; }
    signals:
        void Ready(QObject* Owner, const QString& Locator);
    private:
        struct Request { QObject* owner_ = nullptr; QString key_, connection_, path_; int flags_ = -1, pixels_ = 0; bool operator==(const Request&) const = default; };
        struct Shown { QHash<QString, QImage> images_; QStringList order_; QSet<QString> wanted_, pending_; };
        explicit Pictures(QObject* Parent);
        Shown& shown(QObject* Owner);
        void enqueue(Request Next);
        void pump();
        void finish(const Request& Done, QImage Image, bool Delayed, bool Keep);
        QHash<QObject*, Shown> owners_;
        QList<Request> queue_;
        QHash<QString, int> running_;
        int active_ = 0, peak_ = 0;
        // 플러그인이 보관해도 된다고 한 그림만 여기 둔다. 단위는 KB.
        QCache<QString, QImage> kept_{32 * 1024};
    };
}
