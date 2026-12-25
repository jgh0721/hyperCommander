#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexClient.hpp"

namespace hc::remote
{
// File IDs belong to the peer. A local path lookup would use the wrong PC.
inline QList<meta::ReadResult> IndexTags(const QString& Pipe, const QStringList& Paths,
    const QStringList& Fields, std::stop_token Stop)
{
    using namespace hc::index;
    if (!RemotePipe(Pipe) || Fields.empty() || Stop.stop_requested()) return {};
    IndexClient Client(Pipe);
    IndexClient::Connection Session;
    if (!Client.Negotiate(Session, propsWire::Query, Stop)) return {};
    QList<meta::ReadResult> Results;
    auto Fetch = [&](auto&& Self, qsizetype Start, qsizetype Count) -> bool {
        if (Stop.stop_requested()) return false;
        propsWire::Batch Batch;
        Batch.fields_ = Fields;
        for (qsizetype I = Start; I < Start + Count; ++I) {
            if (!propsWire::LocalPath(Paths[I])) return false;
            Batch.files_.emplaceBack().path_ = Paths[I];
        }
        const auto Body = propsWire::Encode(Batch);
        const bool Large = Body.size() > MaxPayload - 1024;
        const auto Reply = Large ? std::nullopt : Client.Request(Session, Message::PropsQuery, Body, 5000, Stop);
        if (!Large && !Reply) return false;
        const auto Object = Reply ? QJsonDocument::fromJson(*Reply).object() : QJsonObject{};
        if (Large || Object["split"].toBool() || Object["rescan"].toBool()) {
            const auto Half = Count / 2;
            return Half && Self(Self, Start, Half) && Self(Self, Start + Half, Count - Half);
        }
        const auto Rows = Object["results"].toArray();
        if (Rows.size() != Count) return false;
        for (qsizetype I = 0; I < Count; ++I) {
            auto Result = meta::ParseResult(propsWire::Json(Rows[I].toObject()));
            if (!Result || Result->key_.path_ != Paths[Start + I]) return false;
            Results.append(std::move(*Result));
        }
        return true;
    };
    for (qsizetype I = 0; I < Paths.size(); I += meta::limits::Files)
        if (!Fetch(Fetch, I, std::min<qsizetype>(meta::limits::Files, Paths.size() - I))) return {};
    return Results;
}
}
