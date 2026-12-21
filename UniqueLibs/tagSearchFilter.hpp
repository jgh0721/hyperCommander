#pragma once

/// 고유 라이브러리
#include "indexSearchSession.hpp"
#include "meta/metaService.hpp"
#include "HyperIndexer/query/searchExpression.hpp"

namespace hc::search
{
    using TagLookup = std::function<QList<meta::ReadResult>(const QStringList&, const QStringList&, std::stop_token)>;

    // 서비스가 파일을 열어 현재 식별자를 확인하고 PropsQuery, 저장소, 플러그인 순으로 처리한다.
    inline TagLookup TagReader(std::shared_ptr<meta::Service> Reader)
    {
        if (!Reader) return {};
        return [Reader](const QStringList& Paths, const QStringList& Fields, std::stop_token Stop) {
            QList<meta::Request> Requests;
            for (const auto& Path : Paths) Requests.append({Path});
            QList<meta::ReadResult> Values;
            for (const auto& Ticket : Reader->RequestBatch(Requests, {Fields}, Stop)) {
                while (!Stop.stop_requested() && Ticket.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout) {}
                if (Stop.stop_requested()) break;
                Values.append(Ticket.get().result_);
            }
            return Values;
        };
    }

    // 서버의 다음 위치는 일치 수가 아닌 PropsPage의 후보 수다. 요청자가 빈 칸 보존 여부를 결정한다.
    struct TagSearchFilter {
        index::TagExpression expression_;
        TagLookup lookup_;
        QString field_;
        QList<QList<meta::TagValue>>* values_ = nullptr;

        // HC는 일치 행만 받는다. HyperSearch는 공개 가능 여부를 먼저 검사하고 빈 칸도 센다.
        index::IndexPageResult Read(index::IndexClient::Connection& Connection, index::SearchRequest Request,
            std::stop_token Stop, const index::IndexClient& Client = index::IndexClient{},
            const std::optional<QByteArray>& Stats = {},
            const std::function<void(index::SearchPage&)>& Prepare = {}) const
        {
            Request.match_ = "props";
            if (!expression_.terms_.empty()) Request.text_ = expression_.names_;
            auto Result = index::ReadIndexPage(Connection, Request, Stop, Client, Stats);
            if (Result.page_ && !Stop.stop_requested()) {
                if (Prepare) Prepare(*Result.page_);
                if (!Apply(*Result.page_, Stop, bool(Prepare))) return {};
            }
            return Result;
        }

        bool Apply(index::SearchPage& Page, std::stop_token Stop, bool KeepSlots) const
        {
            if (!lookup_ || Stop.stop_requested()) return false;
            auto Fields = expression_.Fields();
            if (!field_.isEmpty() && !Fields.contains(field_)) Fields.append(field_);
            QStringList Paths;
            for (const auto& Row : std::as_const(Page.rows_))
                if (!Row.path_.isEmpty()) Paths.append(Row.path_);
            const auto Values = lookup_(Paths, Fields, Stop);
            if (Values.size() != Paths.size() || Stop.stop_requested()) return false;
            qsizetype I = 0;
            for (auto& Row : Page.rows_) {
                if (Row.path_.isEmpty()) continue;
                const auto& Value = Values[I++];
                if (Value.key_.path_ != Row.path_ || !expression_.Matches(Value)) Row = {};
                else if (values_) values_->append(Value.fields_.value(field_));
            }
            if (!KeepSlots) Page.rows_.removeIf([](const auto& Row) { return Row.path_.isEmpty(); });
            return true;
        }
    };
}
