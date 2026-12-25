#pragma once

/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/operations/writeRecovery.hpp"
/// 고유 라이브러리
#include "panelSessions.hpp"

namespace hc::remote::panel
{
    // Only offer an explicit retry for a single uncommitted upload. A history
    // label is presentation data and must never be interpreted as a file path.
    inline bool resumable(const operations::JobResult &Job)
    {
        using namespace operations;
        const auto &S = Job.snapshot_;
        if (!S.error_ || S.error_->code_ != "job-interrupted" || !S.retriedAs_.empty()
            || (S.metadata_.kind_ != JobKind::Copy && S.metadata_.kind_ != JobKind::Move)
            || !Job.writes_ || Job.writes_->Count() != 1 || Job.cleanupErrors_.size() != 1)
            return false;
        const auto &Artifact = Job.cleanupErrors_.front();
        if (Artifact.code_ != "recovery-artifact-preserved" || !Artifact.userAction_.ends_with(".hc-part"))
            return false;
        auto Source = storage::ParseLocator(S.progress_.source_);
        auto Destination = storage::ParseLocator(S.progress_.destination_);
        return Source.HasValue() && Destination.HasValue() && Source.Value().kind_ == storage::LocatorKind::Local
            && Source.Value().nesting_.empty() && Destination.Value().kind_ == storage::LocatorKind::Plugin
            && Destination.Value().root_.starts_with("sftp://") && Parent(Destination.Value()).has_value();
    }

    struct Upload
    {
        operations::FileOperationRequest request_;
        storage::OperationContext context_;
    };

    // Runs off the GUI thread. The writer checks source revision, destination
    // expectation and checkpoint before reusing any bytes. Never replay removal.
    inline storage::Result<Upload> resumeUpload(const operations::JobResult &Job, const StorageRoute &Destination)
    {
        using namespace storage;
        const auto Invalid = storage::Error{ErrorCategory::StaleRevision, "recovery.invalid"};
        if (!resumable(Job) || !Destination.writer_) return Invalid;
        auto Page = Job.writes_->Read(0, 1);
        if (!Page.HasValue() || Page.Value().items_.size() != 1) return Invalid;
        auto Record = operations::DecodeWriteRecovery(Page.Value().items_.front());
        if (!Record.HasValue() || Record.Value().phase_ != WritePhase::Writing
            || Record.Value().destination_ != Destination.locator_
            || Record.Value().stage_.root_ != Job.cleanupErrors_.front().userAction_) return Invalid;
        const auto Source = ParseLocator(Job.snapshot_.progress_.source_).Value();
        auto Reader = MakeNativeReadProvider(Source.kind_);
        auto Writer = MakeNativeWritableStorage(Source.kind_, Reader);
        if (!Reader || !Writer) return Invalid;
        auto Entry = Writer->Inspect(Source, {});
        if (!Entry.HasValue()) return Entry.Failure();
        if (!Entry.Value() || Entry.Value()->directory_ || !Entry.Value()->id_.revision_) return Invalid;
        const auto Folder = *Parent(Destination.locator_);
        auto Expected = Child(Folder, QByteArray::fromStdString(Entry.Value()->name_));
        if (!Expected || *Expected != Destination.locator_) return Invalid;
        Upload Work;
        Work.request_.sources_.push_back({*Entry.Value(), Reader, Writer});
        Work.request_.destination_ = Folder;
        Work.request_.destinationWriter_ = Destination.writer_;
        Work.request_.copyOptions_.verify_ = true;
        Work.context_.remoteResume_ = std::make_shared<WriteRecoveryRecord>(Record.Value());
        return Work;
    }
} // namespace hc::remote::panel
