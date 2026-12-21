#pragma once

/// 고유 라이브러리
#include "indexClient.hpp"
#include "indexSearchWire.hpp"

namespace hc::index
{
    enum class SnippetStatus { Ok, Unsupported, Denied, Failed, Cancelled };
    struct SnippetResult {
        SnippetStatus status_;
        SnippetPage page_;
    };

    // 같은 연결에서 확인한다. 구 서버에 새 메시지를 보내 연결을 끊지 않는다.
    inline SnippetResult ReadSnippets(const IndexClient& Client, IndexClient::Connection& Session,
        const SnippetRequest& Request, std::stop_token Stop = {}, int TimeoutMs = 3000)
    {
        if (Stop.stop_requested()) return {SnippetStatus::Cancelled};
        const auto Payload = wire::Encode(Request);
        if (Payload.isEmpty()) return {SnippetStatus::Failed};
        const auto Caps = Client.NegotiateSearch(Session, Stop);
        if (Stop.stop_requested()) return {SnippetStatus::Cancelled};
        if (!Caps) return {SnippetStatus::Failed};
        if (Caps->service_) return {SnippetStatus::Denied};
        if (!Caps->snippet_) return {SnippetStatus::Unsupported};
        const auto Reply = Client.Request(Session, Message::Snippet, Payload, TimeoutMs, Stop);
        if (Stop.stop_requested()) return {SnippetStatus::Cancelled};
        if (!Reply) return {SnippetStatus::Failed};
        auto Page = wire::DecodeSnippetPage(*Reply);
        if (!Page || Page->rows_.size() != Request.files_.size()) return {SnippetStatus::Failed};
        return {SnippetStatus::Ok, std::move(*Page)};
    }
}
