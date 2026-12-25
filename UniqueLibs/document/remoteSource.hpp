#pragma once

/// 모듈
#include "explorer/remoteModel.hpp"
#include "search/remoteSearch.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/read.hpp"

namespace hc::document
{
    // 설정 폴더 하나에 연결 하나. 문서와 탐색기가 같은 중개자 연결을 나누어 쓴다.
    std::shared_ptr<remote::Client> SharedRemoteClient();

    // 등록한 PC 의 트리. HC 안의 뷰어면 연결을 갖지 않고 HC 에 목록과 읽기만 부탁한다.
    std::shared_ptr<explorer::RemoteSource> PeerSource(const QString &Id);
    // HC 안의 뷰어인가. 그 통로의 주소이고, 아니면 비어 있다.
    QJsonObject HostedPipe();
    // HC 가 파일 하나를 읽기 전용으로 열고, 읽을 때 쓸 번호와 크기를 준다.
    storage::Result<QJsonObject> OpenHosted(const QString &Path, const storage::OperationContext &Context);

    // '이 폴더에서 찾기'. 그 PC 가 찾고 맞는 줄만 보낸다.
    search::RemoteSearch RemoteTextSearch();

    // 등록한 PC(peer_)나 SSH 서버의 목록 · 감시 · 찾기 · 파일 조작. 기다리는 일은 모두 작업 스레드에서 한다.
    class EndpointSource final : public explorer::RemoteSource
    {
      public:
        // SSH 는 문서를 열 때 시작한 "open" 의 답을 기다린 뒤에 읽는다. 여기서 새로 인증을 묻지 않는다.
        explicit EndpointSource(remote::Endpoint Server, std::optional<QFuture<remote::Frame>> Opened = {});
        ~EndpointSource() override;
        void List(QObject *Owner, const QString &Folder, std::stop_token Stop, std::function<void(explorer::RemotePage)> Receive) override;
        void Stat(QObject *Owner, const QStringList &Uris, std::stop_token Stop, std::function<void(explorer::RemotePage)> Receive) override;
        bool CanWatch() const override;
        void Watch(QObject *Owner, const QString &Folder, std::stop_token Stop, Changes Receive) override;
        void Find(QObject *Owner, const QString &Folder, const QString &Text, const explorer::RemoteOptions &Options, std::stop_token Stop,
            std::function<void(explorer::RemoteFindPage)> Receive) override;
        void Ancestors(QObject *Owner, const QString &Folder, std::stop_token Stop,
            std::function<void(std::vector<explorer::RemoteAncestor>, QString)> Receive) override;
        void Health(QObject *Owner, std::function<void(explorer::RemoteLink)> Receive) override;
        void Writable(QObject *Owner, std::function<void(bool)> Receive) override;
        void Retry() override;
        void Create(QObject *Owner, const QString &Folder, const QString &Name, bool AsFolder, Changed Receive) override;
        void Rename(QObject *Owner, const explorer::RemoteItem &Item, const QString &Name, Changed Receive) override;
        void Remove(QObject *Owner, const explorer::RemoteItem &Item, Changed Receive) override;

      private:
        struct Shared;
        std::shared_ptr<Shared> shared_;
    };
}
