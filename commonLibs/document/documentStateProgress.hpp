#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <chrono>

namespace hc::document
{
    // The helper shows a prompt, for example before it opens a large text. The fields are optional:
    // a helper that predates them never reports a prompt.
    inline bool AwaitingUser(const QJsonObject& State)
    {
        if (State["awaitingUser"].toBool()) return true;
        for (const auto Item : State["documents"].toArray())
            if (Item.toObject()["awaitingUser"].toBool()) return true;
        return false;
    }
    // Ends a wait for the helper's documents only after their state did not change for the whole limit.
    class DocumentProgressWatch final
    {
    public:
        using Clock = std::chrono::steady_clock;
        explicit DocumentProgressWatch(Clock::duration Limit) : limit_(Limit) {}
        // Extra is progress known outside the helper. Excluded is time that does not count, such as
        // the wait for the helper's reply, which has its own limit.
        bool Stalled(const QJsonObject& State, const QJsonObject& Extra = {}, Clock::duration Excluded = {})
        {
            QJsonArray Current{Extra};
            for (const auto Item : State["documents"].toArray()) {
                const auto Record = Item.toObject(); const auto View = Record["view"].toObject();
                Current.append(QJsonArray{Record["documentId"], Record["generation"], Record["loading"], Record["lifecycle"],
                    Record["preparation"], Record["sourceToken"], Record["sourceReady"], Record["textPresentationReady"],
                    Record["imagePresentationReady"], View["viewId"], View["ready"]});
            }
            const auto Now = Clock::now();
            last_ += Excluded;
            if (Current != seen_ || AwaitingUser(State)) { seen_ = std::move(Current); last_ = Now; }
            return Now - last_ >= limit_;
        }
    private:
        const Clock::duration limit_;
        Clock::time_point last_ = Clock::now();
        QJsonArray seen_;
    };
}
