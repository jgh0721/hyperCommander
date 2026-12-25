#pragma once
#include "commonLibs/columns/builtInColumns.hpp"
#include "commonLibs/operations/jobScheduler.hpp"
#include <QObject>
#include <algorithm>
#include <cmath>

// 파일 작업 창 · 작업 관리자 · 다중 이름 변경 창 · 패널 상태 줄이 같은 문구와 비율을 쓴다.
namespace hc::jobs
{
    using operations::JobKind;
    using operations::JobPhase;
    using operations::JobSnapshot;
    using operations::JobState;

    inline bool IsArchiveChange(JobKind Kind)
    {
        return Kind == JobKind::ArchiveAdd || Kind == JobKind::ArchiveMove || Kind == JobKind::ArchiveDelete
            || Kind == JobKind::ArchiveRename || Kind == JobKind::ArchiveMakeDirectory;
    }
    inline bool IsNameChange(JobKind Kind)
    {
        return Kind == JobKind::Rename || Kind == JobKind::BatchRename || Kind == JobKind::RenameUndo || Kind == JobKind::RenameRedo
            || Kind == JobKind::RenameResume || Kind == JobKind::RenameRestore;
    }
    // 휴지통 복원 · 비우기는 이름만 다른 이동 · 삭제다. 단계 문구와 진행률은 같은 규칙을 쓴다.
    inline JobKind BaseKind(JobKind Kind)
    {
        return Kind == JobKind::RecycleRestore ? JobKind::Move : Kind == JobKind::RecycleEmpty ? JobKind::Delete : Kind;
    }
    inline QString PhaseText(JobPhase Phase, JobKind Kind = JobKind::Unknown)
    {
        if (Kind == JobKind::RecycleRestore && Phase == JobPhase::ApplyingNames) return QObject::tr("원래 위치로 복원");
        Kind = BaseKind(Kind);
        switch (Phase) {
        case JobPhase::Preparing:
            if (Kind == JobKind::Copy || Kind == JobKind::Move) return QObject::tr("원본 목록 확인");
            return Kind == JobKind::Delete || Kind == JobKind::Recycle ? QObject::tr("삭제할 항목 확인") : QObject::tr("변경 준비");
        case JobPhase::Copying: return Kind == JobKind::Delete || Kind == JobKind::Recycle ? QObject::tr("삭제") : QObject::tr("대상에 복사");
        case JobPhase::Deleting: return Kind == JobKind::Recycle ? QObject::tr("휴지통으로 이동") : QObject::tr("삭제");
        case JobPhase::Verifying: return QObject::tr("결과 확인");
        case JobPhase::RemovingSource: return QObject::tr("원본 제거");
        case JobPhase::PreparingInputs: return QObject::tr("파일 목록 확인");
        case JobPhase::Converting: return QObject::tr("변환");
        case JobPhase::BuildingArchive: return QObject::tr("압축 생성");
        case JobPhase::SavingOutput: return QObject::tr("대상 저장");
        case JobPhase::RewritingArchive: return QObject::tr("압축 재작성");
        case JobPhase::Committing: return QObject::tr("변경 확정");
        case JobPhase::Inspecting:
            if (Kind == JobKind::Copy || Kind == JobKind::Move) return QObject::tr("대상 확인");
            if (Kind == JobKind::Delete || Kind == JobKind::Recycle) return QObject::tr("삭제 대상 확인");
            return QObject::tr("기록·파일 확인");
        case JobPhase::TemporaryNames: return QObject::tr("임시 이름 적용");
        case JobPhase::ApplyingNames: return Kind == JobKind::Move ? QObject::tr("파일·폴더 이동") : QObject::tr("최종 이름 적용");
        case JobPhase::RestoringNames: return QObject::tr("원래 이름 복원");
        case JobPhase::Creating: return Kind == JobKind::Copy || Kind == JobKind::Move ? QObject::tr("대상 폴더 생성") : QObject::tr("생성");
        case JobPhase::BackingUpSecurity: return QObject::tr("기존 권한 백업");
        case JobPhase::ApplyingSecurity: return QObject::tr("권한 변경");
        case JobPhase::RestoringSecurity: return QObject::tr("권한 복원");
        case JobPhase::PreparingArchiveInputs: return QObject::tr("추가할 파일 준비");
        case JobPhase::ReadingArchive: return QObject::tr("원본 복사");
        default: return {};
        }
    }
    enum class RateMode { None, Bytes, Items, Files };
    inline RateMode ProgressRate(const JobSnapshot& Snapshot)
    {
        const auto Kind = BaseKind(Snapshot.metadata_.kind_);
        const auto& Progress = Snapshot.progress_;
        if (Kind == JobKind::Delete || (Kind == JobKind::Unknown && Progress.deletedFiles_))
            return Progress.deletedFiles_ ? RateMode::Files : RateMode::Items;
        if (Kind == JobKind::MakeLink || Kind == JobKind::Recycle || Kind == JobKind::Rename || Kind == JobKind::BatchRename
            || Kind == JobKind::RenameUndo || Kind == JobKind::RenameRedo || Kind == JobKind::RenameResume || Kind == JobKind::RenameRestore)
            return RateMode::Items;
        if (Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveSeparate || Kind == JobKind::IsoCreate)
            return Progress.phase_ == JobPhase::SavingOutput || Progress.bytesTotal_ || Progress.bytesDone_ > 0 ? RateMode::Bytes : RateMode::None;
        if (Kind == JobKind::Copy || Kind == JobKind::Extract || Kind == JobKind::Unknown) return RateMode::Bytes;
        if (Kind == JobKind::Move) {
            // Source removal is part of the same move. Keep the byte total and
            // rate history instead of switching units between every file.
            return Progress.phase_ == JobPhase::ApplyingNames ? RateMode::Items : RateMode::Bytes;
        }
        // A rewrite counts bytes once its size is known.
        return IsArchiveChange(Kind) && Progress.workTotal_ ? RateMode::Bytes : RateMode::None;
    }
    inline uint64_t ProcessedItems(const JobSnapshot& Snapshot)
    {
        return Snapshot.progress_.itemsDone_.value_or(Snapshot.completedItems_ + Snapshot.skippedItems_ + Snapshot.failedItems_);
    }
    inline std::optional<double> JobFraction(const JobSnapshot& Snapshot)
    {
        if (Snapshot.state_ == JobState::Completed) return 1.0;
        const auto& Progress = Snapshot.progress_;
        const auto Fraction = [](uint64_t Done, uint64_t Total) { return double(std::min(Done, Total)) / double(Total); };
        if(Snapshot.metadata_.kind_==JobKind::MediaConvert && Progress.mediaTotalUs_.value_or(0)>0)
            return Fraction(Progress.mediaDoneUs_.value_or(0),*Progress.mediaTotalUs_);
        if (Progress.phase_ == JobPhase::RestoringNames && Progress.phaseItemsTotal_.value_or(0) > 0)
            return Fraction(Progress.phaseItemsDone_.value_or(0), *Progress.phaseItemsTotal_);
        const bool Counting = Progress.phase_ == JobPhase::None || Progress.phase_ == JobPhase::Preparing || Progress.phase_ == JobPhase::Inspecting;
        if (Progress.workTotal_.value_or(0) > 0 && !(Counting && Progress.workDone_.value_or(0) == 0))
            return Fraction(Progress.workDone_.value_or(0), *Progress.workTotal_);
        // The size of the change is unknown until it is planned.
        if (IsArchiveChange(Snapshot.metadata_.kind_)) return {};
        const auto Mode = ProgressRate(Snapshot);
        const bool CountBytes = Progress.bytesTotal_.value_or(0) > 0 && (Mode == RateMode::Bytes || Mode == RateMode::None);
        std::optional<double> PhaseFraction;
        if (CountBytes)
            PhaseFraction = Fraction(Progress.bytesDone_, *Progress.bytesTotal_);
        else if (Progress.phaseItemsTotal_.value_or(0) > 0)
            PhaseFraction = Fraction(Progress.phaseItemsDone_.value_or(0), *Progress.phaseItemsTotal_);

        const auto Outputs = Progress.outputCount_.value_or(0);
        if (Outputs > 0) {
            if (Progress.phase_ == JobPhase::RemovingSource && Progress.plannedItems_.value_or(0) > 0)
                return Fraction(Outputs + Progress.phaseItemsDone_.value_or(0), *Progress.plannedItems_);
            // Archive byte counters describe the current output. Scale them by
            // the number of outputs so a single archive cannot fill the batch bar.
            const auto Finished = std::min(Snapshot.completedItems_ + Snapshot.skippedItems_, Outputs);
            if (PhaseFraction || Finished > 0)
                return std::min(1.0, (double(Finished) + PhaseFraction.value_or(0)) / double(Outputs));
            return {};
        }
        if (CountBytes) return PhaseFraction;
        if (Progress.plannedItems_.value_or(0) > 0) return Fraction(ProcessedItems(Snapshot), *Progress.plannedItems_);
        return PhaseFraction;
    }
    // "1.58 / 3.40 GiB": the unit is written once when both amounts share it.
    inline QString AmountText(uint64_t Done, uint64_t Total)
    {
        columns::FormatOptions Format; Format.size_ = columns::SizeFormat::Adaptive; Format.precision_ = 2;
        const auto Text = [&](uint64_t Bytes) { return columns::Format(columns::CellValue::Ready(quint64(Bytes)), Format); };
        auto Left = Text(Done); const auto Right = Text(Total);
        const auto Unit = Right.mid(Right.lastIndexOf(' '));
        if (Right.contains(' ') && Left.endsWith(Unit)) Left.chop(Unit.size());
        return QObject::tr("%1 / %2").arg(Left, Right);
    }

    // One line for the places which show a running job without the job window.
    struct JobProgressLine
    {
        enum class State { Running, Paused, Error };
        QString stage_, detail_;
        // Empty while the total is unknown.
        std::optional<double> fraction_;
        State state_ = State::Running;
        bool cancellable_ = false;
        // A running job never shows 100 %.
        QString PercentText() const
        { return fraction_ ? QObject::tr("%1%").arg(std::min(99, int(std::floor(*fraction_ * 100)))) : QStringLiteral("—"); }
        QString Text() const { return detail_.isEmpty() ? stage_ : stage_ + QStringLiteral(" · ") + detail_; }
        bool operator==(const JobProgressLine&) const = default;
    };
    // Action names the job where no window title does, as in the panel.
    inline JobProgressLine DescribeJobProgress(const JobSnapshot& Snapshot, const QString& Action = {})
    {
        JobProgressLine Line;
        const auto& Progress = Snapshot.progress_;
        const auto Kind = Snapshot.metadata_.kind_;
        const bool Archive = IsArchiveChange(Kind);
        const bool Restoring = Progress.phase_ == JobPhase::RestoringNames && Progress.phaseItemsTotal_;
        const bool Replacing = Archive && Snapshot.state_ == JobState::Committing;
        const auto Join = [](QStringList Parts) { Parts.removeAll(QString{}); return Parts.join(QStringLiteral(" · ")); };
        const auto Count = [](uint64_t Done, uint64_t Total) { return QObject::tr("%1 / %2개").arg(Done).arg(Total); };
        const auto Leaf = [](const QString& Path) { return Path.mid(std::max(Path.lastIndexOf('/'), Path.lastIndexOf('\\')) + 1); };
        QString Stage, Amount;
        const bool Counting = Progress.phase_ == JobPhase::None || Progress.phase_ == JobPhase::Preparing || Progress.phase_ == JobPhase::Inspecting;
        const bool Several = Progress.plannedItems_.value_or(0) > 1;
        if (Restoring) {
            Stage = QObject::tr("원래 이름으로 되돌리는 중");
            Amount = Count(Progress.phaseItemsDone_.value_or(0), *Progress.phaseItemsTotal_);
        }
        else if (Replacing) { Stage = QObject::tr("변경 확정 중"); Amount = QObject::tr("원본을 새 압축 파일로 바꾸는 중"); }
        else if (Archive && Counting) {
            Stage = QObject::tr("압축 파일 확인 중");
            // The label of a place is "archive > folder"; '>' cannot be part of a file name.
            const auto& Place = Snapshot.metadata_.destination_.empty() ? Snapshot.metadata_.source_ : Snapshot.metadata_.destination_;
            Amount = Leaf(QString::fromStdString(Place).section(QStringLiteral(" > "), 0, 0));
        }
        else if (Archive) {
            Stage = QObject::tr("%1 중").arg(PhaseText(Progress.phase_, Kind));
            if (Progress.bytesTotal_.value_or(0)) Amount = AmountText(Progress.bytesDone_, *Progress.bytesTotal_);
        }
        else if (IsNameChange(Kind) && Counting) Stage = QObject::tr("이름 변경 준비 중");
        else if (IsNameChange(Kind)) {
            Stage = QObject::tr("이름 변경 중");
            if (Progress.phase_ == JobPhase::TemporaryNames) Amount = PhaseText(Progress.phase_, Kind);
            else if (Several) Amount = Count(ProcessedItems(Snapshot), *Progress.plannedItems_);
        }
        else {
            const auto Phase = PhaseText(Progress.phase_, Kind);
            Stage = Phase.isEmpty() ? QObject::tr("작업 대상 확인 중") : QObject::tr("%1 중").arg(Phase);
            if (Progress.bytesTotal_.value_or(0)) Amount = AmountText(Progress.bytesDone_, *Progress.bytesTotal_);
            else if (Several) Amount = Count(ProcessedItems(Snapshot), *Progress.plannedItems_);
        }
        // Where the stage name is not the subject: "압축 재작성 1.58 / 3.40 GiB".
        auto Step = Amount;
        if (Replacing || (Archive && Counting)) Step = Stage;
        else if (Archive) Step = (PhaseText(Progress.phase_, Kind) + ' ' + Amount).trimmed();
        else if (!IsNameChange(Kind)) Step = (Stage + ' ' + Amount).trimmed();
        Line.fraction_ = JobFraction(Snapshot);
        Line.cancellable_ = !operations::IsTerminal(Snapshot.state_) && !Snapshot.cancelRequested_ && !Replacing && !Restoring;
        if (Action.isEmpty()) {
            Line.stage_ = Stage;
            Line.detail_ = Join({Amount, Restoring || Replacing || Counting ? QString{} : Leaf(QString::fromStdString(Progress.currentItem_))});
        }
        else { Line.stage_ = Action; Line.detail_ = Step; }
        if (operations::IsTerminal(Snapshot.state_)) return Line;
        const auto Interrupt = [&](const QString& Text) {
            Line.state_ = JobProgressLine::State::Paused; Line.stage_ = Text;
            Line.detail_ = Restoring ? Join({Stage, Amount}) : Step;
        };
        if (Snapshot.cancelRequested_) { if (!Replacing) Interrupt(QObject::tr("중지하는 중")); }
        else if (Snapshot.state_ == JobState::WaitingForUser) Interrupt(QObject::tr("응답 필요"));
        else if (Snapshot.pauseRequested_ || Snapshot.state_ == JobState::Paused) Interrupt(QObject::tr("일시 정지"));
        else if (Snapshot.wait_.reason_ != operations::JobWaitReason::None) {
            Line.stage_ = Action.isEmpty() ? QObject::tr("대기 중") : Action;
            Line.detail_ = QObject::tr("앞선 작업이 끝나면 시작합니다"); Line.fraction_.reset();
        }
        return Line;
    }
}
