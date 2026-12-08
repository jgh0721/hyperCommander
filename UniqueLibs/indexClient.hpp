#pragma once

#include "commonLibs/index/indexProtocol.hpp"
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

    class IndexClient
    {
    public:
        // Pool threads may change between pages. Only the native handle crosses threads.
        class Connection {
            friend class IndexClient;
            HANDLE handle_ = nullptr;
        public:
            Connection() = default;
            Connection(const Connection&) = delete;
            ~Connection() { Reset(); }
            void Reset() { if (handle_) CloseHandle(std::exchange(handle_, nullptr)); }
        };
        explicit IndexClient(QString Pipe = SelectedPipeName()) : pipe_(std::move(Pipe)) {}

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

        // 한 프레임(MaxPayload)보다 큰 응답: Partial 프레임들의 페이로드를 Final 프레임까지 이어 붙인다.
        std::optional<QByteArray> RequestStream(Message Type, const QByteArray& Payload, int TimeoutMs, qsizetype MaxBytes) const
        {
            if (MaxBytes < 1) return {};
            return exchange(Type, Payload, TimeoutMs, {}, MaxBytes);
        }
    private:
        std::optional<QByteArray> exchange(Message Type, const QByteArray& Payload, int TimeoutMs, std::stop_token Stop, qsizetype MaxStream,
            Connection* Session = nullptr) const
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
                if (!DuplicateHandle(GetCurrentProcess(), Session->handle_, GetCurrentProcess(), &PipeHandle, 0, FALSE, DUPLICATE_SAME_ACCESS)) return {};
            } else for (;;) {
                // A user-mode server never needs to impersonate the caller to answer a request.
                const DWORD Write = pipe_ == QStringLiteral("HyperCommander.Index") ? FILE_WRITE_DATA : GENERIC_WRITE;
                PipeHandle = CreateFileW(Name.c_str(), GENERIC_READ | Write, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
                if (PipeHandle != INVALID_HANDLE_VALUE) break;
                const auto Remaining = DeadlineAt.remainingTime();
                if (GetLastError() != ERROR_PIPE_BUSY || Remaining <= 0 || !WaitNamedPipeW(Name.c_str(), DWORD(Remaining))) return {};
            }
            if (pipe_ == QStringLiteral("HyperCommander.Index") && !RegisteredServicePeer(PipeHandle)) { CloseHandle(PipeHandle); return {}; }
            if (Session && !Session->handle_ && !DuplicateHandle(GetCurrentProcess(), PipeHandle, GetCurrentProcess(), &Session->handle_, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                CloseHandle(PipeHandle);
                return {};
            }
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
