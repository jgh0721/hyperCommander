#include "documentSaveCoordinator.hpp"

#include <vector>

namespace hc::document
{
    using namespace storage;
    Result<WriteReceipt> SaveDocumentStream(IWritableStorage& Writer, Locator Destination,
        DestinationExpectation Expected, std::uint64_t TotalBytes, const DocumentWriteSource& Source,
        OperationContext Context, std::string* VerifiedSha256)
    {
        if (auto Stop = Context.Check(Writer.Id())) return *Stop;
        auto Support = Writer.Supports(Mutation::CreateContent, Destination, Context);
        if (!Support.HasValue()) return Support.Failure();
        if (Support.Value().availability_ == Availability::Unsupported || !Writer.CopySupport().verify_)
            return Error{ErrorCategory::Unsupported, "document-verified-write-unavailable", Writer.Id()};
        Context.expectedWriteBytes_ = TotalBytes;
        CopyOptions Options; Options.metadata_ = false; Options.verify_ = true;
        // The SFTP writer checks the editor's opening hash only in an edit transaction.
        // Both paths still verify the staged bytes below before committing them.
        const bool Edit = Destination.kind_ == LocatorKind::Plugin && Destination.root_.starts_with("sftp://");
        auto Opened = Edit ? Writer.BeginWrite(std::move(Destination), std::move(Expected), Context)
                           : Writer.BeginCopy(std::move(Destination), std::move(Expected), Options, Context);
        if (!Opened.HasValue()) return Opened.Failure();
        auto& Session = *Opened.Value();
        // Keep the original failure, but preserve cleanup evidence if abort also fails.
        auto Fail = [&](Error Failure) -> Result<WriteReceipt> {
            auto Aborted = Session.Abort();
            if (!Aborted.HasValue()) Failure.userAction_ += ";abort:" + Aborted.Failure().code_;
            return Failure;
        };
        const auto ChunkSize = std::min<std::size_t>(Context.maxReadBytes_, 1024 * 1024);
        if (!ChunkSize) return Fail(Error{ErrorCategory::InvalidRequest, "document-write-chunk"});
        std::uint64_t Written = 0;
        std::optional<Error> WriteError;
        const auto WriteChunk = [&](std::span<const std::byte> Chunk) {
            if (auto Stop = Context.Check(Writer.Id())) { WriteError = *Stop; return false; }
            auto Appended = Session.Append(Chunk, Context);
            if (!Appended.HasValue()) { WriteError = Appended.Failure(); return false; }
            auto Recorded = Session.RecordSourceBytes(Chunk, Context);
            if (!Recorded.HasValue()) { WriteError = Recorded.Failure(); return false; }
            Written += Chunk.size();
            Context.Advance();
            if (Context.reportProgress_) Context.reportProgress_({Written, 0, 0, TotalBytes, {}});
            return true;
        };
        // Text snapshots expose small leaves. Batch those into the existing
        // native write size so a save does not issue a system call per leaf.
        std::vector<std::byte> Pending;
        const bool Supplied = Source([&](std::span<const std::byte> Bytes) {
            if (WriteError || Bytes.size() > TotalBytes - Written - Pending.size()) return false;
            while (!Bytes.empty()) {
                if (Pending.empty() && (Bytes.size() >= ChunkSize || Bytes.size() == TotalBytes - Written)) {
                    const auto Chunk = Bytes.first(std::min(ChunkSize, Bytes.size()));
                    if (!WriteChunk(Chunk)) return false;
                    Bytes = Bytes.subspan(Chunk.size());
                    continue;
                }
                const auto Part = Bytes.first(std::min(ChunkSize - Pending.size(), Bytes.size()));
                Pending.reserve(ChunkSize);
                Pending.insert(Pending.end(), Part.begin(), Part.end());
                Bytes = Bytes.subspan(Part.size());
                if (Pending.size() == ChunkSize) {
                    if (!WriteChunk(Pending)) return false;
                    Pending.clear();
                }
            }
            return true;
        });
        if (WriteError) return Fail(*WriteError);
        if (!Supplied || Written + Pending.size() != TotalBytes)
            return Fail(Error{ErrorCategory::Unavailable, "document-source-incomplete", Writer.Id()});
        if (!Pending.empty() && !WriteChunk(Pending)) return Fail(*WriteError);
        for (;;)
        {
            if (auto Stop = Context.Check(Writer.Id())) return Fail(*Stop);
            auto Extra = Session.AdvanceCopyExtras(0, Context); if (!Extra.HasValue()) return Fail(Extra.Failure());
            Context.Advance();
            if (Extra.Value().done_) break;
        }
        for (;;)
        {
            if (auto Stop = Context.Check(Writer.Id())) return Fail(*Stop);
            auto Verified = Session.VerifyContent(Context); if (!Verified.HasValue()) return Fail(Verified.Failure());
            Context.Advance();
            if (Verified.Value()) break;
        }
        std::string Digest;
        if (VerifiedSha256) {
            auto Recorded = Session.RecordedSourceSha256();
            if (!Recorded.HasValue()) return Fail(Recorded.Failure());
            Digest = std::move(Recorded.Value());
        }
        auto Receipt = Session.Commit(Context);
        if (!Receipt.HasValue()) return Fail(Receipt.Failure());
        if (!Receipt.Value().destinationCommitted_) return Fail(Error{ErrorCategory::Unavailable, "document-not-committed"});
        if (VerifiedSha256) *VerifiedSha256 = std::move(Digest);
        return std::move(Receipt.Value());
    }
    Result<WriteReceipt> SaveDocumentBytes(IWritableStorage& Writer, Locator Destination,
        DestinationExpectation Expected, std::span<const std::byte> Bytes, OperationContext Context)
    {
        return SaveDocumentStream(Writer, std::move(Destination), std::move(Expected), Bytes.size(),
            [&](const DocumentWriteChunk& Write) { return Write(Bytes); }, std::move(Context));
    }
}
