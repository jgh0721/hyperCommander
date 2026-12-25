#include "stdafx.h"
#include "loader.hpp"

/// 모듈
#include "sshPins.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/ipc/pipe.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include <QFileInfo>
#include "commonLibs/Qt/sha256.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <array>

namespace hc::remote
{
    bool ManifestValid(const QByteArray &Bytes)
    {
        const QJsonObject Expected{{"id", "hc.builtin.ssh"},
                                   {"abi", 1},
                                   {"library", "HyperSsh.dll"},
                                   {"features", QJsonArray{"session", "exec", "sftp"}}};
        return QJsonDocument::fromJson(Bytes).object() == Expected;
    }
    namespace
    {
#if HC_REMOTE_SIGNED
        // Signed packages list only the three carriers. Bind all locked final files to that inventory.
        bool listed(const QString& Root, const std::array<QString, 4>& Names, const std::array<QByteArray, 3>& Hashes)
        {
            QFile Inventory(Root + "/product-inventory.json");
            if (!Inventory.open(QIODevice::ReadOnly) || Inventory.size() > 1048576) return false;
            const auto Prefix = QString(layout::RootCarrier) + '/';
            const auto Dir = QString(layout::HyperSshPackage) + '/';
            std::array<bool, 3> Seen{};
            for (const auto V : QJsonDocument::fromJson(Inventory.readAll()).object()["files"].toArray())
            {
                const auto Row = V.toObject();
                const auto Path = Row["path"].toString();
                if (Path.startsWith(Dir, Qt::CaseInsensitive)) return false;
                if (!Path.startsWith(Prefix + Dir, Qt::CaseInsensitive)) continue;
                int I = 0;
                while (I < 3 && Path != Prefix + Names[I]) ++I;
                if (I == 3 || Seen[I] || Row["sha256"].toString().toLatin1() != Hashes[I]
                    || Row["size"].toInteger(-1) != QFileInfo(Root + '/' + Names[I]).size()) return false;
                Seen[I] = true;
            }
            return Seen[0] && Seen[1] && Seen[2];
        }
#endif
        struct Package
        {
            std::array<Handle, 4> locks_;
            HMODULE ssh_ = nullptr, engine_ = nullptr;
            ~Package()
            {
                if (engine_)
                    FreeLibrary(engine_);
                if (ssh_)
                    FreeLibrary(ssh_);
            }
            const HcSshApi *load()
            {
                auto Root = QCoreApplication::applicationDirPath();
                const QString Dir = QString(layout::HyperSshPackage) + '/';
                const std::array<QString, 4> Names{Dir + "HyperSsh.dll", Dir + "HyperSsh.json", Dir + "source-lock.json",
                                                   "Libs/ssh.dll"};
                const std::array<QByteArray, 3> Pins{EnginePin, HyperSsh_json, source_lock_json};
                auto Hashes = Pins;
                for (int I = 0; I < 4; ++I)
                {
                    auto Name = Root + '/' + Names[I];
                    auto Path = QDir::toNativeSeparators(Name).toStdWString();
                    auto &Lock = locks_[I];
                    Lock = Handle(CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                    BY_HANDLE_FILE_INFORMATION Info{};
                    wchar_t Resolved[32768];
                    if (!Lock || !GetFileInformationByHandle(Lock.value_, &Info) ||
                        Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) ||
                        Info.nNumberOfLinks != 1)
                        return nullptr;
                    auto N = GetFinalPathNameByHandleW(Lock.value_, Resolved, std::size(Resolved), 0);
                    if (!N || N >= std::size(Resolved) ||
                        QString::fromWCharArray(Resolved, N)
                            .compare("\\\\?\\" + QString::fromStdWString(Path), Qt::CaseInsensitive))
                        return nullptr;
                    // ssh.dll is replaceable under the LGPL. Only the HC package is pinned.
                    if (I == 3)
                        continue;
                    QFile F(Name);
                    if (!F.open(QIODevice::ReadOnly) || F.size() > 67108864)
                        return nullptr;
                    auto Bytes = F.readAll();
                    Hashes[I] = crypto::Sha256::Hash(Bytes).toHex();
#if HC_REMOTE_SIGNED
                    if (!I)
                    {
                        if (!TrustedFile(Root, Names[I])) return nullptr;
                    }
                    else
#endif
                    if (Hashes[I] != Pins[I])
                        return nullptr;
                    if (I == 1 && !ManifestValid(Bytes))
                        return nullptr;
                }
#if HC_REMOTE_SIGNED
                if (!listed(Root, Names, Hashes)) return nullptr;
#endif
                if (QFileInfo::exists(Root + "/.update/active.json")) return nullptr;
                auto Load = [&](int Index) {
                    auto Path = QDir::toNativeSeparators(Root + '/' + Names[Index]).toStdWString();
                    return LoadLibraryExW(Path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                };
                if (GetModuleHandleW(L"ssh.dll") || GetModuleHandleW(L"HyperSsh.dll"))
                    return nullptr;
                ssh_ = Load(3);
                if (!ssh_)
                    return nullptr;
                engine_ = Load(0);
                if (!engine_)
                    return nullptr;
                auto Entry = reinterpret_cast<HcSshEntry>(GetProcAddress(engine_, "HcSshGetApi"));
                auto Api = Entry ? Entry(HC_SSH_ABI, sizeof(HcSshApi)) : nullptr;
                if (!Api || Api->version != HC_SSH_ABI || Api->size != sizeof(HcSshApi) || !Api->create || !Api->release ||
                    !Api->connect || !Api->exec || !Api->auth || !Api->methods || !Api->probe || !Api->file ||
                    !Api->shell)
                    return nullptr;
                return Api;
            }
        };
    } // namespace
    const HcSshApi *LoadEngine()
    {
        if (QFileInfo::exists(QCoreApplication::applicationDirPath() + "/.update/active.json")) return nullptr;
        static Package Module;
        static const auto Api = Module.load();
        return Api;
    }
} // namespace hc::remote
