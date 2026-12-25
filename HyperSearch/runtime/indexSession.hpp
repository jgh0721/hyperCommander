#pragma once

/// 모듈
#include "core/querySyntax.hpp"
#include "core/resultCache.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexSnippetClient.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <QTimer>
#include <stop_token>

namespace hc::search
{
    struct SearchInput {
        Query query_;
        QString scope_;
        QStringList conditions_;
        index::SortColumn sort_ = index::SortColumn::Name;
        bool descending_ = false, hide_ = true, allowFallback_ = false;
        quint32 limit_ = 1000;
        QString field_;
        index::SnippetRequest snippet_;
        // 여러 PC의 결과를 PC별로 묶는다. 색인기에는 언제나 sort_만 보낸다.
        bool byPc_ = false;
    };

    struct IndexReply {
        enum class Error { None, Disconnected, Rejected, Communication };
        QJsonObject stats_;
        std::optional<index::SearchCapabilities> caps_;
        std::optional<index::SearchPage> page_;
        Error error_ = Error::None;
        QString detail_;
        QList<QList<meta::TagValue>> values_;
        index::SnippetResult snippets_{index::SnippetStatus::Failed};
    };

    // 세대마다 하나의 전용 커서를 열고 순서대로만 호출한다. 상태 확인은 별도 연결이다.
    enum class Operation { Read, Start, Stats, Everything, Values, Snippets };
    using ReadPage = std::function<IndexReply(Operation, const SearchInput&, ResultCache::Ticket, std::stop_token)>;
    using OpenIndex = std::function<ReadPage()>;
    OpenIndex NativeIndex(QString Pipe = {}, QString Config = {}, QJsonObject Tags = {});

    class IndexSession final : public QObject
    {
        Q_OBJECT
    public:
        enum class State { Idle, Waiting, Reading, Results, Syntax, Retry, Failed, Changed };
        explicit IndexSession(OpenIndex Open, QObject* Parent = nullptr);
        ~IndexSession() override;
        void Search(SearchInput Input, int DelayMs = 180);
        void Cancel();
        void Next();
        void Retry(bool Start = false);
        void Fallback();
        void SetVisible(bool Visible);
        void CheckPublication();
        OpenIndex Reader() const { return open_; }
        State Status() const { return state_; }
        const ResultCache& Cache() const { return cache_; }
        void Project(const QList<index::SearchRow>& Rows, bool Reset, bool Active) { cache_.Project(Rows,Reset,Active); }
        const QJsonObject& Stats() const { return stats_; }
        bool TagsAvailable() const;
        const auto& Capabilities() const { return caps_; }
        const QString& Detail() const { return detail_; }
        bool CanFallback() const;
        bool Everything() const { return everything_; }
        int Attempt() const { return attempt_; }
        int Seconds() const { return attempt_ ? 1 << (attempt_ - 1) : 0; }
        qint64 Elapsed() const { return elapsed_ / 1000000; }
        double Milliseconds() const { return elapsed_ / 1e6; }
        IndexReply::Error Fault() const { return error_; }

    signals:
        void changed();

    private:
        void begin(Operation Action);
        void receive(ResultCache::Ticket Ticket, IndexReply Reply);
        void setState(State Value);
        void invalidate();
        OpenIndex open_;
        ReadPage read_;
        SearchInput input_;
        ResultCache cache_;
        QJsonObject stats_;
        std::optional<index::SearchCapabilities> caps_;
        QString detail_;
        std::stop_source stop_;
        QTimer delay_, poll_;
        QElapsedTimer clock_;
        State state_ = State::Idle;
        int attempt_ = 0;
        qint64 elapsed_ = 0; // 나노초
        IndexReply::Error error_ = IndexReply::Error::None;
        quint64 generation_ = 0;
        bool busy_ = false, polling_ = false, disconnected_ = false, everything_ = false;
        Operation action_ = Operation::Read;
    };
}
