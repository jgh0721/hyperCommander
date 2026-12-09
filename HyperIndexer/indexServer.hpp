#pragma once
#include "indexCatalog.hpp"
#include "indexConfig.hpp"
#include "service/connectionQuota.hpp"
#include <QLocalServer>
#include <QHash>

namespace hc::index
{
    namespace compat { class Sdk2; class Sdk3; }
    namespace service { class BridgeLauncher; }
    class IndexServer : public QLocalServer
    {
    public:
        explicit IndexServer(IndexCatalog& Catalog, IndexConfig& Config, bool Service = false);
        ~IndexServer() override;
        void AcceptServicePeer(HANDLE Handle);
        // 서비스 모드: SDK2 설정을 세션별 evbridge에 맡기고, RelaySdk2는 이 목록의 브리지에서만 받는다.
        void AttachBridges(service::BridgeLauncher* Bridges);
    private:
        void configureCompatibility();
        void configureBridges();
        std::unique_ptr<compat::Sdk2> sdk2_;
        std::unique_ptr<compat::Sdk3> sdk3_;
        service::BridgeLauncher* bridges_ = nullptr;
        void acceptClients();
        void attachClient(QLocalSocket* Client);
        void readFrames(QLocalSocket* Client);
        bool relayAllowed(QLocalSocket* Client) const;
        // Chunked: a result larger than one frame goes out as Partial frames followed by Final.
        void runRequest(QLocalSocket* Client, const FrameHeader& Header,
            std::function<std::optional<QByteArray>(const std::atomic_bool&)> Work, bool Chunked = false);
        void dispatchQuery(QLocalSocket* Client, const FrameHeader& Header, const SearchRequest& Query);
        IndexCatalog& catalog_;
        IndexConfig& config_;
        bool service_;
        QHash<QLocalSocket*, QHash<quint32, std::shared_ptr<std::atomic_bool>>> pending_;
        QHash<QLocalSocket*, QHash<quint32, QString>> subscriptions_;
        QThreadPool queries_;
        int clients_ = 0;
        service::ConnectionQuota quota_;
        struct QueryCursor {
            SearchRequest query_;
            quint32 id_;
            NameCursor names_;
            std::optional<ContentSnapshot> content_;
            QByteArray context_;
            bool initialized_ = false;
            std::mutex mutex_;
            QueryCursor(SearchRequest Query, quint32 Id, QByteArray Context)
                : query_(std::move(Query)), id_(Id), names_(query_), context_(std::move(Context)) {}
        };
        QHash<QLocalSocket*, std::shared_ptr<QueryCursor>> cursors_;
    };
}
