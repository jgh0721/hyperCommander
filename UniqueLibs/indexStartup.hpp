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

    // TakeOver: the user picked the mode in this installation. KeepLiveOther: automatic sync at HC start,
    // which must not move the entry away from another installation whose indexer still exists, so a copy
    // that was only unpacked and started once does not capture the logon entry.
    enum class RunEntryPolicy { TakeOver, KeepLiveOther };

    // The executable of a Run command written below ("<path>" user); empty for any other form.
    inline QString RunEntryExecutable(const QString& Command)
    {
        if (!Command.startsWith('"')) return {};
        const auto End = Command.indexOf('"', 1);
        return End > 1 ? Command.mid(1, End - 1) : QString{};
    }

    inline bool SameExecutable(const QString& Left, const QString& Right)
    {
        if (Left.isEmpty() || Right.isEmpty()) return false;
        return QDir::cleanPath(QFileInfo(Left).absoluteFilePath()).compare(QDir::cleanPath(QFileInfo(Right).absoluteFilePath()), Qt::CaseInsensitive) == 0;
    }

    inline bool OwnsRunEntry(QSettings& Run, const QString& Executable)
    {
        return SameExecutable(RunEntryExecutable(Run.value("HyperCommanderIndex").toString()), Executable);
    }

    inline bool UpdateRunEntry(QSettings& Run, StartupMode Mode, const QString& Executable, RunEntryPolicy Policy = RunEntryPolicy::TakeOver)
    {
        const auto Command = '"' + QDir::toNativeSeparators(Executable) + "\" user";
        const auto Target = RunEntryExecutable(Run.value("HyperCommanderIndex").toString());
        const bool OtherLive = !Target.isEmpty() && !SameExecutable(Target, Executable) && QFileInfo(Target).isFile();
        const bool MayChange = Policy == RunEntryPolicy::TakeOver || !OtherLive;
        if (Mode != StartupMode::Logon) {
            if (Run.contains("HyperCommanderIndex") && MayChange) Run.remove("HyperCommanderIndex");
        } else if (Run.value("HyperCommanderIndex").toString() != Command && MayChange) {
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

    // HC started with --config-dir naming another folder than this installation's default configuration folder
    // (update tests, isolated profiles) leaves per-user startup state alone. The updater relaunches HC with
    // --config-dir and the folder it ran with (restart.json), which for a normal installation is the default
    // one: that start is not isolated. DefaultDirectory is hc::defaults::ConfigDirectory(applicationDirPath()).
    // Paths compare like settings::ConfigPaths::Resolve spells them (cleanPath of the absolute path), ignoring case.
    inline bool IsolatedConfiguration(const QStringList& Arguments, const QString& DefaultDirectory)
    {
        const auto Spelled = [](const QString& Path) { return QDir::cleanPath(QFileInfo(Path).absoluteFilePath()); };
        for (int Index = 1; Index < Arguments.size(); ++Index) {
            const auto& Arg = Arguments[Index];
            if (Arg == "--") break;
            if (Arg != "--config-dir" && !Arg.startsWith("--config-dir=")) continue;
            QString Explicit;
            if (Arg != "--config-dir") Explicit = Arg.mid(13);
            else if (Index + 1 < Arguments.size() && !Arguments[Index + 1].startsWith("--")) Explicit = Arguments[Index + 1];
            // A missing value is a start the settings refuse; stay out of the user's state.
            if (Explicit.trimmed().isEmpty() || DefaultDirectory.trimmed().isEmpty()) return true;
            return Spelled(Explicit).compare(Spelled(DefaultDirectory), Qt::CaseInsensitive) != 0;
        }
        return false;
    }

    enum class LaunchIndexer { None, Resident, OnDemand };

    // Called once when HC starts. Only the installation that owns the logon entry runs a resident
    // indexer; another copy in logon mode gets an on-demand one that exits with its last HC window.
    inline LaunchIndexer SyncStartupOnLaunch(StartupMode Mode, const QStringList& Arguments, const QString& DefaultConfigDirectory)
    {
        if (IsolatedConfiguration(Arguments, DefaultConfigDirectory)) return LaunchIndexer::None;
        QSettings Run("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
        UpdateRunEntry(Run, Mode, IndexExecutable(), RunEntryPolicy::KeepLiveOther);
        if (Mode != StartupMode::Logon) return LaunchIndexer::None;
        return OwnsRunEntry(Run, IndexExecutable()) ? LaunchIndexer::Resident : LaunchIndexer::OnDemand;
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

    // The active-window marker is advisory. Its name is shared with the indexer in this installation,
    // including a service in session zero. The last foreground HC releases it when focus leaves.
    inline const std::wstring& ActiveWindowMarker()
    {
        static const auto Name = (QStringLiteral("Global\\HC.Index.Foreground.") + QString::fromLatin1(QCryptographicHash::hash(
            QFileInfo(QCoreApplication::applicationDirPath()).canonicalFilePath().toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex())).toStdWString();
        return Name;
    }

    inline bool IndexWindowActive()
    {
        const auto Handle = OpenMutexW(SYNCHRONIZE, FALSE, ActiveWindowMarker().c_str());
        if (!Handle) return false;
        CloseHandle(Handle);
        return true;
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
