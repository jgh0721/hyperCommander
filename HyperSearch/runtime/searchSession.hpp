#pragma once

/// 모듈
#include "core/searchScope.hpp"
#include "multiIndexSession.hpp"
#include "peerAccess.hpp"

namespace hc::search
{
    // 창 하나의 검색. 내 PC만 찾을 때는 IndexSession 하나를 그대로 내준다.
    // 다른 PC가 있으면 순서가 확정된 행까지만 한 목록으로 합치고, PC마다 상태를 따로 둔다.
    class SearchSession final : public QObject
    {
        Q_OBJECT
    public:
        using State = IndexSession::State;
        struct Pc {
            enum class Link { Connecting, Ready, Retrying, Down, Skipped };
            QString id_, name_;       // id_가 비면 내 PC
            quint32 number_ = 0;      // 이 PC에서 온 행의 SearchRow::source_
            Link link_ = Link::Connecting;
            PeerFault fault_ = PeerFault::None;
            QJsonArray volumes_;      // 마지막으로 받은 값. 끊겨도 필터에 남는다.
            QString detail_;
            bool complete_ = false, changed_ = false;
            bool seen_ = false;       // 이번 검색에서 결과를 받은 적이 있다.
            int attempt_ = 0, seconds_ = 0;
            double elapsed_ = -1;     // 첫 결과까지 걸린 밀리초
            bool Lost() const { return link_ == Link::Retrying || link_ == Link::Down; }
        };

        SearchSession(OpenIndex Local, PeerAccess Peers, QObject* Parent = nullptr);
        ~SearchSession() override;

        void SetScope(const SearchScope& Scope) { scope_ = Scope; }
        void Search(SearchInput Input, int DelayMs = 180);
        void Cancel();
        void Next();
        void Retry(bool Start = false);
        void Fallback();
        void SetVisible(bool Visible);
        void CheckPublication();
        // 끊긴 PC 하나만 다시 찾는다.
        void Reconnect(const QString& Id);

        bool Many() const { return combined_; }
        const QList<Pc>& Computers() const { return pcs_; }
        const Pc* Find(quint32 Number) const;
        quint32 Number(const QString& Id);
        // 이 창에서 결과나 상태를 받은 PC만 안다. 묻기 위해 연결하지 않는다.
        bool Connected(const QString& Id) const { return known_.value(Id).connected_; }
        QJsonArray Volumes(const QString& Id) const { return known_.value(Id).volumes_; }
        OpenIndex Reader(quint32 Number = 0) const;

        State Status() const { return combined_ ? state_ : local_->Status(); }
        const ResultCache& Cache() const { return combined_ ? merged_ : local_->Cache(); }
        void Project(const QList<index::SearchRow>& Rows, bool Reset, bool Active);
        // 이미 보이던 행 사이에 새 행이 끼면 늘어난다. 그때는 이어 붙이지 않고 처음부터 다시 만든다.
        quint64 Layout() const { return layout_; }
        // 여러 PC를 찾을 때는 내 PC의 값이다. 내 PC가 범위에 없으면 비어 있다.
        QJsonObject Stats() const;
        std::optional<index::SearchCapabilities> Capabilities() const;
        bool TagsAvailable() const;
        bool Snippets(quint32 Number) const;
        QString Detail() const { return combined_ ? QString{} : local_->Detail(); }
        bool CanFallback() const;
        bool Everything() const;
        int Attempt() const { return local_->Attempt(); }
        int Seconds() const { return local_->Seconds(); }
        qint64 Elapsed() const { return local_->Elapsed(); }

    signals:
        void changed();
        // 보이던 행이 밀리기 직전. 화면은 여기서 선택과 맨 위 행을 적어 둔다.
        void rearranging();

    private:
        struct Known {
            QJsonArray volumes_;
            bool connected_ = false, asked_ = false, polling_ = false, again_ = false;
        };
        IndexSession* local() const { return combined_ ? many_.Session({}) : local_; }
        void refresh();
        void update(Pc& Item, IndexSession& Session);
        void collect(bool Waiting);
        void explain(const QString& Id);
        void poll();
        void retry(const QString& Id);
        Pc* find(const QString& Id);
        OpenIndex open_;
        PeerAccess peers_;
        IndexSession* local_;
        MultiIndexSession many_;
        SearchScope scope_;
        SearchInput input_;
        ResultCache merged_;
        QList<Pc> pcs_;
        QHash<QString,Known> known_;
        QHash<QString,quint32> numbers_{{QString{},0}};
        QTimer hold_, poll_;
        std::stop_source stop_;
        State state_ = State::Idle;
        quint64 layout_ = 0;
        bool combined_ = false, blank_ = true, cleared_ = false, held_ = false, visible_ = false;
    };
}
