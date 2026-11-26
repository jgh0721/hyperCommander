#include "stdafx.h"
#include "workerHost.hpp"
#include "controllerMemory.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QUuid>
#include <Windows.h>

namespace hc::compare
{
    QJsonObject RunWorker(const QString& Engine, const QJsonObject& Payload, const Budget& OriginalLimits, const WorkerPolicy& Policy,
        const WorkerProgress& Progress)
    {
        auto Limits = OriginalLimits;
        const auto unavailable = [&](const QString& Reason) { return QJsonObject{{"status", "Unavailable"}, {"reason", Reason}, {"engine", Engine}}; };
        if (Policy.timeoutMs_ <= 0 || Policy.timeoutMs_ > 30000 || Policy.requestBytes_ <= 0 || Policy.requestBytes_ > 64 * 1024 * 1024 ||
            Policy.responseBytes_ <= 0 || Policy.responseBytes_ > 64 * 1024 * 1024 || Policy.memoryBytes_ > 512 * 1024 * 1024 || !Policy.memoryBytes_) return unavailable("WorkerPolicy");
        try { if (!Limits.memoryCheck_) ConfigureMemoryBudget(Limits, 1024); }
        catch (const Failure& error) { return unavailable(error.code_ == "Timeout" ? "TimeLimit" : QString::fromStdString(error.code_)); }
        const auto deadline = std::min(Limits.deadline_, std::chrono::steady_clock::now() + std::chrono::milliseconds(Policy.timeoutMs_));
        const auto stopped = [&]() -> QString {
            if (Limits.canceled_ && Limits.canceled_->load()) return "Canceled";
            if (std::chrono::steady_clock::now() >= deadline) return "TimeLimit";
            try { if (Limits.memoryCheck_) Limits.memoryCheck_(); }
            catch (const Failure& error) { return QString::fromStdString(error.code_); }
            return {};
        };
        if (const auto reason = stopped(); !reason.isEmpty()) return unavailable(reason);
        const auto nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto digest = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(Payload).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
        const auto request = QJsonDocument(QJsonObject{{"schema", 1}, {"nonce", nonce}, {"engine", Engine}, {"digest", digest},
            {"request", Payload}, {"progress", bool(Progress)}}).toJson(QJsonDocument::Compact);
        if (request.size() > Policy.requestBytes_) return unavailable("WorkerInputLimit");
        // Two named mutex slots bound workers across GUI windows and CLI processes
        // in this logon session. Abandoned ownership is recoverable after a crash.
        struct Slots
        {
            HANDLE handles_[2]{}; int held_ = -1;
            ~Slots() { if (held_ >= 0) ReleaseMutex(handles_[held_]); for (auto handle : handles_) if (handle) CloseHandle(handle); }
        } workerSlots;
        const auto owner = QString::fromLatin1(QCryptographicHash::hash(QDir::homePath().toUtf8(), QCryptographicHash::Sha256).toHex());
        for (int i = 0; i < 2; ++i)
        {
            const auto name = QString("Local\\HyperCompare.Worker.%1.%2").arg(owner).arg(i);
            workerSlots.handles_[i] = CreateMutexW(nullptr, FALSE, reinterpret_cast<const wchar_t*>(name.utf16()));
            if (!workerSlots.handles_[i]) return unavailable("WorkerCapacity");
        }
        while (workerSlots.held_ < 0)
        {
            if (const auto reason = stopped(); !reason.isEmpty()) return unavailable(reason);
            const auto wait = WaitForMultipleObjects(2, workerSlots.handles_, FALSE, 20);
            if (wait < WAIT_OBJECT_0 + 2) workerSlots.held_ = int(wait - WAIT_OBJECT_0);
            else if (wait >= WAIT_ABANDONED_0 && wait < WAIT_ABANDONED_0 + 2) workerSlots.held_ = int(wait - WAIT_ABANDONED_0);
            else if (wait != WAIT_TIMEOUT) return unavailable("WorkerCapacity");
        }
        ControllerMemory::WorkerReservation memory;
        for (;;)
        {
            if (const auto reason = stopped(); !reason.isEmpty()) return unavailable(reason);
            try
            {
                // Reserve IPC growth and parent headroom as well as the child cap.
                memory = ProcessControllerMemory()->TryWorker(Policy.memoryBytes_, std::min<std::size_t>(Policy.memoryBytes_, 64 * 1024 * 1024),
                    32 * 1024 * 1024 + 2 * std::uint64_t(request.size()) + 2 * std::uint64_t(Policy.responseBytes_));
            }
            catch (const Failure& error) { return unavailable(QString::fromStdString(error.code_)); }
            if (memory.lease_) break;
            if (!ProcessControllerMemory()->Reserved()) return unavailable("WorkerMemoryCapacity");
            Sleep(20);
        }
        struct Job { HANDLE handle_ = CreateJobObjectW(nullptr, nullptr); ~Job() { if (handle_) CloseHandle(handle_); } } job;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        info.ProcessMemoryLimit = memory.bytes_; info.BasicLimitInformation.ActiveProcessLimit = 1;
        if (!job.handle_ || !SetInformationJobObject(job.handle_, JobObjectExtendedLimitInformation, &info, sizeof(info))) return unavailable("WorkerIsolation");
        QProcess process; process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* Args) { Args->flags |= CREATE_NO_WINDOW; });
        process.start(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe",
            {Engine == "image.qt" ? "-internal-image-worker" : "-internal-worker"});
        if (!process.waitForStarted(500)) return unavailable("WorkerStart");
        struct ProcessGuard { QProcess& process_; ~ProcessGuard() { if (process_.state() != QProcess::NotRunning) { process_.kill(); process_.waitForFinished(1000); } } } guard{process};
        const HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(process.processId()));
        const bool assigned = child && AssignProcessToJobObject(job.handle_, child); if (child) CloseHandle(child);
        if (!assigned) return unavailable("WorkerIsolation");
        if (const auto reason = stopped(); !reason.isEmpty()) return unavailable(reason);
        if (process.write(request) != request.size()) return unavailable("WorkerInput");
        process.closeWriteChannel(); QByteArray response; qsizetype stderrBytes = 0;
        const auto validEnvelope = [&](const QJsonObject& Frame) {
            return Frame["schema"].toInt() == 1 && Frame["nonce"] == nonce && Frame["engine"] == Engine && Frame["digest"] == digest;
        };
        qsizetype previewBytes = 0;
        for (;;)
        {
            if (const auto reason = stopped(); !reason.isEmpty()) return unavailable(reason);
            process.waitForFinished(20); response += process.readAllStandardOutput(); stderrBytes += process.readAllStandardError().size();
            if (Progress) {
                qsizetype begin = 0;
                for (qsizetype end; (end = response.indexOf('\n', begin)) >= 0; begin = end + 1) {
                    const auto size = end - begin;
                    previewBytes += size;
                    if (size > 512 * 1024 || previewBytes > 4 * 1024 * 1024) return unavailable("WorkerOutputLimit");
                    const auto frame = QJsonDocument::fromJson(response.sliced(begin, size)).object();
                    if (!validEnvelope(frame) || !frame["preview"].isObject()) return unavailable("WorkerProtocol");
                    Progress(frame["preview"].toObject());
                }
                if (begin) response.remove(0, begin);
            }
            if (response.size() > Policy.responseBytes_ || stderrBytes > 1024 * 1024) return unavailable("WorkerOutputLimit");
            if (process.state() == QProcess::NotRunning) break;
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return unavailable("WorkerFailure");
        QJsonParseError error; auto result = QJsonDocument::fromJson(response, &error).object();
        if (error.error != QJsonParseError::NoError || !validEnvelope(result) ||
            !QStringList{"Complete", "Partial", "Unavailable"}.contains(result["status"].toString())) return unavailable("WorkerProtocol");
        result.remove("nonce"); result["workerMemoryLimitBytes"] = double(memory.bytes_); return result;
    }
}
