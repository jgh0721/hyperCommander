#include "stdafx.h"
#include "session.hpp"
#include "compareStorage.hpp"
#include "largeText.hpp"
#include "nativeArchive.hpp"
#include "controllerMemory.hpp"
#include "saveRecovery.hpp"
#include "requestFile.hpp"
#include "directory.hpp"
#include "directoryPlan.hpp"
#include "directoryApply.hpp"
#include "decisionPlan.hpp"
#include "mergeWork.hpp"
#include "semantic.hpp"
#include "engineRegistry.hpp"
#include "extensionEngine.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QFile>
#include <QBuffer>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace hc::compare
{
    void ComparisonPreviewChannel::SetText(int Side, QByteArrayView Utf8)
    {
        constexpr qsizetype PreviewBytes = 128 * 1024;
        const std::lock_guard lock(mutex_);
        auto end = std::min(Utf8.size(), PreviewBytes);
        while (end && end < Utf8.size() && (uchar(Utf8[end]) & 0xc0) == 0x80) --end;
        value_.text_[Side] = Utf8.first(end).toByteArray();
        changed_ = true;
    }
    void ComparisonPreviewChannel::SetLines(std::size_t Left, std::size_t Right, std::span<const Edit> Edits)
    {
        const std::lock_guard lock(mutex_);
        value_.compared_ = {Left, Right};
        value_.changes_.clear();
        for (const auto& edit : Edits.first(std::min<std::size_t>(256, Edits.size())))
            value_.changes_.push_back({edit.begin_, edit.end_, edit.otherBegin_, edit.otherEnd_});
        value_.different_ = Edits.size();
        changed_ = true;
    }
    void ComparisonPreviewChannel::ApplyWorkerFrame(const QJsonObject& Frame)
    {
        const std::lock_guard lock(mutex_);
        using Kind = ComparisonPreview::Kind;
        const auto kind = Frame["kind"].toString();
        const auto side = Frame["side"].toInt(-1);
        if (kind == "image") {
            value_.kind_ = Kind::Image;
            if (side >= 0 && side < 2) value_.images_[side] = Frame["image"].toObject();
            else {
                value_.compared_[0] = std::size_t(std::clamp(Frame["rows"].toInt(), 0, 8192));
                value_.different_ = std::uint64_t(std::clamp(Frame["different"].toInt(), 0, 8 * 1024 * 1024));
            }
        } else if (kind == "archive") {
            value_.kind_ = Kind::Archive;
            if (Frame["reset"].toBool()) { value_.entries_ = {}; ++value_.generation_; }
            for (const auto& entry : Frame["entries"].toArray()) {
                if (value_.entries_.size() >= 4096) break;
                value_.entries_.append(entry);
            }
            value_.compared_[0] = std::size_t(std::clamp(Frame["compared"].toInt(), 0, 20000));
        } else if (kind == "document") {
            value_.kind_ = Kind::Document;
            if (side >= 0 && side < 2) value_.text_[side] = Frame["text"].toString().left(32768).toUtf8();
            else {
                value_.compared_ = {std::size_t(std::clamp(Frame["left"].toInt(), 0, 50000)),
                    std::size_t(std::clamp(Frame["right"].toInt(), 0, 50000))};
                value_.different_ = std::uint64_t(std::clamp(Frame["different"].toInt(), 0, 100000));
                value_.changes_.clear();
                for (const auto& item : Frame["changes"].toArray()) {
                    if (value_.changes_.size() == 256) break;
                    const auto edit = item.toObject();
                    const auto line = [&](const char* Key) { return std::size_t(std::clamp(edit[Key].toInt(), 0, 50000)); };
                    value_.changes_.push_back({line("begin"), line("end"), line("otherBegin"), line("otherEnd")});
                }
            }
        } else return;
        changed_ = true;
    }
    std::optional<ComparisonPreview> ComparisonPreviewChannel::Take()
    {
        const std::lock_guard lock(mutex_);
        if (!std::exchange(changed_, false)) return std::nullopt;
        return value_;
    }
    Budget WithTextPreview(Budget Limits, const std::shared_ptr<ComparisonPreviewChannel>& Preview)
    {
        if (Preview) Limits.diffProgress_ = [Preview](std::size_t Left, std::size_t Right, std::span<const Edit> Edits) {
            Preview->SetLines(Left, Right, Edits);
        };
        return Limits;
    }
    namespace
    {
        constexpr qsizetype textLimit = 16 * 1024 * 1024;
        std::shared_ptr<PairComparison> pairView(int First, int Second, const QVector<Snapshot>& Inputs,
            const std::vector<Edit>& Changes, const Budget& Limits)
        {
            auto result = std::make_shared<PairComparison>(); result->inputs_ = {First, Second};
            result->changes_.reserve(Changes.size());
            for (const auto& change : Changes)
                result->changes_.push_back({change.begin_, change.end_, change.otherBegin_, change.otherEnd_});
            const auto& a = Inputs[First].utf8_; const auto& b = Inputs[Second].utf8_;
            result->alignment_ = std::make_shared<AlignmentMap>(AlignmentMap::Build(
                CountLines({a.constData(), std::size_t(a.size())}, Limits),
                CountLines({b.constData(), std::size_t(b.size())}, Limits), Changes, Limits));
            return result;
        }
        storage::Locator locator(const QString& Path)
        { return CompareLocation(Path); }
        std::shared_ptr<storage::IStorageProvider> reader(const QString& Path)
        { return CompareReader(locator(Path)); }
        template<class T> T require(storage::Result<T> Value)
        {
            if (!Value.HasValue()) throw Failure(Value.Failure().code_);
            return std::move(Value.Value());
        }
        QString identity(const storage::EntrySnapshot& Entry)
        {
            if (!Entry.id_.revision_) return {};
            const auto token = QString::fromStdString(Entry.id_.revision_->token_);
            const auto at = token.indexOf(":identity:");
            return at < 0 ? QString{} : token.mid(at);
        }
        storage::OperationContext context(const Budget& Limits)
        {
            storage::OperationContext result; result.deadline_ = Limits.deadline_;
            result.workerRead_ = true; result.denyConcurrentMutation_ = true;
            result.incrementalEnumeration_ = true; result.maxEnumerationEntries_ = 100000;
            return result;
        }
        std::optional<storage::EntrySnapshot> resolveInput(const QString& Path, bool AllowMissing, const Budget& Limits)
        {
            const auto provider = reader(Path);
            if (!AllowMissing) return require(provider->Resolve(locator(Path), context(Limits)).get());
            return require(CompareWriter(locator(Path))->Inspect(locator(Path), context(Limits)));
        }
        Snapshot readSnapshot(const QString& Path, qsizetype MaxBytes, const Budget& Limits, bool AllowMissing = false, QIODevice* Output = nullptr)
        {
            Limits.Check(); const auto provider = reader(Path); auto ctx = context(Limits);
            Snapshot result; result.path_ = Path;
            // A resource ID belongs to the reader that resolved it, including a previously pending side.
            auto Entry = provider->Resolve(locator(Path), ctx).get();
            if (AllowMissing && !Entry.HasValue() && Entry.Failure().category_ == storage::ErrorCategory::NotFound) {
                result.exists_ = false;
                return result;
            }
            result.entry_ = require(std::move(Entry));
            ObserveRemote(result);
            if (result.entry_.directory_) throw Failure("ExpectedFile");
            if (result.entry_.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) throw Failure("ReparseInputUnsupported");
            if (result.entry_.size_ > std::uint64_t(MaxBytes)) throw Failure("InputSizeLimit");
            const auto reservation = ProcessControllerMemory()->ReserveController(Output ? 2 * 1024 * 1024 : result.entry_.size_ * 2 + 1024 * 1024);
            const auto stream = require(provider->OpenRead(result.entry_.id_, ctx).get());
            std::optional<hc::crypto::Sha256> Hash;
            if (Output) Hash.emplace();
            quint64 Received = 0;
            for (;;)
            {
                Limits.Check(); const auto chunk = require(stream->Read(1024 * 1024, ctx).get());
                if (chunk.bytes_.size() > result.entry_.size_ - Received) throw Failure("ChangedDuringRead");
                const QByteArrayView Bytes(reinterpret_cast<const char*>(chunk.bytes_.data()), qsizetype(chunk.bytes_.size()));
                if (Output) {
                    if (Output->write(Bytes.data(), Bytes.size()) != Bytes.size()) throw Failure("ArchiveTemporaryWriteFailed");
                    Hash->AddData(Bytes);
                } else result.raw_.append(Bytes.data(), Bytes.size());
                Received += chunk.bytes_.size();
                if (chunk.eof_) break;
                if (chunk.bytes_.empty()) throw Failure("ReadMadeNoProgress");
            }
            const auto after = require(provider->Stat(result.entry_.id_, ctx).get());
            if (Received != result.entry_.size_ || after.id_.revision_ != result.entry_.id_.revision_) throw Failure("ChangedDuringRead");
            if (Hash) result.streamedHash_ = Hash->Result();
            return result;
        }
        Snapshot load(const QString& Path, const QString& Encoding, const Budget& Limits, bool AllowMissing = false)
        {
            auto result = readSnapshot(Path, textLimit, Limits, AllowMissing);
            const auto reservation = ProcessControllerMemory()->ReserveController(std::uint64_t(result.raw_.size()) * 6 + 4 * 1024 * 1024);
            const auto bomEncoding = result.raw_.startsWith("\xef\xbb\xbf") ? QString("UTF-8") : result.raw_.startsWith("\xff\xfe") ? QString("UTF-16LE") : result.raw_.startsWith("\xfe\xff") ? QString("UTF-16BE") : QString{};
            if (!Encoding.isEmpty() && !bomEncoding.isEmpty() && Encoding != bomEncoding) throw Failure("EncodingBomMismatch");
            const auto decoded = require(document::DecodeDocumentText(result.raw_, Encoding));
            result.encoding_ = decoded.encoding_; result.bom_ = decoded.bom_; result.utf8_ = decoded.text_.toUtf8();
            if (result.utf8_.contains('\0')) throw Failure("BinaryInputUnsupported");
            if (result.utf8_.size() > textLimit) throw Failure("DecodedSizeLimit");
            CountLines({result.utf8_.constData(), std::size_t(result.utf8_.size())}, Limits, 300000, 256 * 1024);
            return result;
        }
        std::string_view view(const QByteArray& Text) { return {Text.constData(), std::size_t(Text.size())}; }
        void checkArtifactPaths(const Request& Input, const Budget& Limits)
        {
            if (Input.planOut_.isEmpty() && Input.decisions_.isEmpty()) return;
            struct Path { QString path_, identity_; bool write_; };
            QVector<Path> paths;
            for (const auto& entry : {std::pair{Input.file1_, false}, {Input.file2_, false}, {Input.file3_, false}, {Input.base_, false},
                {Input.decisions_, false}, {Input.output_, true}, {Input.planOut_, true}, {Input.report_ == "-" ? QString{} : Input.report_, true}})
            {
                if (entry.first.isEmpty()) continue; Limits.Check(); const QFileInfo info(entry.first);
                const auto canonical = RemotePath(entry.first) ? ComparePath(entry.first) : info.canonicalFilePath();
                Path path{canonical.isEmpty() ? info.absoluteFilePath() : canonical, {}, entry.second};
                if (!RemotePath(entry.first) && info.exists()) path.identity_ = identity(require(reader(entry.first)->Resolve(locator(entry.first), context(Limits)).get()));
                for (const auto& previous : paths)
                    if ((previous.write_ || path.write_) && (CompareKey(previous.path_) == CompareKey(path.path_) ||
                        (!path.identity_.isEmpty() && path.identity_ == previous.identity_))) throw Failure("ArtifactPathAlias");
                paths.push_back(std::move(path));
            }
        }
        void writePlan(const Request& Input, Result& Value, const Budget& Limits)
        {
            CheckProtectedInputs(Input, {Input.planOut_}, Limits);
            auto data = QJsonDocument(MakeDecisionPlan(Input, Value, Limits)).toJson(); data.replace("\n", "\r\n");
            if (data.size() > decisionPlanBytes) throw Failure("DecisionPlanSizeLimit");
            const auto writer = CompareWriter(locator(Input.planOut_));
            if (require(writer->Inspect(locator(Input.planOut_), context(Limits)))) throw Failure("PlanAlreadyExists");
            // Plan export never inherits -overwrite, which authorizes RESULT only.
            SaveRecoveryJournal journal; auto ctx = context(Limits); ctx.writeCheckpoint_ = journal.Checkpoint();
            const auto saved = SaveCompareBytes(*writer, locator(Input.planOut_), {},
                {reinterpret_cast<const std::byte*>(data.constData()), std::size_t(data.size())}, ctx);
            journal.Track(Value.recovery_); const auto receipt = require(saved);
            if (!receipt.destinationCommitted_) throw Failure("PlanNotCommitted");
            Value.planWritten_ = Input.planOut_;
            journal.Complete(receipt, Value.warnings_, Value.recovery_);
        }
        void inspectOutput(const Request& Request, Result& Result, const Budget& Limits)
        {
            const auto writer = CompareWriter(locator(Request.output_));
            const auto existing = require(writer->Inspect(locator(Request.output_), context(Limits)));
            if (existing)
            {
                if (!Request.overwrite_) throw Failure("OutputExists");
                if (existing->directory_) throw Failure("OutputIsDirectory");
                for (const auto& input : Result.inputs_)
                    if (CompareKey(Request.output_) == CompareKey(input.path_) ||
                        (!identity(*existing).isEmpty() && identity(*existing) == identity(input.entry_))) throw Failure("InPlaceNotSupported");
                if (Result.decisionsSnapshot_ && identity(*existing) == identity(Result.decisionsSnapshot_->entry_)) throw Failure("ArtifactPathAlias");
                Result.expected_ = {true, existing->id_.revision_};
            }
            Result.hasOutputExpectation_ = true;
        }

    }

    Snapshot ReadTextSnapshot(const QString& Path, const QString& Encoding, const Budget& Limits) { return load(Path, Encoding, Limits); }
    QByteArray Snapshot::RawHash() const { return streamedHash_.isEmpty() ? hc::crypto::Sha256::Hash(raw_) : streamedHash_; }
    Snapshot StreamFileSnapshot(const QString& Path, qsizetype MaxBytes, QIODevice& Output, const Budget& Limits)
    { return readSnapshot(Path, MaxBytes, Limits, false, &Output); }
    Snapshot ReadFileSnapshot(const QString& Path, qsizetype MaxBytes, const Budget& Limits) { return readSnapshot(Path, MaxBytes, Limits); }
    QJsonObject Capabilities()
    {
        return {{"schemaVersion", 1}, {"phase", "foundation"}, {"saveRecovery", "local-journal-identity-checked-backup-restore"}, {"saveRecoveryCli", "-mode recover -journal FILE.hcsave [-dryrun]"}, {"engineRegistry", EngineCatalog()}, {"textCompare2", true}, {"textCompare3", true},
            {"textMerge3", true}, {"textMerge2", "explicit-block-decisions-or-whole-side"}, {"directoryCompare2", true}, {"directoryCompare3", true}, {"directoryFilters", true}, {"directoryLevels", QJsonArray{"bytes", "metadata"}},
            {"textDecisionPlans", true}, {"decisionPlanSchema", 1}, {"maxDecisionPlanBytes", double(decisionPlanBytes)},
            {"maxDecisionBlocks", double(decisionBlockLimit)}, {"maxManualReplacementBytes", 1048576},
            {"guiBlockMerge", true}, {"guiResolutionUndo", true},
            {"largeTextSearch", QJsonObject{{"literal", true}, {"regex", "PCRE2-10.49"}, {"unicode", true}, {"multiline", true}, {"heapLimitKiB", 16384}, {"maxPatternBytes", 4096}}},
            {"largeTextSyntax", "disk-backed-prefix-context"}, {"largeTextAutoApply", "idle-navigation-save"},
            {"archiveNative", QJsonObject{{"engine", "7-Zip-26.03"}, {"readFormats", QJsonArray{"zip", "7z", "rar"}}, {"writeFormats", QJsonArray{"zip", "7z"}}, {"passwordInput", "file-or-gui; per-input/per-depth"}, {"maxDepth", 4}, {"entryIdentity", "ordinal"}, {"decisionKind", "HyperCompareArchiveMerge"}, {"transactionalSave", true}}},
            {"largeText", QJsonObject{{"compareTwo", true}, {"compareThree", true}, {"pagedEditAndMergeTwo", true}, {"baseMerge", true}, {"resultOutput", true}, {"maxInputBytes", double(largeTextMaximum)}, {"maxDecodedBytes", double(largeTextMaximum)}, {"maxPageBytes", double(largeTextPageMaximum)}, {"maxCombinedLines", 2000000}, {"undoRevisions", 32}, {"encodings", QJsonArray{"UTF-8", "UTF-16LE", "UTF-16BE", "CP949-explicit"}}}},
            {"guiRecomparePreservesResult", true}, {"guiRecomparePolicy", "retain-result-review-changed-inputs"},
            {"directoryLevels", QJsonArray{"bytes", "text", "metadata"}}, {"directoryTextMaxBytes", 16 * 1024 * 1024}, {"directoryMerge", "reviewed-plan"}, {"directoryApply", true}, {"directoryResume", true}, {"directoryPlans", true}, {"directoryPlanSchema", 4}, {"directoryFileCopyOptions", QJsonArray{"metadata", "acl", "streams"}}, {"directoryRename", true}, {"directoryTextMerge", "bounded-verified-text"}, {"sourceMovement", "c-cpp-syntactic"}, {"image", "viewer-codecs-readonly"}, {"office", "docx-main-body-readonly"}, {"archive", "zip-7z-rewrite-rar-readonly"},
            {"directoryIndependentThree", true}, {"directoryPairSelection", QJsonArray{"1:2", "1:3", "2:3"}}, {"directoryLinks", "compare-reparse-object-no-follow; exclude-before-write"}, {"largeTextSimultaneousView", "three-inputs-and-result"},
            {"gitAdapter", QJsonObject{{"schemaVersion", 1}, {"config", "-git-tool config"}, {"diff", "files-and-explicit-dev-null"},
                {"merge", "regular-same-mode-index-stages-123-or-23"}, {"writesConfig", false}, {"writesIndex", false}}},
            {"requestFiles", true}, {"requestSchema", 1}, {"maxRequestBytes", 1048576}, {"roleEncodings", true},
            {"batch", true}, {"maxBatchJobs", 1000}, {"maxConcurrentJobs", 2}, {"batchFormat", "ndjson"},
            {"controllerMemoryMiB", QJsonArray{256, 2048}}, {"controllerMemoryPolicy", "cooperative-private-commit-and-worker-reservations"},
            {"controllerMemoryScope", "process-active-requests-minimum"}, {"diffAlgorithm", "myers-bounded-trace-linear-fallback"},
            {"maxDecodedBytes", double(textLimit)}, {"maxLines", 300000}, {"maxLineBytes", 262144}};
    }
    Result Execute(const Request& Input, const std::shared_ptr<std::atomic_bool>& Canceled, bool Save)
    {
        Result result; result.requestId_ = Input.requestId_; Budget limits; limits.canceled_ = Canceled.get(); limits.progress_ = Input.progress_;
        std::array<std::shared_ptr<PairComparison>, 3> views;
        const bool UnlimitedDirectory = !Input.timeoutExplicit_ && Input.timeoutMs_ == 60000;
        const bool KnownDirectory = Input.mode_ == "directory" || Input.mode_ == "directory-merge";
        limits.deadline_ = ((KnownDirectory && UnlimitedDirectory) || (Input.directoryProgress_ && Input.timeoutMs_ == 0)) ? std::chrono::steady_clock::time_point::max() :
            std::chrono::steady_clock::now() + std::chrono::milliseconds(Input.timeoutMs_);
        try
        {
            ConfigureMemoryBudget(limits, Input.memoryMiB_);
            CheckProtectedInputs(Input, {Input.output_, Input.planOut_, Input.report_, Input.journal_}, limits);
            if (Input.mode_ == "recover")
            { auto request = Input; request.dryRun_ |= !Save; RecoverSavedFile(request, result, limits); return result; }
            if (Input.mode_ == "probe")
            {
                result.operation_ = "probe"; result.engineProbe_ = ProbeComparison(Input, limits);
                result.exitCode_ = result.engineProbe_["available"].toBool() ? 0 : 2;
                result.outcome_ = result.exitCode_ == 0 ? "Supported" : "Unsupported"; result.completion_ = "Complete"; return result;
            }
            if (Input.mode_ == "apply")
            { auto request = Input; request.dryRun_ |= !Save; ApplyDirectoryPlan(request, result, limits); return result; }
            if (Input.mode_ != "directory-merge" && (!Input.planOut_.isEmpty() || !Input.decisions_.isEmpty()))
            {
                if (!Input.headless_ || Input.mode_ != "merge" || !Input.takeAll_.isEmpty() ||
                    (!Input.planOut_.isEmpty() && !Input.decisions_.isEmpty())) throw Failure("InvalidDecisionOptions");
                checkArtifactPaths(Input, limits);
                if (!Input.decisions_.isEmpty()) result.decisionsSnapshot_ = readSnapshot(Input.decisions_, decisionPlanBytes, limits);
            }
            const bool allowMissing = Input.allowMissingInputs_[0] || Input.allowMissingInputs_[1];
            if (allowMissing && Input.mode_ != "compare") throw Failure("MissingInputsRequireCompare");
            const auto first = resolveInput(Input.file1_, Input.allowMissingInputs_[0], limits);
            const auto second = resolveInput(Input.file2_, Input.allowMissingInputs_[1], limits);
            if ((!first && !second) || (first && first->directory_) != (second && second->directory_)) throw Failure("MixedInputKinds");
            if (Input.mode_ == "directory" || Input.mode_ == "directory-merge" || (Input.mode_ == "auto" && first && first->directory_))
            {
                if (UnlimitedDirectory)
                    limits.deadline_ = std::chrono::steady_clock::time_point::max();
                CompareDirectory(Input, result, limits);
                if (Input.mode_ == "directory-merge" && Input.headless_)
                {
                    if (!Input.headless_ || Input.planOut_.isEmpty() || !Input.decisions_.isEmpty()) throw Failure("DirectoryPlanOptionsRequired");
                    result.completion_ = "Complete"; ExportDirectoryPlan(Input, result, limits);
                    result.operation_ = "directory-plan";
                }
            }
            else
            {
                if (!Input.directory_.include_.isEmpty() || !Input.directory_.exclude_.isEmpty() || Input.directory_.level_ != "bytes") throw Failure("DirectoryOptionsRequireDirectory");
                if (!allowMissing && TryExtensionComparison(Input, result, limits, Save)) { result.completion_ = "Complete"; return result; }
                const auto extraPath = Input.base_.isEmpty() ? Input.file3_ : Input.base_;
                const auto extra = extraPath.isEmpty() ? std::optional<storage::EntrySnapshot>{} : resolveInput(extraPath, false, limits);
                if ((first && first->size_ > std::uint64_t(textLimit)) || (second && second->size_ > std::uint64_t(textLimit)) || (extra && extra->size_ > std::uint64_t(textLimit)))
                {
                    if (result.decisionsSnapshot_ || !Input.planOut_.isEmpty()) throw Failure("LargeTextUseWorkCheckpoint");
                    result.largeText_ = OpenLargeTextSession(Input, limits); const auto& session = *result.largeText_->session_;
                    const bool merging = session.result_ >= 0;
                    result.operation_ = merging ? (Input.base_.isEmpty() ? "large-text-merge2" : "large-text-merge3") : session.documents_.size() == 3 ? "large-text-compare3" : "large-text-compare2"; result.completion_ = "Complete";
                    bool contentEqual = true, rawEqual = true;
                    for (const auto& pair : session.comparisons_) contentEqual &= pair.toObject()["changeCount"].toDouble() == 0;
                    if (merging) for (int i = 1; i < session.result_; ++i) contentEqual &= !session.documents_[i].contentHash_.isEmpty() && session.documents_[i].contentHash_ == session.documents_[0].contentHash_;
                    for (std::size_t i = 1; i < session.documents_.size() && int(i) != session.result_; ++i) rawEqual &= session.documents_[i].rawHash_ == session.documents_[0].rawHash_;
                    result.exitCode_ = (Input.textEquality_ == "bytes" ? rawEqual : contentEqual) ? 0 : 1; result.outcome_ = result.exitCode_ ? "Different" : rawEqual ? "Equal" : "Equivalent";
                    result.textComparison_ = {{"policy", Input.textEquality_}, {"contentEqual", contentEqual}, {"rawEqual", rawEqual}, {"encodingOnly", contentEqual && !rawEqual}, {"storage", "disk-backed-pieces"}, {"changeCount", double(result.largeText_->changes_.size())}};
                    result.warnings_.append("LargeTextPagedEditing");
                    result.comparisons_ = session.comparisons_; result.textComparison_["session"] = LargeTextSessionJson(*result.largeText_);
                    if (merging) {
                        result.exitCode_ = LargeTextUnresolved(*result.largeText_) ? 1 : 0; result.outcome_ = result.exitCode_ ? "Conflicted" : "Planned";
                        if (result.exitCode_ == 0 && Save && !Input.dryRun_) {
                            if (session.documents_[session.result_].original_.path_.isEmpty()) throw Failure("LargeTextOutputRequired");
                            ValidateLargeTextInputs(session, limits); auto protectedInput = Input;
                            for (int i = 0; i < session.result_; ++i) protectedInput.protectedInputs_.append(session.documents_[i].original_.path_);
                            const auto saved = SaveLargeText(protectedInput, session.documents_[session.result_], limits); result.warnings_ += saved.warnings_; result.recovery_ += saved.recovery_; result.commit_ = "Committed"; result.outcome_ = "Saved";
                        }
                    }
                    if (Input.includeContent_) result.warnings_.append("LargeTextReportContentOmitted");
                    return result;
                }
                result.operation_ = Input.mode_ == "merge" ? (Input.base_.isEmpty() ? "merge2" : "merge3") : "compare2";
                const auto loadSide = [&](int Side, const QString& Path, bool AllowMissing = false) {
                    result.inputs_.push_back(load(Path, InputEncoding(Input, Side), limits, AllowMissing));
                    if (Input.preview_) Input.preview_->SetText(Side, result.inputs_.back().utf8_);
                };
                loadSide(0, Input.file1_, Input.allowMissingInputs_[0]);
                loadSide(1, Input.file2_, Input.allowMissingInputs_[1]);
                if (!extraPath.isEmpty()) loadSide(2, extraPath);
                const auto left = view(result.inputs_[0].utf8_), right = view(result.inputs_[1].utf8_);
                result.edits_ = Diff(left, right, WithTextPreview(limits, Input.preview_));
                if (!Input.headless_) views[0] = pairView(0, 1, result.inputs_, result.edits_, limits);
                bool rawEqual = result.inputs_[0].raw_ == result.inputs_[1].raw_, contentEqual = left == right;
                if (result.inputs_.size() == 3)
                {
                    if (!Input.base_.isEmpty()) result.merged_ = Merge(view(result.inputs_[2].utf8_), left, right, limits);
                    else
                    {
                        for (const auto& pair : {std::pair{0, 1}, std::pair{1, 2}, std::pair{0, 2}})
                        {
                            if (pair.first == 0 && pair.second == 1)
                                result.comparisons_.append(QJsonObject{{"fromFile", 1}, {"toFile", 2}, {"changeCount", double(result.edits_.size())}});
                            else
                            {
                                const auto changes = Diff(view(result.inputs_[pair.first].utf8_), view(result.inputs_[pair.second].utf8_), limits);
                                result.comparisons_.append(QJsonObject{{"fromFile", pair.first + 1}, {"toFile", pair.second + 1}, {"changeCount", double(changes.size())}});
                                if (!Input.headless_) views[pair.first == 0 ? 1 : 2] = pairView(pair.first, pair.second, result.inputs_, changes, limits);
                            }
                        }
                    }
                    rawEqual &= result.inputs_[2].raw_ == result.inputs_[0].raw_;
                    contentEqual &= result.inputs_[2].utf8_ == result.inputs_[0].utf8_;
                    if (Input.mode_ != "merge") result.operation_ = Input.base_.isEmpty() ? "compare3" : "compareBase3";
                }
                QJsonArray formats;
                for (int a = 0; a < result.inputs_.size(); ++a) for (int b = a + 1; b < result.inputs_.size(); ++b)
                {
                    const auto& first = result.inputs_[a]; const auto& second = result.inputs_[b];
                    formats.append(QJsonObject{{"fromFile", a + 1}, {"toFile", b + 1}, {"contentEqual", first.utf8_ == second.utf8_},
                        {"rawEqual", first.raw_ == second.raw_}, {"encodingChanged", first.encoding_ != second.encoding_}, {"bomChanged", first.bom_ != second.bom_}});
                }
                result.textComparison_ = {{"policy", Input.textEquality_}, {"contentEqual", contentEqual}, {"rawEqual", rawEqual}, {"encodingOnly", contentEqual && !rawEqual}, {"pairs", formats}};
                const bool different = Input.textEquality_ == "bytes" ? !rawEqual || !contentEqual : !contentEqual;
                result.exitCode_ = different ? 1 : 0; result.outcome_ = different ? "Different" : rawEqual ? "Equal" : "Equivalent";
                if (Input.mode_ == "merge")
                {
                    inspectOutput(Input, result, limits);
                    if (Input.base_.isEmpty())
                    {
                        const auto seed = Input.takeAll_ == "right" ? Resolution::Right : Input.takeAll_ == "left" ? Resolution::Left : Resolution::Unresolved;
                        result.plan_ = std::make_shared<MergePlan>(TwoWayPlan(left, right, result.edits_, seed));
                        if (left != right && Input.takeAll_.isEmpty()) { result.exitCode_ = 1; result.outcome_ = "Conflicted"; result.error_ = "DecisionsRequired"; }
                        else { result.output_ = Input.takeAll_ == "right" ? result.inputs_[1].utf8_ : result.inputs_[0].utf8_; result.exitCode_ = 0; result.outcome_ = "Planned"; }
                    }
                    else
                    {
                        result.plan_ = std::make_shared<MergePlan>(ThreeWayPlan(view(result.inputs_[2].utf8_), left, right, result.merged_));
                        result.output_ = QByteArray::fromStdString(result.merged_.text_);
                        result.exitCode_ = result.merged_.conflicts_.empty() ? 0 : 1;
                        result.outcome_ = result.exitCode_ == 0 ? "Planned" : "Conflicted";
                    }
                    if (result.decisionsSnapshot_) ApplyDecisionPlan(Input, result, result.decisionsSnapshot_->raw_, limits);
                    if (!Input.planOut_.isEmpty()) writePlan(Input, result, limits);
                    if (result.exitCode_ == 0 && Save && !Input.dryRun_) { limits.Check(); SaveResult(Input, result, result.output_); }
                }
            }
            if (!Input.headless_ && result.inputs_.size() >= 2)
            {
                // Optional decoration follows all primary compare/merge work.
                // A small cooperative deadline falls back to line highlights.
                auto decoration = limits;
                decoration.deadline_ = std::min(limits.deadline_, std::chrono::steady_clock::now() + std::chrono::milliseconds(250));
                decoration.steps_ = std::min<std::uint64_t>(decoration.steps_, 4'000'000);
                for (std::size_t i = 0; i < views.size(); ++i)
                {
                    if (!views[i]) continue;
                    std::vector<Edit> ranges; ranges.reserve(views[i]->changes_.size());
                    for (const auto& change : views[i]->changes_)
                        ranges.push_back({change.begin_, change.end_, change.otherBegin_, change.otherEnd_, {}});
                    if (result.inputs_.size() == 2 && !result.plan_)
                    {
                        views[i]->alignment_ = std::make_shared<AlignmentMap>(views[i]->alignment_->WithSimilarLines(
                            view(result.inputs_[0].utf8_), view(result.inputs_[1].utf8_), decoration));
                        decoration.steps_ -= views[i]->alignment_->SimilarityWork();
                    }
                    views[i]->inline_ = BuildInlineDiff(view(result.inputs_[views[i]->inputs_[0]].utf8_),
                        view(result.inputs_[views[i]->inputs_[1]].utf8_), ranges, decoration, views[i]->alignment_.get());
                    decoration.steps_ -= views[i]->inline_.cells_;
                    // Optional worker-built geometry. A deadline fallback keeps the change raster usable.
                    try
                    {
                        auto SummaryLimits = limits;
                        SummaryLimits.deadline_ = std::min(limits.deadline_, std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
                        for (unsigned Side = 0; Side < 2; ++Side)
                            views[i]->overview_[Side] = BuildOverviewDocument(view(result.inputs_[views[i]->inputs_[Side]].utf8_), SummaryLimits);
                    }
                    catch (const Failure&) { }
                    result.pairViews_[i] = std::move(views[i]);
                }
            }
            AnalyzeSourceRelations(Input, result, limits);
            result.completion_ = "Complete";
        }
        catch (const SaveRecoveryFailure& error)
        { result.error_ = QString::fromStdString(error.code_); result.recovery_ += error.recovery_; result.exitCode_ = 2; result.completion_ = "Failed"; if (error.code_.starts_with("LargeTextCommitted")) { result.commit_ = "Committed"; result.outcome_ = "VerificationFailed"; } }
        catch (const Failure& error)
        { result.error_ = QString::fromStdString(error.code_); result.exitCode_ = error.code_ == "Canceled" ? 3 : 2; result.completion_ = result.exitCode_ == 3 ? "Canceled" : "Failed"; }
        catch (const std::exception& error)
        { result.error_ = QString::fromUtf8(error.what()); result.exitCode_ = 2; result.completion_ = "Failed"; }
        return result;
    }
    static MergeWorkFile loadWorkArtifact(const QString& Path, const Request& Input, const Result& Session, const Budget& Limits, bool Decisions, bool RecoverText = false)
    {
        auto paths = Input; paths.planOut_ = Path; checkArtifactPaths(paths, Limits);
        const auto snapshot = readSnapshot(Path, decisionPlanBytes, Limits); MergeWorkFile file;
        file.work_ = Decisions ? DecodeDecisionWork(Input, Session, snapshot.raw_, Limits) : DecodeMergeWork(Input, Session, snapshot.raw_, Limits, RecoverText);
        for (const auto& input : Session.inputs_)
        {
            Limits.Check(); const auto current = require(reader(input.path_)->Resolve(locator(input.path_), context(Limits)).get());
            if (current.id_.revision_ != input.entry_.id_.revision_) throw Failure("InputChangedBeforeWorkLoad");
        }
        file.expected_ = {true, snapshot.entry_.id_.revision_}; Limits.Check(); return file;
    }
    static MergeWorkFile saveWorkArtifact(const QString& Path, const Request& Input, const Result& Session, const MergeWork& Work,
        const std::optional<storage::DestinationExpectation>& Expected, bool ReplaceExisting, const Budget& Limits, bool Decisions)
    {
        CheckProtectedInputs(Input, {Path}, Limits);
        auto paths = Input; paths.planOut_ = Path; checkArtifactPaths(paths, Limits);
        const auto writer = CompareWriter(locator(Path));
        auto expected = Expected.value_or(storage::DestinationExpectation{});
        if (!Expected && ReplaceExisting)
        {
            const auto entry = require(writer->Inspect(locator(Path), context(Limits)));
            if (entry) expected = {true, entry->id_.revision_};
        }
        const auto data = Decisions ? EncodeDecisionWork(Input, Session, Work, Limits) : EncodeMergeWork(Input, Session, Work, Limits); Limits.Check();
        // A checkpoint may preserve work based on old inputs. Loading requires a
        // matching live input generation; saving does not discard such work.
        MergeWorkFile file; SaveRecoveryJournal journal; auto ctx = context(Limits); ctx.writeCheckpoint_ = journal.Checkpoint();
        const auto saved = SaveCompareBytes(*writer, locator(Path), expected,
            {reinterpret_cast<const std::byte*>(data.constData()), std::size_t(data.size())}, ctx);
        journal.Track(file.recovery_);
        if (!saved.HasValue()) throw SaveRecoveryFailure(saved.Failure().code_, file.recovery_);
        const auto& receipt = saved.Value(); if (!receipt.destinationCommitted_) throw SaveRecoveryFailure("WorkNotCommitted", file.recovery_);
        bool verified = false;
        // Re-read the committed bytes before adopting a revision for the next save.
        // If another writer won the race, leave that revision untrusted.
        try
        {
            const auto updated = readSnapshot(Path, decisionPlanBytes, Budget{});
            if (updated.raw_ == data) { file.expected_ = {true, updated.entry_.id_.revision_}; verified = true; }
            else file.warnings_.append("WorkChangedAfterSave");
        }
        catch (const std::exception& error) { file.warnings_.append(QString::fromUtf8(error.what())); }
        journal.Complete(receipt, file.warnings_, file.recovery_, verified);
        return file;
    }
    MergeWorkFile LoadMergeWorkFile(const QString& Path, const Request& Input, const Result& Session, const Budget& Limits, bool RecoverText)
    { return loadWorkArtifact(Path, Input, Session, Limits, false, RecoverText); }
    MergeWorkFile LoadDecisionWorkFile(const QString& Path, const Request& Input, const Result& Session, const Budget& Limits)
    { auto limits = Limits; ConfigureMemoryBudget(limits, Input.memoryMiB_); return loadWorkArtifact(Path, Input, Session, limits, true); }
    MergeWorkFile SaveMergeWorkFile(const QString& Path, const Request& Input, const Result& Session, const MergeWork& Work,
        const std::optional<storage::DestinationExpectation>& Expected, bool ReplaceExisting, const Budget& Limits)
    { return saveWorkArtifact(Path, Input, Session, Work, Expected, ReplaceExisting, Limits, false); }
    MergeWorkFile SaveDecisionWorkFile(const QString& Path, const Request& Input, const Result& Session, const MergeWork& Work,
        bool ReplaceExisting, const Budget& Limits)
    { auto limits = Limits; ConfigureMemoryBudget(limits, Input.memoryMiB_); return saveWorkArtifact(Path, Input, Session, Work, {}, ReplaceExisting, limits, true); }
    void SaveResult(const Request& Input, Result& Value, const QByteArray& Utf8)
    {
        if (!Value.hasOutputExpectation_ || Value.inputs_.isEmpty()) throw Failure("MissingOutputExpectation");
        if (Value.decisionsSnapshot_ && (Value.exitCode_ != 0 || !Value.plan_ || std::any_of(Value.plan_->initial_.begin(), Value.plan_->initial_.end(),
            [](const auto& Block) { return Block.resolution_ == Resolution::Unresolved; }))) throw Failure("DecisionsRequired");
        if (Input.dryRun_) throw Failure("DryRunCannotSave");
        if (Utf8.size() > 32 * 1024 * 1024) throw Failure("ResultSizeLimit");
        Budget limits; limits.deadline_ = Input.directoryProgress_ && Input.timeoutMs_ == 0 ? std::chrono::steady_clock::time_point::max() :
            std::chrono::steady_clock::now() + std::chrono::milliseconds(Input.timeoutMs_);
        CheckProtectedInputs(Input, {Input.output_}, limits);
        auto ctx = context(limits);
        for (const auto& input : Value.inputs_)
        {
            const auto current = require(reader(input.path_)->Resolve(locator(input.path_), ctx).get());
            if (current.id_.revision_ != input.entry_.id_.revision_) throw Failure("InputChangedBeforeSave");
        }
        if (Value.decisionsSnapshot_)
        {
            const auto& decision = *Value.decisionsSnapshot_;
            const auto current = require(reader(decision.path_)->Resolve(locator(decision.path_), ctx).get());
            if (current.id_.revision_ != decision.entry_.id_.revision_) throw Failure("DecisionsChangedBeforeSave");
        }
        const auto decoded = require(document::DecodeDocumentText(Utf8, "UTF-8"));
        const auto& format = Value.inputs_[Input.takeAll_ == "right" ? 1 : 0];
        const auto encoded = require(document::EncodeDocumentText(decoded.text_, format.encoding_, format.bom_));
        const auto writer = CompareWriter(locator(Input.output_));
        Value.commit_ = "NotStarted";
        SaveRecoveryJournal journal; ctx.writeCheckpoint_ = journal.Checkpoint();
        const auto saved = SaveCompareBytes(*writer, locator(Input.output_), Value.expected_,
            {reinterpret_cast<const std::byte*>(encoded.constData()), std::size_t(encoded.size())}, ctx);
        if (journal.Exists()) Value.recovery_.append(journal.Path());
        const auto receipt = require(saved);
        if (!receipt.destinationCommitted_) throw Failure("NotCommitted");
        Value.commit_ = "Committed"; Value.outcome_ = "Saved"; Value.exitCode_ = 0;
        if (Value.planWritten_.isEmpty()) { Value.warnings_ = {}; Value.recovery_ = QJsonArray{journal.Path()}; }
        for (const auto& error : receipt.cleanupErrors_) Value.warnings_.append(QString::fromStdString(error.code_));
        for (const auto& artifact : receipt.preservedArtifacts_) Value.recovery_.append(QString::fromStdString(artifact.root_));
        const auto updated = require(writer->Inspect(locator(Input.output_), ctx));
        if (updated) Value.expected_ = {true, updated->id_.revision_};
        if (receipt.cleanupErrors_.empty() && receipt.preservedArtifacts_.empty())
        {
            if (journal.Remove())
            {
                for (qsizetype i = Value.recovery_.size(); i-- > 0;) if (Value.recovery_[i] == journal.Path()) Value.recovery_.removeAt(i);
            }
            else Value.warnings_.append("SaveRecoveryJournalCleanupFailed");
        }
    }
    QJsonObject Result::Json(bool IncludeContent, bool IncludeEntries) const
    {
        QJsonArray changes, conflicts, inputs, resolutions; qsizetype unresolved = 0;
        if (largeText_) {
            const auto appendInput = [&](const LargeTextDocument& Document) { inputs.append(QJsonObject{{"path", Document.original_.path_}, {"encoding", Document.original_.encoding_}, {"bom", Document.original_.bom_}, {"sha256", QString::fromLatin1(Document.rawHash_.toHex())}}); };
            if (largeText_->session_) { for (std::size_t i = 0; i < largeText_->session_->documents_.size(); ++i) if (int(i) != largeText_->session_->result_) appendInput(largeText_->session_->documents_[i]); }
            else for (const auto& document : largeText_->documents_) appendInput(document);
            for (const auto& edit : largeText_->changes_) changes.append(QJsonObject{{"begin", double(edit.begin_)}, {"end", double(edit.end_)}, {"otherBegin", double(edit.otherBegin_)}, {"otherEnd", double(edit.otherEnd_)}});
            unresolved = LargeTextUnresolved(*largeText_);
        }
        for (const auto& input : inputs_) inputs.append(QJsonObject{{"path", input.path_}, {"exists", input.exists_}, {"encoding", input.encoding_}, {"bom", input.bom_},
            {"sha256", QString::fromLatin1(input.RawHash().toHex())}});
        if (extension_["payloadSchema"] == "binary.offset.v1") inputs = extension_["documents"].toArray();
        for (const auto& edit : edits_) changes.append(QJsonObject{{"begin", double(edit.begin_)}, {"end", double(edit.end_)},
            {"otherBegin", double(edit.otherBegin_)}, {"otherEnd", double(edit.otherEnd_)}});
        for (const auto& conflict : merged_.conflicts_) conflicts.append(QJsonObject{{"baseBegin", double(conflict.baseBegin_)}, {"baseEnd", double(conflict.baseEnd_)}});
        if (plan_)
        {
            const QStringList names{"unresolved", "left", "right", "base", "leftThenRight", "rightThenLeft", "manual", "omit"};
            for (std::size_t i = 0; i < plan_->initial_.size(); ++i)
            {
                const auto resolution = plan_->initial_[i].resolution_; unresolved += resolution == Resolution::Unresolved;
                resolutions.append(QJsonObject{{"block", qint64(i + 1)}, {"choice", names.at(int(resolution))}});
            }
        }
        for (const auto& action : directoryPlan_["actions"].toArray()) unresolved += action.toObject()["choice"] == "unresolved";
        auto extension = extension_;
        if (extension.value("payloadSchema") == "office.paragraphs.v1")
        {
            auto documents = extension["documents"].toArray();
            for (int i = 0; i < documents.size(); ++i)
            {
                auto document = documents[i].toObject(); auto paragraphs = document["paragraphs"].toArray();
                if (!IncludeContent) for (int p = 0; p < paragraphs.size(); ++p) { auto item = paragraphs[p].toObject(); item.remove("text"); paragraphs[p] = item; }
                document["paragraphs"] = paragraphs; documents[i] = document;
            }
            extension["documents"] = documents; extension["contentIncluded"] = IncludeContent;
        }
        return {{"schemaVersion", 1}, {"requestId", requestId_}, {"engineVersion", extension.isEmpty() ? QString(textEngineVersion) : extension["engine"].toString()}, {"operation", operation_}, {"completion", completion_},
            {"outcome", outcome_}, {"exitCode", exitCode_}, {"commit", commit_}, {"error", error_}, {"textComparison", textComparison_},
            {"coverage", QJsonObject{{"scopeComplete", completion_ == "Complete" && directoryComplete_ && extension_["scopeComplete"].toBool(true)}, {"filtered", directoryFiltered_}, {"comparisonLevel", directoryLevel_}, {"directoryThirdRole", operation_ == "directory-compare3" ? "FILE3" : "BASE"}, {"linkPolicy", "object-no-follow-readonly"}}}, {"inputs", inputs},
            {"changes", changes}, {"conflicts", conflicts}, {"entries", IncludeEntries ? entries_.Json() : QJsonArray{}}, {"comparisons", comparisons_}, {"sourceAnalysis", semantic_}, {"engineProbe", engineProbe_}, {"extension", extension},
            {"directoryPlan", directoryPlan_}, {"planWritten", planWritten_}, {"decisionSource", decisionsSnapshot_ ? decisionsSnapshot_->path_ : QString{}},
            {"resolutions", resolutions}, {"unresolvedCount", unresolved},
            {"warnings", warnings_}, {"recovery", recovery_}, {"saveRecovery", saveRecovery_}};
    }
    namespace
    {
        bool writeJsonReport(QIODevice& Output, QJsonObject Metadata, const DirectoryEntries& Entries,
            const Budget& Limits, qint64 Maximum = std::numeric_limits<qint64>::max())
        {
            Limits.Check(); Metadata.remove("entries");
            auto header = QJsonDocument(Metadata).toJson(QJsonDocument::Compact); header.chop(1); header += ",\"entries\":[";
            qint64 written = 0;
            const auto put = [&](const QByteArray& Bytes) {
                Limits.Check(); if (Bytes.size() > Maximum - written) throw Failure("ReportSizeLimit");
                if (Output.write(Bytes) != Bytes.size()) return false; written += Bytes.size(); return true;
            };
            if (!put(header)) return false;
            bool first = true;
            for (const auto& row : Entries)
            {
                Limits.Check(); auto data = QJsonDocument(row.toObject()).toJson(QJsonDocument::Compact);
                if (!first) data.prepend(','); first = false; if (!put(data)) return false;
            }
            return put("]}\n");
        }
    }
    ReportFile SaveComparisonReport(const QString& Path, const Request& Input, const Result& Session,
        const QJsonObject& ViewState, bool ReplaceExisting, const Budget& OriginalLimits)
    {
        auto Limits = OriginalLimits; ConfigureMemoryBudget(Limits, Input.memoryMiB_);
        Limits.Check(); const auto target = CheckedDirectoryPath(Path);
        auto protectedInput = Input;
        for (const auto& path : {Input.planOut_, Input.decisions_, Input.applyPlan_, Input.journal_})
            if (!path.isEmpty()) protectedInput.protectedInputs_.append(path);
        CheckProtectedInputs(protectedInput, {target}, Limits);
        auto paths = Input; paths.planOut_ = target; paths.report_.clear(); checkArtifactPaths(paths, Limits);
        for (const auto& path : {Input.file1_, Input.file2_, Input.file3_, Input.base_, Input.output_})
            if (!path.isEmpty() && (RemotePath(path) || QFileInfo(path).isDir()) && DirectoryPathsOverlap(target, CheckedDirectoryPath(path))) throw Failure("ReportInsideComparedTree");
        const auto writer = CompareWriter(locator(target));
        storage::DestinationExpectation expected;
        if (const auto entry = require(writer->Inspect(locator(target), context(Limits))))
        {
            if (!ReplaceExisting) throw Failure("ReportAlreadyExists");
            for (const auto& input : Session.inputs_)
                if (!identity(*entry).isEmpty() && identity(*entry) == identity(input.entry_)) throw Failure("ArtifactPathAlias");
            expected = {true, entry->id_.revision_};
        }
        const auto reservation = ProcessControllerMemory()->ReserveController(128 * 1024 * 1024);
        auto report = Session.Json(false, false); report["reportKind"] = "gui-comparison-snapshot"; report["viewState"] = ViewState;
        auto extension = report["extension"].toObject(); auto documents = extension["documents"].toArray();
        for (int i = 0; i < documents.size(); ++i) { auto document = documents[i].toObject(); document.remove("rgba"); documents[i] = document; }
        if (extension.contains("documents")) { extension["documents"] = documents; report["extension"] = extension; }
        QByteArray data; QBuffer buffer(&data); buffer.open(QIODevice::WriteOnly);
        if (!writeJsonReport(buffer, std::move(report), Session.entries_, Limits, 64 * 1024 * 1024)) throw Failure("ReportWriteFailed");
        Limits.Check();
        ReportFile file; SaveRecoveryJournal journal; auto ctx = context(Limits); ctx.writeCheckpoint_ = journal.Checkpoint();
        const auto saved = SaveCompareBytes(*writer, locator(target), expected,
            {reinterpret_cast<const std::byte*>(data.constData()), std::size_t(data.size())}, ctx);
        journal.Track(file.recovery_);
        if (!saved.HasValue()) throw SaveRecoveryFailure(saved.Failure().code_, file.recovery_);
        if (!saved.Value().destinationCommitted_) throw SaveRecoveryFailure("ReportNotCommitted", file.recovery_);
        journal.Complete(saved.Value(), file.warnings_, file.recovery_); return file;
    }
    int WriteReport(const Request& Input, const Result& Value)
    {
        if (Input.mode_ == "recover" && !Input.report_.isEmpty() && Input.report_ != "-") return 2;
        try
        {
            Budget limits; ConfigureMemoryBudget(limits, Input.memoryMiB_);
            limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(60000, Input.timeoutMs_));
            const auto write = [&](QIODevice& Output, const QByteArray& Text) {
                return Input.format_ == "json" ? writeJsonReport(Output, Value.Json(Input.includeContent_, false), Value.entries_, limits) : Output.write(Text) == Text.size();
            };
            QByteArray data = QString("%1: %2 (exit %3)%4\n").arg(Value.operation_, Value.outcome_).arg(Value.exitCode_).arg(Value.error_.isEmpty() ? QString{} : ": " + Value.error_).toUtf8();
            if (Input.format_ != "json")
            {
                for (const auto& path : Value.recovery_) data += "Recovery: " + path.toString().toUtf8() + '\n';
                if (Value.saveRecovery_.contains("directory")) data += "Recovery directory: " + Value.saveRecovery_["directory"].toString().toUtf8() + '\n';
                if (Value.saveRecovery_.contains("destination")) data += "Destination: " + Value.saveRecovery_["destination"].toString().toUtf8() +
                    " / phase: " + Value.saveRecovery_["phase"].toString().toUtf8() +
                    (Value.saveRecovery_["identitiesVerified"].toBool() ? " / identities checked\n" : " / preview only; identities not checked\n");
            }
            if (Input.report_.isEmpty() || Input.report_ == "-")
            { QFile output; if (!output.open(stdout, QIODevice::WriteOnly) || !write(output, data) || !output.flush()) return 2; }
            else
            {
                try
                {
                    checkArtifactPaths(Input, Budget{});
                    CheckProtectedInputs(Input, {Input.report_}, {});
                    const auto report = CheckedDirectoryPath(Input.report_);
                    for (const auto& path : {Input.file1_, Input.file2_, Input.base_, Input.output_})
                        if (!path.isEmpty() && (RemotePath(path) || QFileInfo(path).isDir()) && DirectoryPathsOverlap(report, CheckedDirectoryPath(path))) return 2;
                    if (Input.mode_ == "apply")
                    {
                        // Apply reports are written outside the reviewed input/output trees.
                        const auto paths = Value.directoryPlan_;
                        const auto target = paths["output"].toObject()["path"].toString();
                        if (!target.isEmpty() && DirectoryPathsOverlap(report, CheckedDirectoryPath(target))) return 2;
                        for (const auto& item : paths["roots"].toArray())
                            if (DirectoryPathsOverlap(report, CheckedDirectoryPath(item.toObject()["path"].toString()))) return 2;
                        for (const auto& path : {Input.applyPlan_, Input.journal_.isEmpty() ? Input.applyPlan_ + ".journal" : Input.journal_})
                            if (report.compare(CheckedDirectoryPath(path), Qt::CaseInsensitive) == 0) return 2;
                    }
                }
                catch (...) { return 2; }
                if (RemotePath(Input.report_)) {
                    auto At = locator(Input.report_);
                    auto Writer = CompareWriter(At);
                    auto Existing = CompareInspect(Input.report_, limits);
                    storage::DestinationExpectation Expected;
                    if (Existing) Expected = {true, Existing->id_.revision_};
                    QBuffer Buffer;
                    if (!Buffer.open(QIODevice::WriteOnly) || !write(Buffer, data)) return 2;
                    const auto &Bytes = Buffer.buffer();
                    auto Saved = SaveCompareBytes(*Writer, At, Expected,
                        {reinterpret_cast<const std::byte*>(Bytes.constData()), std::size_t(Bytes.size())}, context(limits));
                    return Saved.HasValue() && Saved.Value().destinationCommitted_ ? Value.exitCode_ : 2;
                }
                // Never replace a report that aliases source content through a hard link.
                if (QFileInfo::exists(Input.report_))
                {
                    try
                    {
                        const auto existing = require(reader(Input.report_)->Resolve(locator(Input.report_), {}).get());
                        for (const auto& input : Value.inputs_)
                            if (!identity(existing).isEmpty() && identity(existing) == identity(input.entry_)) return 2;
                    }
                    catch (...) { return 2; }
                }
                QSaveFile output(Input.report_); output.setDirectWriteFallback(false);
                if (!output.open(QIODevice::WriteOnly) || !write(output, data) || !output.commit()) return 2;
            }
            return Value.exitCode_;
        }
        catch (...) { return 2; }
    }
}
