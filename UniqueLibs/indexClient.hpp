#pragma once

#include "commonLibs/index/indexProtocol.hpp"
#include "commonLibs/index/remotePipe.hpp"
#include "commonLibs/index/propsProtocol.hpp"
#include <QByteArray>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QSettings>
#include <iterator>
#include <utility>
#include <stop_token>
#include <optional>
#include <QScopeGuard>
#include <QtCore/qt_windows.h>

namespace hc::index
{
    inline QString UserPipeName()
    {
        const auto Root = QFileInfo(QCoreApplication::applicationDirPath()).canonicalFilePath();
        const auto Profile = (QDir::cleanPath(QDir::homePath()) + '\n' + Root).toCaseFolded().toUtf8();
        return "HyperCommander.Index.User." + QString::fromLatin1(QCryptographicHash::hash(Profile, QCryptographicHash::Sha256).toHex());
    }

    inline QString SelectedPipeName()
    {
        QSettings Settings("HKEY_CURRENT_USER\\Software\\HyperCommander\\Indexer", QSettings::NativeFormat);
        return Settings.value("Startup") == "service" ? QStringLiteral("HyperCommander.Index") : UserPipeName();
    }

    inline bool RegisteredServicePeer(HANDLE Pipe)
    {
        ULONG Pid = 0;
        if (!GetNamedPipeServerProcessId(Pipe, &Pid) || !Pid) return false;
        const auto Manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (!Manager) return false;
        const auto CloseManager = qScopeGuard([&] { CloseServiceHandle(Manager); });
        const auto Service = OpenServiceW(Manager, L"HyperCommanderIndex", SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
        if (!Service) return false;
        const auto CloseService = qScopeGuard([&] { CloseServiceHandle(Service); });
        SERVICE_STATUS_PROCESS Status{};
        DWORD Bytes = 0;
        if (!QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&Status), sizeof(Status), &Bytes)
            || Status.dwProcessId != Pid || Status.dwCurrentState != SERVICE_RUNNING) return false;
        QueryServiceConfigW(Service, nullptr, 0, &Bytes);
        if (!Bytes || Bytes > 8192) return false;
        QByteArray Buffer(Bytes, Qt::Uninitialized);
        const auto Config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Buffer.data());
        if (!QueryServiceConfigW(Service, Config, Bytes, &Bytes) || !Config->lpBinaryPathName) return false;
        const auto Image = QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath()).filePath("hc-indexd.exe"));
        return !QString::fromWCharArray(Config->lpBinaryPathName).compare('"' + Image + "\" service", Qt::CaseInsensitive);
    }

    inline QByteArray Frame(Message Type, std::uint32_t Id, std::uint16_t Flags, const QByteArray& Payload)
    {
        if (Payload.size() > MaxPayload) return {};
        const FrameHeader Header{static_cast<std::uint32_t>(Payload.size()), Type, Flags, Id};
        QByteArray Bytes(reinterpret_cast<const char*>(&Header), sizeof(Header));
        Bytes.append(Payload);
        return Bytes;
    }

    struct SearchCapabilities {
        quint32 options_ = 0;
        bool snippet_ = false, service_ = false;
        int props_ = 0;

        static SearchCapabilities FromHello(const QJsonObject& Hello)
        {
            const bool Supported = Hello["version"].toInt() == ProtocolVersion && Hello["searchVersion"].toInt() == SearchVersion;
            const auto Mask = Hello["queryOptions"].toInt();
            const bool Service = Hello["mode"].toString() == "service";
            return {Supported && Mask > 0 ? quint32(Mask) & QueryOptions : 0,
                Supported && !Service && Hello["snippet"].toBool(), Service, propsWire::Negotiated(Hello)};
        }
    };

    class IndexClient
    {
    public:
        // Pool threads may change between pages. Only the native handle crosses threads.
        class Connection {
            friend class IndexClient;
            HANDLE handle_ = nullptr;
            QString name_;
        public:
            Connection() = default;
            Connection(const Connection&) = delete;
            ~Connection() { Reset(); }
            void Reset() { if (handle_) CloseHandle(std::exchange(handle_, nullptr)); name_.clear(); }
        };
        explicit IndexClient(QString Pipe = SelectedPipeName()) : pipe_(std::move(Pipe)) {}

        bool Remote() const { return RemotePipe(pipe_); }

        // 접근 거절, 응답 실패와 파이프 자체가 없는 경우를 구분한다.
        std::optional<QByteArray> RequestStats(DWORD& OpenError, std::stop_token Stop = {}) const
        {
            OpenError = ERROR_SUCCESS;
            return exchange(Message::Stats, {}, 500, Stop, 0, nullptr, &OpenError);
        }

        std::optional<QByteArray> Request(Message Type, const QByteArray& Payload = {}, int TimeoutMs = -1, std::stop_token Stop = {}) const
        {
            return exchange(Type, Payload, TimeoutMs, Stop, 0);
        }
        std::optional<QByteArray> Request(Connection& Session, Message Type, const QByteArray& Payload,
            int TimeoutMs, std::stop_token Stop = {}) const
        {
            auto Result = exchange(Type, Payload, TimeoutMs, Stop, 0, &Session);
            if (!Result) Session.Reset();
            return Result;
        }

        // Nonblocking, read-only wakeup channel. The owner reconnects if the daemon restarts.
        bool Subscribe(QLocalSocket& Socket, const QString& Folder, std::function<void(QStringList)> Notify) const
        {
            if (RemotePipe(pipe_) || !propsWire::LocalPath(Folder) || pipe_.isEmpty() || pipe_.contains('/') || pipe_.contains('\\')) return false;
            const auto Name = (QStringLiteral("\\\\.\\pipe\\") + pipe_).toStdWString();
            const bool Service = pipe_ == "HyperCommander.Index";
            const auto Pipe = CreateFileW(Name.c_str(), GENERIC_READ | FILE_WRITE_DATA,
                0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (Pipe == INVALID_HANDLE_VALUE) return false;
            Socket.setReadBufferSize(sizeof(FrameHeader) + MaxPayload);
            if ((Service && !RegisteredServicePeer(Pipe)) || !Socket.setSocketDescriptor(reinterpret_cast<qintptr>(Pipe))) {
                CloseHandle(Pipe);
                return false;
            }
            QObject::connect(&Socket, &QLocalSocket::readyRead, &Socket, [&Socket, Folder, Notify, Hello = true]() mutable {
                while (Socket.bytesAvailable() >= sizeof(FrameHeader)) {
                    FrameHeader H{};
                    if (Socket.peek(reinterpret_cast<char*>(&H), sizeof(H)) != sizeof(H) || H.length_ > MaxPayload ||
                        H.requestId_ != (Hello ? 1 : 2) || H.type_ != (Hello ? Message::Hello : Message::PropsSubscribe))
                        return Socket.abort();
                    if (Socket.bytesAvailable() < qint64(sizeof(H) + H.length_)) return;
                    Socket.read(sizeof(H));
                    const auto Body = Socket.read(H.length_);
                    const auto Object = QJsonDocument::fromJson(Body).object();
                    if (Hello) {
                        if (H.flags_ != Final || !(propsWire::Negotiated(Object) & propsWire::Subscribe)) return Socket.abort();
                        Hello = false;
                        Socket.write(Frame(Message::PropsSubscribe, 2, 0, Folder.toUtf8()));
                        Socket.flush();
                        continue;
                    }
                    if (Body == propsWire::Rescan) { Notify({}); continue; }
                    if (H.flags_ != Partial) return Socket.abort();
                    if (Object["subscribed"].toBool()) continue;
                    const auto Paths = Object["paths"].toArray();
                    if (Object["scope"] != Folder || Paths.isEmpty() || Paths.size() > propsWire::MaxChanges) return Socket.abort();
                    QStringList Changes;
                    for (const auto& Item : Paths) {
                        const auto Path = Item.toString();
                        if (!propsWire::LocalPath(Path) || !Path.startsWith(Folder.endsWith('/') ? Folder : Folder + '/', Qt::CaseInsensitive))
                            return Socket.abort();
                        Changes.append(Path);
                    }
                    Notify(Changes);
                }
            });
            Socket.write(Frame(Message::Hello, 1, 0, propsWire::Hello(propsWire::Subscribe)));
            Socket.flush();
            return true;
        }

        std::optional<SearchCapabilities> NegotiateSearch(Connection& Session, std::stop_token Stop = {}) const
        {
            const auto Reply = Request(Session, Message::Hello, propsWire::Hello(), 1000, Stop);
            if (!Reply) return {};
            const auto Hello = QJsonDocument::fromJson(*Reply).object();
            if (Hello["version"].toInt() != ProtocolVersion) return {};
            return SearchCapabilities::FromHello(Hello);
        }

        int Negotiate(Connection& Session, int Bits, std::stop_token Stop = {}) const
        {
            const auto Hello = Request(Session, Message::Hello, propsWire::Hello(Bits), 1000, Stop);
            return Hello ? propsWire::Negotiated(QJsonDocument::fromJson(*Hello).object()) & Bits : 0;
        }

        // 한 프레임(MaxPayload)보다 큰 응답: Partial 프레임들의 페이로드를 Final 프레임까지 이어 붙인다.
        std::optional<QByteArray> RequestStream(Message Type, const QByteArray& Payload, int TimeoutMs, qsizetype MaxBytes) const
        {
            if (MaxBytes < 1) return {};
            return exchange(Type, Payload, TimeoutMs, {}, MaxBytes);
        }
    private:
        std::optional<QByteArray> exchange(Message Type, const QByteArray& Payload, int TimeoutMs, std::stop_token Stop, qsizetype MaxStream,
            Connection* Session = nullptr, DWORD* OpenError = nullptr) const
        {
            const auto Bytes = Frame(Type, 1, 0, Payload);
            if (TimeoutMs == -1) TimeoutMs = Type == Message::Shutdown ? 30000 : 50;
            if (Bytes.isEmpty() || TimeoutMs < 1) return {};
            QDeadlineTimer DeadlineAt(TimeoutMs, Qt::PreciseTimer);
            QLocalSocket Socket;
            Socket.setReadBufferSize(sizeof(FrameHeader) + MaxPayload);
            if (pipe_.isEmpty() || pipe_.contains('\\') || pipe_.contains('/') || pipe_.contains(QChar::Null)) return {};
            const auto Name = (QStringLiteral("\\\\.\\pipe\\") + pipe_).toStdWString();
            HANDLE PipeHandle = INVALID_HANDLE_VALUE;
            if (Session && Session->handle_) {
                if (Session->name_ != pipe_ && (Remote() || RemotePipe(Session->name_))) return {};
                if (!DuplicateHandle(GetCurrentProcess(), Session->handle_, GetCurrentProcess(), &PipeHandle, 0, FALSE, DUPLICATE_SAME_ACCESS)) return {};
            } else for (;;) {
                // A user-mode server never needs to impersonate the caller to answer a request.
                constexpr DWORD Write = FILE_WRITE_DATA;
                PipeHandle = CreateFileW(Name.c_str(), GENERIC_READ | Write, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
                if (PipeHandle != INVALID_HANDLE_VALUE) break;
                const auto Reason = GetLastError();
                const auto Remaining = DeadlineAt.remainingTime();
                if (Reason != ERROR_PIPE_BUSY || Remaining <= 0 || !WaitNamedPipeW(Name.c_str(), DWORD(Remaining))) {
                    if (OpenError) *OpenError = Reason;
                    return {};
                }
            }
            if (RemotePipe(pipe_) && !PipeLease::Check(pipe_, PipeHandle)) { CloseHandle(PipeHandle); return {}; }
            if (pipe_ == QStringLiteral("HyperCommander.Index") && !RegisteredServicePeer(PipeHandle)) { CloseHandle(PipeHandle); return {}; }
            if (Session && !Session->handle_ && !DuplicateHandle(GetCurrentProcess(), PipeHandle, GetCurrentProcess(), &Session->handle_, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                CloseHandle(PipeHandle);
                return {};
            }
            if (Session) Session->name_ = pipe_;
            if (!Socket.setSocketDescriptor(reinterpret_cast<qintptr>(PipeHandle))) { CloseHandle(PipeHandle); return {}; }
            HANDLE Peer = nullptr;
            const auto Release = qScopeGuard([&] { if (Peer) CloseHandle(Peer); });
            if (Type == Message::Shutdown) {
                ULONG Pid = 0;
                if (!GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(Socket.socketDescriptor()), &Pid)) return {};
                Peer = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
                wchar_t Image[32768];
                DWORD Count = DWORD(std::size(Image));
                if (!Peer || !QueryFullProcessImageNameW(Peer, 0, Image, &Count)) return {};
                const auto Expected = QFileInfo(QCoreApplication::applicationDirPath() + "/hc-indexd.exe").canonicalFilePath();
                if (Expected.isEmpty() || QFileInfo(QString::fromWCharArray(Image, Count)).canonicalFilePath().compare(Expected, Qt::CaseInsensitive)) return {};
            }
            if (Socket.write(Bytes) != Bytes.size()) return {};
            const auto WaitFor = [&](qint64 Size) {
                while (Socket.bytesAvailable() < Size) {
                    if (Stop.stop_requested() || DeadlineAt.hasExpired()) return false;
                    const auto Left = static_cast<int>(DeadlineAt.remainingTime());
                    // On Windows an expired poll can return false without setting SocketTimeoutError.
                    if (!Socket.waitForReadyRead(Stop.stop_possible() ? std::min(50, Left) : Left)
                        && Socket.state() != QLocalSocket::ConnectedState && Socket.bytesAvailable() < Size) return false;
                }
                return true;
            };
            Socket.flush();
            QByteArray Response;
            for (;;) {
                FrameHeader Header{};
                if (!WaitFor(sizeof(Header)) || Socket.read(reinterpret_cast<char*>(&Header), sizeof(Header)) != sizeof(Header)) return {};
                const bool Last = Header.flags_ == Final;
                if (Header.type_ != Type || Header.requestId_ != 1 || Header.length_ > MaxPayload
                    || (!Last && (!MaxStream || Header.flags_ != Partial))) return {};
                if (Response.size() + qsizetype(Header.length_) > (MaxStream ? MaxStream : qsizetype(MaxPayload))) return {};
                if (!WaitFor(Header.length_)) return {};
                Response += Socket.read(Header.length_);
                if (Last) break;
            }
            if (Peer && WaitForSingleObject(Peer, DWORD(DeadlineAt.remainingTime())) != WAIT_OBJECT_0) return {};
            return Response;
        }
        QString pipe_;
    };
}
