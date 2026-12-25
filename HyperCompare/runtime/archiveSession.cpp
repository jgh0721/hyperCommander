#include "stdafx.h"
#include "nativeArchive.hpp"
#include "compareStorage.hpp"
#include "engineRegistry.hpp"
#include "workerHost.hpp"
#include "saveRecovery.hpp"
#include "directoryPlan.hpp"
#include "requestFile.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QFile>
#include <QRegularExpression>

namespace hc::compare
{
    namespace
    {
        template<class T> T require(storage::Result<T> Value) { if (!Value.HasValue()) throw Failure(Value.Failure().code_); return std::move(Value.Value()); }
        bool archiveFormat(const QString& Format) { return QStringList{"zip", "7z", "rar"}.contains(Format); }
    }
    QJsonObject RunArchiveWorker(const QVector<Snapshot>& Inputs, const QJsonArray& Passwords, const std::array<QJsonArray, 2>& Members,
        const Budget& Limits, const QJsonObject& Operation, const WorkerProgress& Progress,
        const QTemporaryDir* SnapshotDirectory)
    {
        std::uint64_t inputBytes = 0; for (const auto& input : Inputs) inputBytes += std::uint64_t(input.raw_.size());
        auto preparation = Limits.memoryReserve_ ? Limits.memoryReserve_(inputBytes * 6 + 8 * 1024 * 1024) : std::shared_ptr<void>{};
        QJsonArray resources;
        for (int Side = 0; Side < Inputs.size(); ++Side) {
            const auto& Source = Inputs[Side];
            if (SnapshotDirectory) {
                resources.append(QJsonObject{{"snapshot", SnapshotDirectory->filePath(QString::number(Side))},
                    {"sha256", QString::fromLatin1(Source.streamedHash_.toHex())}});
            } else {
                if (Source.raw_.size() > archiveEditLimit) throw Failure("ArchiveInputLimit");
                resources.append(QString::fromLatin1(Source.raw_.toBase64()));
            }
        }
        auto payload = Operation; payload["resources"] = resources; payload["passwords"] = Passwords; payload["members"] = QJsonArray{Members[0], Members[1]};
        preparation.reset();
        WorkerPolicy policy; policy.timeoutMs_ = 30000; policy.memoryBytes_ = 512 * 1024 * 1024; policy.requestBytes_ = policy.responseBytes_ = 48 * 1024 * 1024;
        auto result = RunWorker("container.7zip", payload, Limits, policy, Progress); result.remove("digest");
        if (result["status"] != "Complete") throw Failure(result["reason"].toString("ArchiveWorkerFailed").toStdString());
        if (Operation.isEmpty() || Operation["operation"] == "compare") {
            if (result["payloadSchema"] != "archive.entries.v1" || result["documents"].toArray().size() != Inputs.size() || result["entries"].toArray().size() > 20000) throw Failure("ArchiveWorkerProtocol");
        }
        return result;
    }
    QJsonObject ArchiveOperation(const Request& Input, ArchiveSession& Session, const QJsonObject& Operation, const Budget& Limits)
    {
        QVector<Snapshot> inputs = Session.originals_; for (int side = 0; side < inputs.size(); ++side) inputs[side].raw_ = Session.working_[side];
        QMap<QString, int> prompts;
        for (int attempt = 0;; ++attempt) {
            WorkerProgress progress;
            bool reset = true;
            if (Input.preview_ && (Operation.isEmpty() || Operation["operation"] == "compare"))
                progress = [&](const QJsonObject& Frame) {
                    auto update = Frame; update["reset"] = std::exchange(reset, false);
                    Input.preview_->ApplyWorkerFrame(update);
                };
            try { return RunArchiveWorker(inputs, Session.passwords_, Session.members_, Limits, Operation, progress, Session.snapshotDirectory_.get()); }
            catch (const Failure& error) {
                const auto match = QRegularExpression("^ArchivePasswordRequired:([01]):([0-4])$").match(QString::fromStdString(error.code_));
                if (!match.hasMatch() || !Input.archivePasswordPrompt_ || attempt >= 30 || ++prompts[match.captured(0)] > 3) throw;
                const auto side = match.captured(1).toInt(), depth = match.captured(2).toInt(); const auto password = Input.archivePasswordPrompt_(side, depth, Limits);
                Limits.Check(); if (password.isNull()) throw Failure("Canceled");
                while (Session.passwords_.size() <= side) Session.passwords_.append(QJsonArray{}); auto passwords = Session.passwords_[side].toArray(); while (passwords.size() <= depth) passwords.append(QJsonValue{}); passwords[depth] = password; Session.passwords_[side] = passwords;
            }
        }
    }
    bool TryArchiveComparison(const Request& Input, Result& Value, const Budget& Limits, bool Save, const QString& Format)
    {
        if (!archiveFormat(Format)) return false;
        if (!Input.base_.isEmpty() || !Input.file3_.isEmpty()) throw Failure("ArchiveThreeUnsupported");
        if (!archiveFormat(InspectResourceFormat(Input.file2_, Limits))) throw Failure("MixedInputFormats");
        auto session = std::make_shared<ArchiveSession>(); session->members_ = Input.archiveMembers_;
        auto Large = [&](const QString &Path) { return RemotePath(Path) ? CompareInspect(Path, Limits).value_or(storage::EntrySnapshot{}).size_ > archiveEditLimit : QFileInfo(Path).size() > archiveEditLimit; };
        if (Large(Input.file1_) || Large(Input.file2_)) {
            if (Input.mode_ == "merge") throw Failure("ArchiveMergeSizeLimit");
            session->snapshotDirectory_ = std::make_shared<QTemporaryDir>();
            if (!session->snapshotDirectory_->isValid()) throw Failure("ArchiveTemporaryWriteFailed");
        }
        for (int side = 0; side < 2; ++side) {
            const auto& Path = side ? Input.file2_ : Input.file1_;
            if (session->snapshotDirectory_) {
                QFile Output(session->snapshotDirectory_->filePath(QString::number(side)));
                if (!Output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw Failure("ArchiveTemporaryWriteFailed");
                session->originals_.append(StreamFileSnapshot(Path, archiveCompareLimit, Output, Limits));
                if (!Output.flush()) throw Failure("ArchiveTemporaryWriteFailed");
            } else {
                session->originals_.append(ReadFileSnapshot(Path, archiveEditLimit, Limits));
                session->working_[side] = session->originals_.last().raw_;
            }
            QJsonArray passwords;
            if (!Input.archivePasswordFiles_[side].isEmpty()) {
                QFile file(Input.archivePasswordFiles_[side]); if (!file.open(QIODevice::ReadOnly) || file.size() > 16384) throw Failure("ArchivePasswordFileInvalid"); auto bytes = file.readAll(); if (!bytes.isValidUtf8() || bytes.contains('\0')) throw Failure("ArchivePasswordFileInvalid");
                if (bytes.startsWith("[")) { const auto document = QJsonDocument::fromJson(bytes); if (!document.isArray() || document.array().size() > 5) throw Failure("ArchivePasswordFileInvalid"); passwords = document.array(); for (const auto& value : passwords) if (!value.isString() || value.toString().size() > 4096) throw Failure("ArchivePasswordFileInvalid"); }
                else { if (bytes.endsWith('\n')) bytes.chop(1); if (bytes.endsWith('\r')) bytes.chop(1); if (bytes.size() > 4096) throw Failure("ArchivePasswordFileInvalid"); passwords.append(QString::fromUtf8(bytes)); }
                bytes.fill('\0');
            }
            session->passwords_.append(passwords);
        }
        session->comparison_ = ArchiveOperation(Input, *session, {}, Limits);
        Value.inputs_ = session->originals_; Value.extension_ = session->comparison_; Value.archive_ = session; Value.operation_ = "compare-archive";
        Value.exitCode_ = Value.extension_["rawEqual"].toBool() ? 0 : 1; Value.outcome_ = Value.extension_["contentsEqual"].toBool() ? (Value.extension_["rawEqual"].toBool() ? "Equal" : "Equivalent") : "Different";
        if (Input.mode_ == "merge") {
            int side = Input.takeAll_ == "left" ? 0 : 1;
            if (!Input.decisions_.isEmpty()) {
                const auto snapshot = Value.decisionsSnapshot_ ? *Value.decisionsSnapshot_ : ReadFileSnapshot(Input.decisions_, 1024 * 1024, Limits); if (snapshot.raw_.size() > 1024 * 1024) throw Failure("ArchiveMergePlanInvalid"); const auto plan = QJsonDocument::fromJson(snapshot.raw_).object(); const auto hashes = plan["inputSha256"].toArray(); side = plan["target"].toInt(-1);
                if (plan["kind"] != "HyperCompareArchiveMerge" || plan["schemaVersion"] != 1 || hashes.size() != 2 || side < 0 || side > 1) throw Failure("ArchiveMergePlanInvalid");
                for (int input = 0; input < 2; ++input) if (hashes[input].toString().toLatin1() != hc::crypto::Sha256::Hash(session->working_[input]).toHex()) throw Failure("ArchiveMergePlanInputChanged");
                const auto rewritten = ArchiveOperation(Input, *session, {{"operation", "rewrite"}, {"target", side}, {"changes", plan["changes"]}}, Limits);
                auto decoded = QByteArray::fromBase64Encoding(rewritten["bytes"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors); if (!decoded || decoded.decoded.size() > 16 * 1024 * 1024 || hc::crypto::Sha256::Hash(decoded.decoded).toHex() != rewritten["sha256"].toString().toLatin1()) throw Failure("ArchiveWorkerProtocol");
                session->working_[side] = std::move(decoded.decoded); session->members_[side] = rewritten["members"].toArray(); session->comparison_ = ArchiveOperation(Input, *session, {}, Limits); Value.extension_ = session->comparison_;
            } else if (Input.takeAll_.isEmpty() || !QStringList{"left", "right"}.contains(Input.takeAll_)) { if (!Input.headless_) return true; throw Failure("ArchiveMergeChoicesRequired"); }
            auto expected = session->originals_[side]; expected.path_ = Input.output_;
            if (expected.path_.isEmpty()) throw Failure("ArchiveOutputRequired");
            if (RemotePath(expected.path_) ? CompareInspect(expected.path_, Limits).has_value() : QFileInfo::exists(expected.path_)) { if (!Input.overwrite_) throw Failure("OverwriteRequired"); expected = ReadFileSnapshot(expected.path_, 16 * 1024 * 1024, Limits); } else { expected.exists_ = false; expected.entry_ = {}; }
            Value.operation_ = "merge-archive"; Value.output_ = session->working_[side]; Value.exitCode_ = 0; Value.outcome_ = "Planned";
            if (Save && Input.headless_ && !Input.dryRun_) {
                for (const auto& source : session->originals_) { const auto current = ReadFileSnapshot(source.path_, 16 * 1024 * 1024, Limits); if (current.entry_.id_.revision_ != source.entry_.id_.revision_ || current.raw_ != source.raw_) throw Failure("ArchiveInputChanged"); }
                auto protectedInput = Input; protectedInput.protectedInputs_.append({Input.file1_, Input.file2_});
                if (!Input.decisions_.isEmpty()) { protectedInput.protectedInputs_.append(Input.decisions_); const auto current = ReadFileSnapshot(Input.decisions_, 1024 * 1024, Limits); if (Value.decisionsSnapshot_ && (current.entry_.id_.revision_ != Value.decisionsSnapshot_->entry_.id_.revision_ || current.raw_ != Value.decisionsSnapshot_->raw_)) throw Failure("ArchiveMergePlanChanged"); }
                SaveArchiveSnapshot(protectedInput, expected, Value.output_, Limits); Value.commit_ = "Committed"; Value.outcome_ = "Saved";
            }
            if (!Input.headless_) { session->working_[1] = Value.output_; if (side == 0) { session->working_[0] = session->originals_[0].raw_; session->members_[1] = session->members_[0]; session->passwords_[1] = session->passwords_[0]; } session->comparison_ = ArchiveOperation(Input, *session, {}, Limits); Value.extension_ = session->comparison_; }
        }
        return true;
    }
    Snapshot SaveArchiveSnapshot(const Request& Input, const Snapshot& Expected, const QByteArray& Bytes, const Budget& Limits)
    {
        const auto suffix = QFileInfo(Expected.path_).suffix().toLower(); const auto contentFormat = DetectResourceFormat({}, Bytes.left(4096));
        if (archiveFormat(contentFormat) && archiveFormat(suffix) && contentFormat != suffix) throw Failure("ArchiveOutputFormatMismatch");
        Limits.Check(); const auto path = CheckedDirectoryPath(Expected.path_); auto protectedInput = Input; for (const auto& password : Input.archivePasswordFiles_) if (!password.isEmpty()) protectedInput.protectedInputs_.append(password); CheckProtectedInputs(protectedInput, {path}, Limits);
        const auto at = CompareLocation(path);
        const auto writer = CompareWriter(at, CompareBaseline(Expected)); storage::OperationContext context; context.deadline_ = Limits.deadline_; context.workerRead_ = true; context.denyConcurrentMutation_ = true;
        const auto current = require(writer->Inspect(at, context)); if (bool(current) != Expected.exists_ || (current && current->id_.revision_ != Expected.entry_.id_.revision_)) throw Failure("ArchiveChangedBeforeSave");
        SaveRecoveryJournal journal; context.writeCheckpoint_ = journal.Checkpoint(); std::unique_ptr<storage::IWriteSession> output; bool committed = false;
        try {
            output = require(writer->BeginWrite(at, {Expected.exists_, Expected.entry_.id_.revision_}, context));
            for (qsizetype offset = 0; offset < Bytes.size(); offset += 64 * 1024) { Limits.Check(); require(output->Append({reinterpret_cast<const std::byte*>(Bytes.constData() + offset), std::size_t(std::min<qsizetype>(64 * 1024, Bytes.size() - offset))}, context)); }
            Limits.Check(); const auto receipt = require(output->Commit(context)); committed = receipt.destinationCommitted_; if (!committed) throw Failure("NotCommitted");
            auto result = ReadFileSnapshot(path, 16 * 1024 * 1024, Limits); if (result.raw_ != Bytes) throw Failure("ArchiveSavedHashMismatch"); QJsonArray warnings, recovery; journal.Complete(receipt, warnings, recovery); return result;
        } catch (const std::exception& error) { if (output) output->Abort(); QJsonArray recovery; journal.Track(recovery); throw SaveRecoveryFailure(committed ? std::string("ArchiveCommittedVerificationFailed:") + error.what() : error.what(), recovery); }
    }
}
