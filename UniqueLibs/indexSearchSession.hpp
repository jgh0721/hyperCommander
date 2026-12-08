#pragma once
#include "indexStartup.hpp"
#include "indexSearchWire.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <stop_token>

namespace hc::index
{
    inline bool ReadyForSearch(const IndexClient& Client, const QString& Scope = {})
    {
        const auto Reply = Client.Request(Message::Stats, {}, 150);
        if (!Reply) return false;
        const auto Volumes = QJsonDocument::fromJson(*Reply).object()["volumes"].toArray();
        if (Volumes.empty()) return false;
        for (const auto& Item : Volumes) {
            const auto Volume = Item.toObject();
            const bool Ready = Volume["state"].toString() == "ready";
            if (Scope.isEmpty()) {
                if (!Ready) return false;
            } else {
                auto Root = Volume["root"].toString();
                if (!Root.endsWith('/')) Root += '/';
                const auto Path = QDir::fromNativeSeparators(Scope) + '/';
                if (Path.startsWith(Root, Qt::CaseInsensitive)) return Ready;
            }
        }
        return Scope.isEmpty();
    }

    // Called on the bounded search worker pool. Closing the pipe cancels its outstanding query.
    inline std::optional<SearchPage> ReadIndexPage(IndexClient::Connection& Connection, const SearchRequest& Query, std::stop_token Stop)
    {
        IndexClient Client;
        if (Stop.stop_requested()) return {};
        if (!Query.offset_ && Query.match_ == "content") {
            const auto Stats = Client.Request(Message::Stats, {}, 200);
            if (!Stats || QJsonDocument::fromJson(*Stats).object()["content"].toObject()["state"].toString() != "ready") return {};
        } else if (Query.offset_ == 0 && !ReadyForSearch(Client, Query.scope_)) {
            if (UserStartupMode() != StartupMode::OnDemand || !StartUserIndexer(StartupMode::OnDemand)) return {};
            for (int Try = 0; Try < 5 && !Stop.stop_requested() && !ReadyForSearch(Client, Query.scope_); ++Try) QThread::msleep(40);
            if (!ReadyForSearch(Client, Query.scope_)) return {};
        }
        const auto Reply = Client.Request(Connection, Query.offset_ ? Message::Page : Message::Query, wire::Encode(Query), 30000, Stop);
        auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
        if (!Page || Query.offset_ + quint64(Page->rows_.size()) >= Page->total_) Connection.Reset();
        return Page;
    }
}
