#include "HyperCommanderUpdater/stdafx.h"
#include "updateCoordinator.hpp"

/// 모듈
#include "searchInstance.hpp"
#include "HyperCommanderUpdater/updateTransaction.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/openRequest.hpp"
#include "UniqueLibs/ui/childProcess.hpp"

/// 공통 라이브러리
#include "commonLibs/system/processInfo.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QScopeGuard>
#include <QUuid>
#include <tlhelp32.h>

namespace hc::search
{
    namespace
    {
        // 기존 도우미가 읽는 restart.json의 상한도 넘지 않아야 한다.
        constexpr int Limit = 32768;
        constexpr auto Folders = "hyperSearchDirectories";

        bool validFolder(const QString& Path)
        {
            return settings::AbsoluteFolder(Path);
        }

        QString directory(const InstanceScope& Scope, DWORD Pid)
        {
            QLocalSocket Socket;
            Socket.setReadBufferSize(Limit);
            Socket.connectToServer(Scope.UpdatePipe(Pid));
            ULONG Owner = 0;
            if (!Socket.waitForConnected(1000)
                || !GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(Socket.socketDescriptor()), &Owner)
                || Owner != Pid) return {};
            QDeadlineTimer Deadline(2000);
            while (!Socket.canReadLine()) {
                if (Deadline.hasExpired() || !Socket.waitForReadyRead(int(Deadline.remainingTime()))) return {};
            }
            const auto Reply = QJsonDocument::fromJson(Socket.readLine()).array();
            return Reply.size() == 1 ? Reply.first().toString() : QString{};
        }

        void write(const QString& File, const QJsonObject& Data)
        {
            const auto Bytes = QJsonDocument(Data).toJson(QJsonDocument::Compact);
            if (Bytes.size() > Limit) throw std::runtime_error("update-config-directory");
            update::DurableWrite(File.toStdWString(), Bytes.toStdString());
        }

        bool clear(const QString& File)
        {
            const auto Bytes = update::ReadBounded(File.toStdWString(), Limit);
            auto Data = QJsonDocument::fromJson(QByteArray::fromStdString(Bytes)).object();
            if (!Data.contains(Folders)) return false;
            Data.remove(Folders);
            write(File, Data);
            return true;
        }
    }

    UpdateCoordinator::UpdateCoordinator(Start Launch)
        : start_(Launch ? std::move(Launch) : ui::StartChildProcess)
    {}

    UpdateCoordinator::~UpdateCoordinator() { Restore(); }

    bool UpdateCoordinator::Stop(const QString& Root)
    {
        if (gate_) return false;
        const auto Scope = InstanceScope::Current(Root, Root);
        if (!Scope) return false;
        const auto Gate = CreateEventW(nullptr, TRUE, FALSE, (Scope->ShutdownEvent() + "-update").toStdWString().c_str());
        if (!Gate) return false;
        if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(Gate); return false; }
        gate_ = Gate;
        root_ = Root;

        // 루트와 SID·세션을 확인한 프로세스만 포함한다. 다른 사용자는 기존 제품 검사에서 차단한다.
        const auto Target = QDir(Root).filePath("HyperSearch.exe");
        const auto Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (Snapshot == INVALID_HANDLE_VALUE) return false;
        QList<HANDLE> Processes;
        const auto Close = qScopeGuard([&] {
            CloseHandle(Snapshot);
            for (const auto Process : Processes) CloseHandle(Process);
        });
        QStringList Found;
        PROCESSENTRY32W Entry{sizeof(Entry)};
        if (!Process32FirstW(Snapshot, &Entry)) return false;
        do {
            if (_wcsicmp(Entry.szExeFile, L"HyperSearch.exe")) continue;
            const auto Pid = Entry.th32ProcessID;
            DWORD Session = 0;
            if (!ProcessIdToSessionId(Pid, &Session) || Session != Scope->session_) continue;
            const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
            if (!Process) continue;
            const auto Image = QString::fromStdWString(system::ProcessImagePath(Process));
            if (QFileInfo(Image) != QFileInfo(Target) || system::ProcessUserSid(Process) != Scope->user_.toStdWString()) {
                CloseHandle(Process);
                continue;
            }
            Processes.append(Process);
            const auto Folder = directory(*Scope, Pid);
            if (!validFolder(Folder)) return false;
            Found.append(Folder);
        } while (Process32NextW(Snapshot, &Entry));
        if (GetLastError() != ERROR_NO_MORE_FILES) return false;
        if (Processes.isEmpty()) return true;
        // 모든 프로세스의 설정을 확보한 뒤에만 신호를 보낸다. ACK 대신 프로세스 핸들을 기다린다.
        if (!Scope->RequestRootShutdown()) return false;
        stopped_ = Found;
        QDeadlineTimer Deadline(10000);
        for (const auto Process : Processes) {
            if (WaitForSingleObject(Process, DWORD(Deadline.remainingTime())) == WAIT_OBJECT_0) continue;
            // 응답하지 않은 창이 이벤트를 잡고 있어도 복구한 다른 설정이 즉시 종료되지 않게 한다.
            const auto Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Scope->ShutdownEvent().toStdWString().c_str());
            if (Event) { ResetEvent(Event); CloseHandle(Event); }
            return false;
        }
        return !update::ImageRunning(Target.toStdWString(), false);
    }

    void UpdateCoordinator::WriteRestart(const QString& Transaction, const QString& Config, bool Background)
    {
        QJsonObject Data{{"configDirectory", Config}, {"background", Background}};
        if (!stopped_.isEmpty()) Data.insert(Folders, QJsonArray::fromStringList(stopped_));
        const auto File = QDir(Transaction).filePath("restart.json");
        write(File, Data);
        if (!stopped_.isEmpty()) restart_ = File;
    }

    void UpdateCoordinator::release()
    {
        if (gate_) CloseHandle(std::exchange(gate_, nullptr));
    }

    void UpdateCoordinator::launch(const QString& Root, const QStringList& Directories) const
    {
        const auto Program = QDir(Root).filePath("HyperSearch.exe");
        for (const auto& Folder : Directories) {
            if (!start_(Program, {"--background", "--config-dir", Folder}, Root))
                qWarning() << "HyperSearch restart failed";
        }
    }

    void UpdateCoordinator::Restore()
    {
        if (!restart_.isEmpty()) {
            try { clear(restart_); }
            catch (const std::exception& Error) { qWarning() << "HyperSearch restart cleanup:" << Error.what(); }
            restart_.clear();
        }
        release();
        launch(root_, std::exchange(stopped_, {}));
    }

    void UpdateCoordinator::HandOff()
    {
        // 도우미는 기존 HC가 끝난 뒤에만 파일을 교체한다.
        restart_.clear();
        stopped_.clear();
    }

    void UpdateCoordinator::Consume(const QString& Root, const QString& TransactionId, const QString& Config)
    {
        const QUuid Id(TransactionId);
        if (Id.isNull() || Id.toString(QUuid::WithoutBraces) != TransactionId) return;
        const auto File = QDir(Root).filePath(".update/" + TransactionId + "/restart.json");
        // 두 HC가 같은 인계를 동시에 읽어도 한 프로세스만 표시를 지우고 복구한다.
        const auto Claim = CreateEventW(nullptr, TRUE, FALSE, ("Local\\HyperSearch-Restart-" + TransactionId).toStdWString().c_str());
        if (!Claim) return;
        const auto Taken = GetLastError() == ERROR_ALREADY_EXISTS;
        const auto Close = qScopeGuard([&] { CloseHandle(Claim); });
        if (Taken) return;
        try {
            const update::Path Path(File.toStdWString());
            if (!update::SearchRestartPending(Path.parent_path())) return;
            const auto Data = update::ParseJson(update::ReadBounded(Path, Limit));
            if (!Data.object_.contains(Folders) || QDir(QString::fromStdString(
                Data.At("configDirectory", update::Json::Kind::String).text_)) != QDir(Config)) return;
            QStringList Directories;
            for (const auto& Value : Data.At(Folders, update::Json::Kind::Array).array_) {
                if (Value.kind_ != update::Json::Kind::String) return;
                const auto Folder = QString::fromStdString(Value.text_);
                if (!validFolder(Folder)) return;
                if (!Directories.contains(Folder, Qt::CaseInsensitive)) Directories.append(Folder);
            }
            // 단일 인스턴스 설정이 꺼져도 다음 정상 시작에서는 다시 소비할 수 없다.
            if (clear(File)) launch(Root, Directories);
        } catch (const std::exception& Error) { qWarning() << "HyperSearch restart:" << Error.what(); }
    }
}
