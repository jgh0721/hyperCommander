#pragma once

#include "UniqueLibs/indexClient.hpp"
#include <QProcess>
#include <QSettings>
#include <functional>

namespace hc::index
{
    enum class StartupMode { OnDemand, Logon, Service };

    inline QString StartupKey(StartupMode Mode)
    {
        if (Mode == StartupMode::OnDemand) return QStringLiteral("onDemand");
        if (Mode == StartupMode::Service) return QStringLiteral("service");
        return QStringLiteral("logon");
    }

    inline QString IndexExecutable()
    {
        return QDir(QCoreApplication::applicationDirPath()).filePath("hc-indexd.exe");
    }

    inline StartupMode UserStartupMode()
    {
        QSettings Settings("HKEY_CURRENT_USER\\Software\\HyperCommander\\Indexer", QSettings::NativeFormat);
        const auto Value = Settings.value("Startup", "logon").toString();
        if (Value == "service") return StartupMode::Service;
        return Value == "onDemand" ? StartupMode::OnDemand : StartupMode::Logon;
    }

    inline bool UpdateRunEntry(QSettings& Run, StartupMode Mode, const QString& Executable)
    {
        const auto Command = '"' + QDir::toNativeSeparators(Executable) + "\" user";
        if (Mode != StartupMode::Logon) {
            if (Run.contains("HyperCommanderIndex")) Run.remove("HyperCommanderIndex");
        } else if (Run.value("HyperCommanderIndex").toString() != Command) {
            Run.setValue("HyperCommanderIndex", Command);
        }
        Run.sync();
        return Run.status() == QSettings::NoError;
    }

    inline bool SyncRunEntry(StartupMode Mode)
    {
        QSettings Run("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
        return UpdateRunEntry(Run, Mode, IndexExecutable());
    }

    inline bool UserCanLaunch()
    {
        HANDLE Token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) return false;
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        const bool Normal = GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size) && !Elevation.TokenIsElevated;
        CloseHandle(Token);
        return Normal;
    }

    inline bool StartUserIndexer(StartupMode Mode)
    {
        if (Mode == StartupMode::Service || !UserCanLaunch()) return false;
        if (IndexClient(UserPipeName()).Request(Message::Ping)) return true;
        if (!QFileInfo(IndexExecutable()).isFile()) return false;
        QStringList Arguments{"user"};
        if (Mode == StartupMode::OnDemand) Arguments.append("--on-demand");
        QProcess Process;
        Process.setProgram(IndexExecutable());
        Process.setWorkingDirectory(QCoreApplication::applicationDirPath());
        Process.setArguments(Arguments);
        Process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* Arguments) {
            Arguments->flags |= CREATE_NO_WINDOW;
        });
        return Process.startDetached();
    }

    inline bool SelectUserStartupMode(StartupMode Mode, const std::function<bool(bool)>& ChangeService = {})
    {
        if (!UserCanLaunch()) return false;
        const auto Previous = UserStartupMode();
        if (Previous == Mode) return SyncRunEntry(Mode);
        const bool ServiceChange = Previous == StartupMode::Service || Mode == StartupMode::Service;
        if (ServiceChange && (!ChangeService || !ChangeService(Mode == StartupMode::Service))) return false;
        const auto RestoreService = [&] { if (ServiceChange) ChangeService(Previous == StartupMode::Service); };
        if (!SyncRunEntry(Mode)) { RestoreService(); return false; }
        QSettings Settings("HKEY_CURRENT_USER\\Software\\HyperCommander\\Indexer", QSettings::NativeFormat);
        Settings.setValue("Startup", StartupKey(Mode));
        Settings.sync();
        if (Settings.status() != QSettings::NoError) { SyncRunEntry(Previous); RestoreService(); return false; }

        IndexClient Client(UserPipeName());
        if ((Previous != StartupMode::Service && Client.Request(Message::Ping) && !Client.Request(Message::Shutdown, {}, 3000))
            || (Mode == StartupMode::Logon && !StartUserIndexer(Mode))) {
            Settings.setValue("Startup", StartupKey(Previous));
            Settings.sync();
            SyncRunEntry(Previous);
            RestoreService();
            if (Previous == StartupMode::Logon) StartUserIndexer(Previous);
            return false;
        }
        return true;
    }

    inline std::wstring ClientLifetimeName(const QString& Pipe)
    {
        return ("Global\\HC.Index.Clients." + QString::fromLatin1(QCryptographicHash::hash(Pipe.toUtf8(), QCryptographicHash::Sha256).toHex())).toStdWString();
    }

    // Existence tracks every HC process for this installation, including abnormal exits.
    class ClientLifetime
    {
    public:
        explicit ClientLifetime(const QString& Pipe = UserPipeName())
            : handle_(CreateMutexExW(nullptr, ClientLifetimeName(Pipe).c_str(), 0, SYNCHRONIZE)) {}
        ~ClientLifetime() { if (handle_) CloseHandle(handle_); }
        ClientLifetime(const ClientLifetime&) = delete;
        ClientLifetime& operator=(const ClientLifetime&) = delete;
    private:
        HANDLE handle_;
    };
}
