#pragma once
#include "indexCatalog.hpp"
#include "indexConfig.hpp"
#include "service/connectionQuota.hpp"
#include <QLocalServer>
#include <QHash>

namespace hc::index
{
    namespace compat { class Sdk2; class Sdk3; }
    namespace service { class BridgeLauncher; class QueryAccess; }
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
            std::function<std::optional<QByteArray>(const std::atomic_bool&)> Work, bool Chunked = false,
            std::function<bool()> Recheck = {});
        void dispatchQuery(QLocalSocket* Client, const FrameHeader& Header, const SearchRequest& Query);
        // 설정을 바꾸고 필요할 때만 카탈로그를 다시 구성한다(본문 tokenizer 표시만 바뀐 것은 다시 구성하지 않는다).
        void applyConfig(const QJsonObject& Previous);
        // 본문 색인 파일 위치 변경(옮기기 또는 새로 만들기). 색인을 멈추고 파일을 옮긴 뒤 설정을 바꿔 새 위치에서 다시 연다.
        void relocateContent(QLocalSocket* Client, const FrameHeader& Header, const QString& Location, bool Move);
        // 서비스 모드: 서비스(SYSTEM)가 직접 읽은 Defender 상태와 이 설치 hc-indexd.exe의 예외 등록 여부(일반 권한으로는 읽을 수 없다).
        void refreshDefender();
        QJsonObject defender_;
        IndexCatalog& catalog_;
        IndexConfig& config_;
        bool service_;
        QHash<QLocalSocket*, QHash<quint32, std::shared_ptr<std::atomic_bool>>> pending_;
        struct Subscription {
            QString folder_;
            Message type_;
            std::shared_ptr<service::QueryAccess> caller_;
        };
        QHash<QLocalSocket*, QHash<quint32, Subscription>> subscriptions_;
        QHash<QLocalSocket*, int> features_;
        QThreadPool queries_;
        int clients_ = 0;
        service::ConnectionQuota quota_;
        struct QueryCursor {
            SearchRequest query_;
            quint32 id_;
            NameCursor names_;
            std::optional<ContentSnapshot> content_;
            std::shared_ptr<std::atomic_bool> contentCancel_;
            QByteArray context_;
            bool initialized_ = false;
            quint32 scanned_ = 0, emitted_ = 0;
            std::mutex mutex_;
            QueryCursor(SearchRequest Query, quint32 Id, QByteArray Context)
                : query_(std::move(Query)), id_(Id), names_(query_.match_ == "props"
                    ? SearchRequest{query_.text_, "syntax", query_.scope_, 0, 1000, 0, query_.sort_, query_.descending_, query_.sdkFlags_} : query_), context_(std::move(Context))
            {
                if (query_.match_ == "content") contentCancel_ = std::make_shared<std::atomic_bool>(false);
            }
        };
        QHash<QLocalSocket*, std::shared_ptr<QueryCursor>> cursors_;
        void closeCursor(QLocalSocket* Client);
    };
}
