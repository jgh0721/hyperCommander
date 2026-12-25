#pragma once
#include "core/compare.hpp"
#include "directory.hpp"
#include "core/mergeModel.hpp"
#include "core/alignmentMap.hpp"
#include "core/inlineDiff.hpp"
#include "core/overviewMap.hpp"
#include "commonLibs/storage/storage.hpp"
#include "commonLibs/storage/writableStorage.hpp"
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <optional>

class QIODevice;

namespace hc::compare
{
    struct BinaryComparison;
    class BinaryProgressChannel;
    class ComparisonPreviewChannel;
    struct LargeTextComparison;
    struct ArchiveSession;
    class SourceDocuments;
    struct Request
    {
        QString mode_ = "auto", file1_, file2_, file3_, base_, output_, encoding_;
        QString format_ = "text", report_, takeAll_, theme_, planOut_, decisions_;
        storage::CopyOptions directoryCopy_{false, true, false, false};
        QString semantic_ = "auto";
        // "auto" or a CompareSyntaxChoices() id; also selects the structure-analysis language.
        QString syntax_ = "auto";
        // Set by a GUI window: its inputs stay in the resident source worker across recompares.
        std::shared_ptr<SourceDocuments> sourceDocuments_;
        QString textEquality_ = "content";
        bool headless_ = false, gui_ = false, wait_ = false, overwrite_ = false, dryRun_ = false;
        bool includeContent_ = false;
        bool reuse_ = false;
        // GUI directory drill-down only: confirmed absent sides may open as empty documents.
        std::array<bool, 2> allowMissingInputs_{};
        int guiWaitMs_ = 0;
        QString requestFile_, requestId_;
        QString manifest_;
        int jobs_ = 1;
        bool failFast_ = false;
        QStringList protectedInputs_;
        std::array<QString, 3> inputEncodings_;
        std::array<QString, 2> archivePasswordFiles_;
        QString archiveEngine_ = "native";
        bool hex_ = false;
        QString hexAlignment_ = "none";
        std::function<void(int)> nextDifferenceFile_; // GUI directory child session only.
        std::array<QJsonArray, 2> archiveMembers_;
        std::function<QString(int, int, const Budget&)> archivePasswordPrompt_;
        bool readOnlyInputs_ = false;
        std::shared_ptr<void> resourceLifetime_;
        QString applyPlan_, journal_, applyPlanDigest_;
        bool resume_ = false, allowDelete_ = false;
        bool mirror_ = false;
        bool help_ = false, version_ = false;
        DirectoryPolicy directory_;
        std::array<int, 2> directoryPair_{0, 1};
        std::shared_ptr<DirectoryProgressChannel> directoryProgress_;
        std::shared_ptr<BinaryProgressChannel> binaryProgress_;
        std::shared_ptr<ComparisonPreviewChannel> preview_;
        std::shared_ptr<ComparisonProgress> progress_;
        bool preferDirectorySetting_ = false;
        bool timeoutExplicit_ = false;
        int timeoutMs_ = 60000, memoryMiB_ = 2048;
    };
    struct Parsed { Request request_; QString error_, help_; };
    inline QString InputEncoding(const Request& Input, int Index)
    { const auto value = Input.inputEncodings_[Index].isEmpty() ? Input.encoding_ : Input.inputEncodings_[Index]; return value == "auto" ? QString{} : value; }
    Parsed Parse(const QStringList& Arguments, bool Console);
    struct Snapshot
    {
        QString path_, encoding_; QByteArray raw_, utf8_; bool bom_ = false, exists_ = true;
        storage::EntrySnapshot entry_;
        QByteArray streamedHash_;
        QByteArray RawHash() const;
    };
    struct PairChange
    {
        std::size_t begin_ = 0, end_ = 0, otherBegin_ = 0, otherEnd_ = 0;
    };
    struct ComparisonPreview
    {
        enum class Kind { Text, Image, Archive, Document };
        Kind kind_ = Kind::Text;
        std::array<QByteArray, 3> text_;
        std::array<QJsonObject, 2> images_;
        std::array<std::size_t, 2> compared_{};
        std::vector<PairChange> changes_;
        QJsonArray entries_;
        std::uint64_t different_ = 0;
        std::uint64_t generation_ = 0;
    };
    class ComparisonPreviewChannel
    {
    public:
        void SetText(int Side, QByteArrayView Utf8);
        void SetLines(std::size_t Left, std::size_t Right, std::span<const Edit> Edits);
        void ApplyWorkerFrame(const QJsonObject& Frame);
        std::optional<ComparisonPreview> Take();
    private:
        std::mutex mutex_;
        ComparisonPreview value_;
        bool changed_ = false;
    };
    Budget WithTextPreview(Budget Limits, const std::shared_ptr<ComparisonPreviewChannel>& Preview);
    // Immutable GUI metadata for one pair of already decoded input snapshots.
    // No replacement payloads or extra copies of source text are retained.
    struct PairComparison
    {
        std::array<int, 2> inputs_{0, 1};
        std::vector<PairChange> changes_;
        std::shared_ptr<const AlignmentMap> alignment_;
        InlineDiff inline_;
        std::array<OverviewDocument, 2> overview_;
    };
    struct Result
    {
        std::shared_ptr<BinaryComparison> binary_;
        std::shared_ptr<LargeTextComparison> largeText_;
        std::shared_ptr<ArchiveSession> archive_;
        int exitCode_ = 2;
        QString operation_, error_, outcome_ = "Unknown", completion_ = "Failed";
        QString requestId_;
        QString commit_ = "NotRequested";
        QVector<Snapshot> inputs_;
        std::optional<Snapshot> decisionsSnapshot_;
        QString planWritten_;
        std::vector<Edit> edits_;
        // Slots: FILE1/2, FILE1/3, FILE2/3. BASE/merge sessions use slot 0 only.
        std::array<std::shared_ptr<const PairComparison>, 3> pairViews_;
        MergeResult merged_;
        std::shared_ptr<const MergePlan> plan_;
        QByteArray output_;
        std::shared_ptr<const std::vector<DirectorySnapshot>> directories_;
        QJsonObject directoryPlan_;
        QJsonObject semantic_;
        QJsonObject engineProbe_;
        QJsonObject extension_;
        QJsonObject textComparison_;
        QJsonObject saveRecovery_;
        QString directoryLevel_;
        quint64 serverHashes_ = 0, receivedBytes_ = 0;
        bool directoryFiltered_ = false;
        bool directoryComplete_ = true;
        DirectoryEntries entries_;
        QJsonArray comparisons_, warnings_, recovery_;
        storage::DestinationExpectation expected_;
        bool hasOutputExpectation_ = false;
        bool inputsChanged_ = false;
        // Preserve the pre-refresh seed until explicit reintegration succeeds.
        std::optional<QByteArray> integrationSeed_;
        std::optional<QByteArray> reintegratedText_;
        QJsonObject Json(bool IncludeContent = false, bool IncludeEntries = true) const;
    };
    Result Execute(const Request& Input, const std::shared_ptr<std::atomic_bool>& Canceled, bool Save);
    Result Recompare(const Request& Input, const Result& Previous, const std::vector<BlockState>& State,
        std::size_t ResultBytes, const std::shared_ptr<std::atomic_bool>& Canceled, const std::optional<QByteArray>& Manual = std::nullopt);
    void SaveResult(const Request& Input, Result& Value, const QByteArray& Utf8);
    struct ReportFile { QJsonArray warnings_, recovery_; };
    ReportFile SaveComparisonReport(const QString& Path, const Request& Input, const Result& Session,
        const QJsonObject& ViewState, bool ReplaceExisting, const Budget& Limits);
    int WriteReport(const Request& Input, const Result& Value);
    QJsonObject Capabilities();
    Snapshot StreamFileSnapshot(const QString& Path, qsizetype MaxBytes, QIODevice& Output, const Budget& Limits);
    Snapshot ReadTextSnapshot(const QString& Path, const QString& Encoding, const Budget& Limits);
    Snapshot ReadFileSnapshot(const QString& Path, qsizetype MaxBytes, const Budget& Limits);
}
