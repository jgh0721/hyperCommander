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
    inline QString TagSearchInputError()
    {
        return QObject::tr("태그 검색 조건 또는 태그 설정을 확인하세요.");
    }

    struct SearchAvailability {
        bool searchable_ = false;
        QString detail_;
    };

    inline SearchAvailability VolumeAvailability(const QJsonArray& Volumes, const QString& Scope)
    {
        SearchAvailability Result;
        QStringList Notes;
        const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(Scope));
        bool Covered = Scope.isEmpty();
        for (const auto& Item : Volumes) {
            const auto Volume = Item.toObject();
            const auto Root = QDir::cleanPath(QDir::fromNativeSeparators(Volume["root"].toString()));
            const bool ContainsScope = !Path.compare(Root, Qt::CaseInsensitive)
                || Path.startsWith(Root.endsWith('/') ? Root : Root + '/', Qt::CaseInsensitive);
            if (!Scope.isEmpty() && !ContainsScope && !Root.startsWith(Path.endsWith('/') ? Path : Path + '/', Qt::CaseInsensitive)) continue;
            const auto State = Volume["state"].toString();
            // Catch-up and rebuild keep the previous immutable segment available to query cursors.
            if (State == "ready" || State == "catching-up" || State == "stale") {
                Result.searchable_ = true;
                Covered |= ContainsScope;
            }
            if (State == "ready") continue;
            const auto Reason = State == "catching-up" || State == "stale" ? QObject::tr("색인 갱신 중")
                : State == "building" ? QObject::tr("첫 색인 작성 중") : State == "offline" ? QObject::tr("연결 해제") : QObject::tr("색인 사용 불가");
            Notes.append(Root + ' ' + Reason);
        }
        if (Result.searchable_ && !Covered) Notes.append(QObject::tr("일부 하위 폴더만 색인됨"));
        Result.detail_ = Notes.join(", ");
        if (!Result.searchable_ && Notes.empty()) Result.detail_ = QObject::tr("검색 범위에 색인된 볼륨이 없습니다.");
        return Result;
    }

    inline bool ReadyForSearch(const IndexClient& Client, const QString& Scope = {}, std::stop_token Stop = {}, QString* Detail = nullptr)
    {
        const auto Stats = Client.Request(Message::Stats, {}, 500, Stop);
        const auto Status = Stats ? VolumeAvailability(QJsonDocument::fromJson(*Stats).object()["volumes"].toArray(), Scope)
            : SearchAvailability{false, QObject::tr("HC 색인기에 연결할 수 없습니다.")};
        if (Detail) *Detail = Status.detail_;
        return Status.searchable_;
    }

    struct IndexPageResult {
        std::optional<SearchPage> page_;
        QString detail_;
        const char* errorCode_ = "hc-index-query-failed";
    };

    // Called on the bounded search worker pool. Closing the pipe cancels its outstanding query.
    inline IndexPageResult ReadIndexPage(IndexClient::Connection& Connection, const SearchRequest& Query, std::stop_token Stop,
        const IndexClient& Client = IndexClient{}, const std::optional<QByteArray>& KnownStats = {}, bool AllowPartialContent = false)
    {
        if (Stop.stop_requested()) return {};
        QString Detail;
        if (!Query.offset_) {
            auto Stats = KnownStats ? KnownStats : Client.Request(Message::Stats, {}, 500, Stop);
            if (!Stats && !Stop.stop_requested() && UserStartupMode() == StartupMode::OnDemand && StartUserIndexer(StartupMode::OnDemand)) {
                for (int Try = 0; Try < 10 && !Stats && !Stop.stop_requested(); ++Try) {
                    QThread::msleep(50);
                    Stats = Client.Request(Message::Stats, {}, 500, Stop);
                }
            }
            if (!Stats) return {{}, QObject::tr("HC 색인기에 연결할 수 없습니다. 색인기 실행 상태를 확인하세요."), "hc-index-disconnected"};
            const auto Status = QJsonDocument::fromJson(*Stats).object();
            if (Query.match_ == "content") {
                if (Status["mode"] == "service") return {{}, QObject::tr("본문 검색은 사용자 모드에서 사용할 수 있습니다.")};
                const auto Content = Status["content"].toObject();
                const auto State = Content.value("state").toString();
                if (State == "disabled") return {{}, QObject::tr("본문 색인이 꺼져 있습니다.")};
                // 전체 구축 중이라도 명시한 범위가 준비됐는지는 서버의 본문 스냅샷이 최종 판정한다.
                const bool Scoped = AllowPartialContent && State == "building" && !Query.scope_.isEmpty();
                if (State == "building" && !Scoped) {
                    // 최초 구축·첫 실행 전환(v1 → v2) 중에는 진행률과 함께 "색인 중"을 알린다.
                    const auto Progress = Content["progress"].toObject();
                    const auto Total = Progress["total"].toInteger(), Done = Progress["done"].toInteger();
                    const auto Percent = Total > 0 ? QStringLiteral(" %1%").arg(std::clamp<qint64>(Done * 100 / Total, 0, 99)) : QString{};
                    return {{}, Content["migrating"].toBool() ? QObject::tr("본문 색인을 새 형식으로 다시 만드는 중입니다.%1").arg(Percent)
                        : QObject::tr("본문 색인 중입니다.%1").arg(Percent), "hc-index-content-building"};
                }
                if (State != "ready" && !Scoped) return {{}, QObject::tr("본문 색인이 준비되지 않았습니다.")};
            } else {
                const auto Availability = VolumeAvailability(Status["volumes"].toArray(), Query.scope_);
                if (!Availability.searchable_) return {{}, Availability.detail_, "hc-index-scope-unavailable"};
                Detail = Availability.detail_;
            }
        }
        const bool Props = Query.match_ == "props";
        constexpr int Required = propsWire::Page | propsWire::Search;
        if (Query.sdkFlags_ && !Query.revision_) {
            const auto Caps = Client.NegotiateSearch(Connection, Stop);
            if (!Caps) return {};
            if ((Caps->options_ & Query.sdkFlags_) != Query.sdkFlags_)
                return {{}, {}, "hc-index-options-unavailable"};
            if (Props && (Caps->props_ & Required) != Required)
                return {{}, {}, "hc-index-props-unavailable"};
        } else if (Props && !Query.revision_ && Client.Negotiate(Connection, Required, Stop) != Required)
            return {{}, QObject::tr("태그 검색을 지원하는 HC 색인기가 필요합니다."), "hc-index-props-unavailable"};
        const auto Reply = Client.Request(Connection, Props ? Message::PropsPage : Query.offset_ ? Message::Page : Message::Query,
            wire::Encode(Query), 30000, Stop);
        auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
        if (!Page || (!Page->approximate_ && Query.offset_ + quint64(Page->rows_.size()) >= Page->total_)) Connection.Reset();
        if (!Page) Detail = QObject::tr("HC 색인기의 검색 응답을 읽지 못했습니다. 검색을 다시 실행하세요.");
        return {std::move(Page), std::move(Detail)};
    }
}
