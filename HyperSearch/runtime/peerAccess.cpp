#include "stdafx.h"
#include "peerAccess.hpp"

/// 모듈
#include "multiIndexSession.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/computers.hpp"
#include "commonLibs/remote/storage/read.hpp"
#include "commonLibs/storage/materializedContent.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QElapsedTimer>
#include <QThreadPool>
#include <mutex>

namespace hc::search
{
    namespace
    {
        PeerFault faultOf(const storage::Error& Error)
        {
            const auto Code = QString::fromStdString(Error.code_);
            if (Code == "peer.unknown") return PeerFault::Unknown;
            if (Code == "peer.version" || Code == "protocol.version") return PeerFault::Version;
            if (Code == "peer.refused") return PeerFault::Refused;
            if (Code == "peer.revoked") return PeerFault::Revoked;
            if (Code == "peer.key-changed") return PeerFault::KeyChanged;
            if (Code == "peer.updating") return PeerFault::Updating;
            if (Error.category_ == storage::ErrorCategory::AccessDenied) return PeerFault::Denied;
            return PeerFault::Offline;
        }
    }

    PeerAccess MakePeerAccess(QString Config, QJsonObject Tags, std::shared_ptr<remote::Client> Control)
    {
        // 중개자는 첫 요청 때 시작한다. 다른 PC를 고르지 않으면 아무 프로세스도 띄우지 않는다.
        if (!Control) Control = std::make_shared<remote::Client>(Config);
        const auto Server = [Control](const QString& Pc) {
            remote::Endpoint To{Control,Pc};
            To.peer_ = true;
            return To;
        };
        PeerAccess Access;
        Access.computers_ = [Config] {
            QList<PeerComputer> List;
            for (const auto& Pc : remote::peer::Computers(Config)) List.append({Pc.id_,Pc.name_});
            return List;
        };
        Access.open_ = [=](const QString& Pc) { return PeerIndex(Control,Config,Pc,Tags); };
        Access.explain_ = [Server](const QString& Pc, std::stop_token Stop) {
            storage::OperationContext Context;
            Context.stopToken_ = Stop;
            const auto Drives = Server(Pc).Call("fs.list",{{1,"hc://"+Pc+"/"},{2,""},{3,256},{4,""},{6,true}},Context);
            if (!Drives.HasValue()) return faultOf(Drives.Failure());
            return Drives.Value().rows_.isEmpty() ? PeerFault::Denied : PeerFault::IndexOff;
        };
        Access.document_ = [Server](const QString& Uri, std::stop_token Stop) -> std::shared_ptr<storage::IContentSource> {
            const auto At = remote::Parse(Uri);
            if (!At) return {};
            storage::OperationContext Context;
            Context.stopToken_ = Stop;
            const auto Peer = Server(Uri.section('/',2,2));
            const auto Entry = Peer.Stat(*At,Context);
            if (!Entry.HasValue() || Entry.Value().directory_) return {};
            return std::make_shared<storage::ProviderContentSource>(remote::MakeReader(Peer),Entry.Value());
        };
        // HC가 연결해 둔 PC. 화면을 멈추지 않도록 마지막으로 안 값을 돌려주고 새 값은 뒤에서 묻는다.
        struct Memory {
            std::mutex lock_;
            QStringList ids_;
            QElapsedTimer age_;
            bool asking_ = false;
        };
        Access.connected_ = [Config, Known = std::make_shared<Memory>()] {
            std::lock_guard Guard(Known->lock_);
            if (!Known->asking_ && (!Known->age_.isValid() || Known->age_.hasExpired(1000))) {
                Known->asking_ = true;
                QThreadPool::globalInstance()->start([Config, Known] {
                    auto Ids = remote::ConnectedComputers(Config);
                    std::lock_guard Lock(Known->lock_);
                    Known->ids_ = std::move(Ids);
                    Known->age_.start();
                    Known->asking_ = false;
                });
            }
            return Known->ids_;
        };
        if (!Access.computers_().isEmpty()) Access.connected_();
        return Access;
    }

    bool OpenPeerDocument(const QString& Config, const QString& Uri)
    {
        settings::Repository Settings(Config);
        const auto Handlers = document::SharedHandlerCatalog(Settings);
        document::HandlerSelection Selection;
        Selection.names_ = {QByteArray::fromPercentEncoding(Uri.section('/',-1).toLatin1()).toStdString()};
        const auto Found = document::DocumentHandlerResolver::Resolve(Handlers->registry_,
            document::DocumentIntent::View,Selection,Handlers->defaultView_);
        const auto Program = QCoreApplication::applicationDirPath() + "/HyperEditor.exe";
        return std::find(Found.candidates_.cbegin(),Found.candidates_.cend(),"builtin.hyperviewer") != Found.candidates_.cend()
            && QProcess::startDetached(Program,{"--config-dir",Config,Uri});
    }
}
