#include "stdafx.h"
#include "indexDataStorage.hpp"

/// 모듈
#include "service/indexService.hpp"
#include "service/serviceAccess.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexClient.hpp"
/// 공통 라이브러리
#include "commonLibs/system/serviceControl.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

namespace hc::index
{
    namespace
    {
        constexpr auto UserSettings = "HKEY_CURRENT_USER\\Software\\HyperCommander\\Indexer";
        constexpr auto UserDataKey = "DataDirectory";

        QString DefaultUserData()
        {
            const auto Base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
            return Base.isEmpty() ? QString{} : QDir(Base).filePath("HyperCommander/Index");
        }

        bool Below(const QString& Path, const QString& Parent)
        {
            return !Path.compare(Parent, Qt::CaseInsensitive) || Path.startsWith(Parent.endsWith('/') ? Parent : Parent + '/', Qt::CaseInsensitive);
        }

        bool LocalDirectoryPath(const QString& Path)
        {
            if (Path.size() < 3 || !Path.front().isLetter() || Path.mid(1, 2) != ":/" || Path.contains(QChar::Null)) return false;
            const auto Drive = QDir::toNativeSeparators(Path.left(3)).toStdWString();
            return GetDriveTypeW(Drive.c_str()) == DRIVE_FIXED;
        }

        bool DataFile(const QString& Name) { return IndexDataFile(Name); }

        quint32 StoreUserDataDirectory(const QString& Path)
        {
            HKEY Key = nullptr;
            const auto Open = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\HyperCommander\\Indexer", 0, nullptr,
                REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &Key, nullptr);
            if (Open != ERROR_SUCCESS) return Open;
            const auto Close = qScopeGuard([&] { RegCloseKey(Key); });
            return RegSetValueExW(Key, L"DataDirectory", 0, REG_SZ, reinterpret_cast<const BYTE*>(Path.utf16()),
                DWORD((Path.size() + 1) * sizeof(wchar_t)));
        }
    }

    bool IndexDataFile(const QString& Name)
    {
        // 본문 색인 v2 이름은 content/volumeStore·contentJournal·contentSegmentMerge가 실제로 쓰는 것이다.
        //   vol-{GUID}-<16 hex>-c<세대>.hcci   기본 파일          vol-{GUID}-<16 hex>.hccj   저널
        //   <키>.fold-base|fold-delta|fold-pos-XXXXXX   병합 임시   <키>.hccj.swap-XXXXXX   저널 다시 쓰기 임시
        //   content-state.json   본문 색인 세대(다시 만들기 번호)
        // QTemporaryFile의 XXXXXX는 영숫자 6자다. v1 content.db와 저널은 전환이 끝나면 지우지만, 전환 중 옮기기에도 따라가야 한다.
        static const QRegularExpression Owned(QStringLiteral(
            R"(\A(?:vol-\{[0-9a-f-]{36}\}(?:-[0-9a-f]{24})?-[0-9a-f]{16}(?:-g[0-9]+\.hcix|\.hcj)|)"
            R"(vol-(?:props-)?\{[0-9a-f-]{36}\}-[0-9a-f]{16}(?:-c[0-9]+\.hcci|\.hccj|\.fold-(?:base|delta|pos)-[0-9a-z]{6}|\.hccj\.swap-[0-9a-z]{6})|)"
            R"((?:content|props)-state\.json|content\.db(?:-wal|-shm|-journal)?|hc-indexd\.log(?:\.1)?)\z)"),
            QRegularExpression::CaseInsensitiveOption);
        return Owned.match(Name).hasMatch();
    }

    QString UserDataDirectory()
    {
        QSettings Settings(UserSettings, QSettings::NativeFormat);
        const auto Path = Settings.value(UserDataKey).toString();
        return Path.isEmpty() ? DefaultUserData() : Path;
    }

    DataMoveResult MoveIndexData(const QString& Source, const QString& Parent,
        const std::function<quint32(const QString&)>& Publish, const std::function<bool(const QString&)>& CreatePrivate)
    {
        const auto From = QFileInfo(Source).canonicalFilePath();
        const auto Base = QFileInfo(Parent).canonicalFilePath();
        if (!LocalDirectoryPath(From) || !LocalDirectoryPath(Base) || !QFileInfo(From).isDir() || !QFileInfo(Base).isDir() || Below(Base, From))
            return {{}, ERROR_INVALID_NAME};
        if (!QFileInfo(From).path().compare(Base, Qt::CaseInsensitive)) return {From};
        QLockFile Writer(QDir(From).filePath("writer.lock"));
        Writer.setStaleLockTime(0);
        if (!Writer.tryLock(30000)) return {{}, ERROR_LOCK_VIOLATION};

        const auto Token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Stage = QDir(Base).filePath(".hc-index-move-" + Token);
        auto Destination = QDir(Base).filePath("HyperCommanderIndex");
        if (QFileInfo::exists(Destination)) Destination += '-' + Token;
        if (!(CreatePrivate ? CreatePrivate(Stage) : QDir().mkdir(Stage))) return {{}, ERROR_ACCESS_DENIED};

        QString Work = Stage;
        QStringList Files;
        auto Rollback = qScopeGuard([&] {
            for (const auto& Name : Files) QFile::remove(QDir(Work).filePath(Name));
            QDir().rmdir(Work);
        });
        const auto Entries = QDir(From).entryInfoList(QDir::Files | QDir::Hidden | QDir::System, QDir::Unsorted);
        for (const auto& Entry : Entries) {
            if (!DataFile(Entry.fileName())) continue;
            const DWORD Attributes = GetFileAttributesW(QDir::toNativeSeparators(Entry.absoluteFilePath()).toStdWString().c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES || (Attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {{}, ERROR_ACCESS_DENIED};
            Files.append(Entry.fileName());
            const auto Copy = QDir(Stage).filePath(Entry.fileName());
            if (!QFile::copy(Entry.absoluteFilePath(), Copy) || QFileInfo(Copy).size() != Entry.size()) return {{}, ERROR_WRITE_FAULT};
        }
        if (!MoveFileExW(QDir::toNativeSeparators(Stage).toStdWString().c_str(),
            QDir::toNativeSeparators(Destination).toStdWString().c_str(), MOVEFILE_WRITE_THROUGH)) return {{}, GetLastError()};
        Work = Destination;
        if (const auto Error = Publish(Destination)) return {{}, Error};
        Rollback.dismiss();

        DataMoveResult Result{Destination};
        for (const auto& Name : Files) if (!QFile::remove(QDir(From).filePath(Name))) ++Result.remainingFiles_;
        return Result;
    }

    DataMoveResult RelocateUserData(const QString& Parent)
    {
        const auto Source = UserDataDirectory();
        if (Source == DefaultUserData() && !Source.isEmpty()) QDir().mkpath(Source);
        IndexClient Client(UserPipeName());
        const bool Running = Client.Request(Message::Ping, {}, 600).has_value();
        if (Running) {
            const auto Stats = Client.Request(Message::Stats, {}, 3000);
            if (!Stats || QJsonDocument::fromJson(*Stats).object()["data"].toString().compare(Source, Qt::CaseInsensitive))
                return {{}, ERROR_INVALID_DATA};
            if (!Client.Request(Message::Shutdown, {}, 5000)) return {{}, ERROR_BUSY};
        }
        auto Result = MoveIndexData(Source, Parent, [Source](const QString& Path) -> quint32 {
            if (UserDataDirectory().compare(Source, Qt::CaseInsensitive)) return ERROR_RETRY;
            return StoreUserDataDirectory(Path);
        });
        Result.restart_ = Running;
        return Result;
    }

    DataMoveResult RelocateServiceData(const QString& Parent, const QString& InstallRoot)
    {
        system::ServiceConfig Config;
        const auto Expected = L"\"" + (service::NativeInstallRoot(InstallRoot) / L"hc-indexd.exe").wstring() + L"\" service";
        if (!system::QueryServiceConfiguration(service::ServiceName, Config) || _wcsicmp(Config.binaryPath.c_str(), Expected.c_str()))
            return {{}, ERROR_SERVICE_NOT_IN_EXE};
        system::ServiceStatusInfo State;
        if (!system::QueryServiceStatusInfo(service::ServiceName, State)) return {{}, ERROR_SERVICE_NOT_ACTIVE};
        const bool Running = State.state == system::ServiceState::Running;
        if (!Running && State.state != system::ServiceState::Stopped) return {{}, ERROR_BUSY};
        const auto Source = service::PrivateDataDirectory();
        if (Source.isEmpty()) return {{}, ERROR_ACCESS_DENIED};
        if (Running) {
            const auto Stop = system::ControlServiceByName(service::ServiceName, system::ServiceControl::Stop, {}, 30000);
            if (Stop && Stop != ERROR_SERVICE_NOT_ACTIVE) return {{}, Stop};
        }
        auto Result = MoveIndexData(Source, Parent, [Source](const QString& Path) -> quint32 {
            if (service::ConfiguredDataDirectory().compare(Source, Qt::CaseInsensitive)) return ERROR_RETRY;
            if (!service::CheckPrivateDataDirectory(Path)) return ERROR_ACCESS_DENIED;
            return service::StoreDataDirectory(Path);
        }, service::CreatePrivateDataDirectory);
        if (Running) {
            const auto Start = system::ControlServiceByName(service::ServiceName, system::ServiceControl::Start, {}, 30000);
            if (Start != ERROR_SERVICE_ALREADY_RUNNING) Result.restartError_ = Start;
        }
        return Result;
    }
}
