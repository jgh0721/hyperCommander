#pragma once
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <qt_windows.h>
#include <sddl.h>
#include "../../Qt/sha256.hpp"

namespace hc::ipc
{
    // Keep legacy endpoint names byte-for-byte stable.
    inline QString Canonical(const QString &Path)
    {
        QFileInfo Info(Path);
        auto Resolved = Info.canonicalFilePath();
        return QDir::cleanPath(Resolved.isEmpty() ? Info.absoluteFilePath() : Resolved).toCaseFolded();
    }
    inline QString Digest(const QJsonArray &Scope)
    {
        return QString::fromLatin1(crypto::Sha256::Hash(QJsonDocument(Scope).toJson(QJsonDocument::Compact)).toHex());
    }
    inline bool GateOpen(const QString &Name)
    {
        auto Event = OpenEventW(SYNCHRONIZE, FALSE, Name.toStdWString().c_str());
        if (!Event)
            return GetLastError() == ERROR_FILE_NOT_FOUND;
        CloseHandle(Event);
        return false;
    }
    inline QString Image(HANDLE Process)
    {
        wchar_t Path[32768];
        DWORD Count = std::size(Path);
        if (!QueryFullProcessImageNameW(Process, 0, Path, &Count))
            return {};
        return QFileInfo(QString::fromWCharArray(Path, Count)).absoluteFilePath();
    }
    inline QByteArray Identity(HANDLE Process, bool Integrity = false)
    {
        HANDLE Token = nullptr;
        if (!OpenProcessToken(Process, TOKEN_QUERY, &Token))
            return {};
        DWORD Size = 0;
        GetTokenInformation(Token, TokenUser, nullptr, 0, &Size);
        QByteArray User(Size, 0);
        TOKEN_STATISTICS Stats{};
        TOKEN_ELEVATION Elevation{};
        DWORD Session = 0;
        bool Ok = Size && GetTokenInformation(Token, TokenUser, User.data(), Size, &Size) &&
                  GetTokenInformation(Token, TokenStatistics, &Stats, sizeof Stats, &Size) &&
                  GetTokenInformation(Token, TokenElevation, &Elevation, sizeof Elevation, &Size) &&
                  GetTokenInformation(Token, TokenSessionId, &Session, sizeof Session, &Size);
        QByteArray Extra;
        if (Ok && Integrity)
        {
            GetTokenInformation(Token, TokenIntegrityLevel, nullptr, 0, &Size);
            QByteArray Label(Size, 0);
            Ok = Size && GetTokenInformation(Token, TokenIntegrityLevel, Label.data(), Size, &Size);
            if (Ok)
            {
                auto Sid = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(Label.data())->Label.Sid;
                Extra = ":" + QByteArray::number(*GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1));
            }
        }
        CloseHandle(Token);
        if (!Ok)
            return {};
        wchar_t *Sid = nullptr;
        if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(User.data())->User.Sid, &Sid))
            return {};
        auto Result = QString::fromWCharArray(Sid).toUtf8();
        LocalFree(Sid);
        return Result + ':' + QByteArray::number(Stats.AuthenticationId.HighPart) + ':' +
               QByteArray::number(Stats.AuthenticationId.LowPart) + ':' + QByteArray::number(Elevation.TokenIsElevated) +
               ':' + QByteArray::number(Session) + Extra;
    }
} // namespace hc::ipc
