#include "stdafx.h"
#include "channel.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QtEndian>
#include <qt_windows.h>

namespace hc::inspector
{
    constexpr quint32 Limit = 1024 * 1024;

    static QByteArray identity(HANDLE Process)
    {
        HANDLE Token = nullptr;
        if (!OpenProcessToken(Process, TOKEN_QUERY, &Token)) return {};
        const auto Close = qScopeGuard([&] { CloseHandle(Token); });
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        if (!GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size) || Elevation.TokenIsElevated) return {};
        TOKEN_STATISTICS Stats{};
        if (!GetTokenInformation(Token, TokenStatistics, &Stats, sizeof(Stats), &Size)) return {};
        QByteArray Id(reinterpret_cast<const char*>(&Stats.AuthenticationId), sizeof(LUID));
        for (auto Type : {TokenUser, TokenIntegrityLevel}) {
            GetTokenInformation(Token, Type, nullptr, 0, &Size);
            if (!Size || Size > 65536) return {};
            QByteArray Data(Size, Qt::Uninitialized);
            if (!GetTokenInformation(Token, Type, Data.data(), Size, &Size)) return {};
            auto Sid = reinterpret_cast<SID_AND_ATTRIBUTES*>(Data.data())->Sid;
            Id.append(static_cast<const char*>(Sid), GetLengthSid(Sid));
        }
        return Id;
    }

    bool AllowedProcess() { return !identity(GetCurrentProcess()).isEmpty(); }

    QString Endpoint()
    {
        return "HyperInspector-v1-" + QCryptographicHash::hash(identity(GetCurrentProcess()), QCryptographicHash::Sha256).toHex().left(24);
    }

    QString Peer(QLocalSocket* Socket, bool Server, quint32& Pid)
    {
        ULONG PeerId = 0;
        auto Pipe = reinterpret_cast<HANDLE>(Socket->socketDescriptor());
        if (!(Server ? GetNamedPipeServerProcessId(Pipe, &PeerId) : GetNamedPipeClientProcessId(Pipe, &PeerId))) return {};
        DWORD Session = 0, Local = 0;
        if (!ProcessIdToSessionId(PeerId, &Session) || !ProcessIdToSessionId(GetCurrentProcessId(), &Local) || Session != Local) return {};
        const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, PeerId);
        if (!Process) return {};
        const auto Close = qScopeGuard([&] { CloseHandle(Process); });
        const auto Id = identity(Process);
        if (Id.isEmpty() || Id != identity(GetCurrentProcess())) return {};
        std::wstring Image(32768, 0);
        DWORD Size = DWORD(Image.size());
        if (!QueryFullProcessImageNameW(Process, 0, Image.data(), &Size)) return {};
        const QFileInfo File(QString::fromWCharArray(Image.data(), Size));
        if (File.canonicalPath().isEmpty() || File.canonicalPath().compare(QFileInfo(QCoreApplication::applicationFilePath()).canonicalPath(), Qt::CaseInsensitive)) return {};
        Pid = PeerId;
        return File.fileName();
    }

    QByteArray Frame(const QJsonObject& Message)
    {
        auto Body = QCborValue::fromJsonValue(Message).toCbor();
        if (Body.isEmpty() || Body.size() > Limit) return {};
        const auto Size = qToBigEndian(quint32(Body.size()));
        return QByteArray(reinterpret_cast<const char*>(&Size), 4) + Body;
    }

    Channel::Channel(QLocalSocket* Socket) : QObject(Socket), socket_(Socket)
    {
        Socket->setReadBufferSize(Limit + 4);
        connect(Socket, &QLocalSocket::readyRead, this, &Channel::read);
        QTimer::singleShot(0, this, &Channel::read);
    }

    bool Channel::Send(const QJsonObject& Message)
    {
        const auto Bytes = Frame(Message);
        if (Bytes.isEmpty() || socket_->bytesToWrite() > 2 * Limit || socket_->write(Bytes) != Bytes.size()) {
            socket_->abort();
            return false;
        }
        return true;
    }

    void Channel::read()
    {
        if (reading_) return;
        QScopedValueRollback Guard(reading_, true);
        for (int I = 0; I < 8; ++I) {
            if (socket_->bytesAvailable() < 4) return;
            const auto Size = qFromBigEndian<quint32>(socket_->peek(4).constData());
            if (!Size || Size > Limit) { socket_->abort(); return; }
            if (socket_->bytesAvailable() < Size + 4) return;
            socket_->read(4);
            QCborParserError Error;
            const auto Value = QCborValue::fromCbor(socket_->read(Size), &Error);
            if (Error.error != QCborError::NoError || !Value.isMap() || !receive_) { socket_->abort(); return; }
            receive_(Value.toJsonValue().toObject());
        }
        QTimer::singleShot(0, this, &Channel::read);
    }
}
