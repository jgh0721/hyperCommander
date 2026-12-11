#include "stdafx.h"
#include "foldPolicy.hpp"

/// 모듈
#include "volumeStore.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDateTime>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QtCore/qt_windows.h>
#include <algorithm>
#include <bit>
#include <wtsapi32.h>

namespace hc::index::content
{
    namespace
    {
        uint32_t interactiveIdleSeconds()
        {
            WTS_SESSION_INFOW* Sessions = nullptr;
            DWORD Count = 0;
            if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &Sessions, &Count)) return 0;
            const auto Free = qScopeGuard([&] { WTSFreeMemory(Sessions); });
            auto Idle = UINT32_MAX;
            bool Found = false;
            // 서비스 세션에서 실행되더라도 활성 콘솔과 원격 세션의 입력 시각을 확인한다.
            for (DWORD I = 0; I < Count; ++I) {
                const auto& Session = Sessions[I];
                if (!Session.SessionId || Session.State != WTSActive) continue;
                wchar_t* Buffer = nullptr;
                DWORD Bytes = 0;
                if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, Session.SessionId, WTSSessionInfoEx,
                    &Buffer, &Bytes)) return 0;
                const auto FreeInfo = qScopeGuard([&] { WTSFreeMemory(Buffer); });
                if (Bytes < sizeof(WTSINFOEXW)) return 0;
                const auto& Info = *reinterpret_cast<const WTSINFOEXW*>(Buffer);
                if (Info.Level != 1) return 0;
                const auto& Data = Info.Data.WTSInfoExLevel1;
                if (Data.LastInputTime.QuadPart <= 0 || Data.CurrentTime.QuadPart < Data.LastInputTime.QuadPart) return 0;
                const auto Seconds = (Data.CurrentTime.QuadPart - Data.LastInputTime.QuadPart) / 10'000'000;
                Idle = uint32_t(std::min<int64_t>(Idle, Seconds));
                Found = true;
            }
            return Found ? Idle : 0;
        }
    }

    std::optional<JournalCompaction> ChooseJournalCompaction(std::span<const JournalRunCost> Runs)
    {
        const auto Tier = [](uint64_t Weight) { return (std::bit_width(std::max<uint64_t>(1, Weight)) - 1) / 3; };
        const auto Add = [](uint64_t A, uint64_t B) { return A + std::min(B, UINT64_MAX - A); };
        // 같은 8배 크기 범위의 연속 3개만 합친다. 큰 세그먼트는 작은 커밋 때문에 다시 쓰지 않는다.
        for (size_t I = 0; I + 2 < Runs.size(); ++I) {
            const auto& A = Runs[I];
            const auto& B = Runs[I + 1];
            const auto& C = Runs[I + 2];
            const auto Weight = Add(Add(A.weight_, B.weight_), C.weight_);
            const auto Bytes = Add(Add(A.bytes_, B.bytes_), C.bytes_);
            if (std::max(Weight, Bytes) <= JournalRunTarget && Tier(A.weight_) == Tier(B.weight_) && Tier(B.weight_) == Tier(C.weight_))
                return JournalCompaction{uint32_t(I), 3, Weight, Bytes};
        }
        if (Runs.size() < JournalRunLimit) return std::nullopt;
        // 크기가 섞여도 검색 레코드 수를 제한한다. 이 경우 가장 작은 인접 구간을 선택한다.
        JournalCompaction Smallest{0, 2, UINT64_MAX, UINT64_MAX};
        for (size_t I = 0; I + 1 < Runs.size(); ++I) {
            const auto Weight = Add(Runs[I].weight_, Runs[I + 1].weight_);
            const auto Bytes = Add(Runs[I].bytes_, Runs[I + 1].bytes_);
            if (!I || Weight < Smallest.weight_)
                Smallest = {uint32_t(I), 2, Weight, Bytes};
        }
        return Smallest;
    }

    FoldAction ChooseContentFold(const VolumeStats& Stats, FoldConditions Conditions)
    {
        const auto BaseThreshold = Stats.basePostings_ / 10 + (Stats.basePostings_ % 10 != 0);
        const bool Threshold = BaseThreshold && Stats.deltaPostings_ >= BaseThreshold;
        const auto IdleThreshold = Stats.basePostings_ / 50 + (Stats.basePostings_ % 50 != 0);
        const bool IntervalElapsed = Stats.lastBaseFoldSeconds_ && Conditions.nowSeconds_ >= Stats.lastBaseFoldSeconds_
            && Conditions.nowSeconds_ - Stats.lastBaseFoldSeconds_ >= 12 * 60 * 60;
        // 압축으로 이미 기본 하나만큼 썼을 때에만, 오래된 유휴 델타를 기본에 넣는다.
        const bool Idle = IdleThreshold && Stats.deltaPostings_ >= IdleThreshold
            && Stats.baseBytes_ && Stats.compactBytesWritten_ >= Stats.baseBytes_
            && Conditions.idleSeconds_ >= 10 * 60 && Conditions.acPower_ && IntervalElapsed;
        auto Action = FoldAction::None;
        uint64_t Size = 0;
        if (Stats.deltaRecords_ && (Threshold || Idle)) {
            if (Stats.baseBytes_ > UINT64_MAX - Stats.activeRecordBytes_) return FoldAction::DeferredSpace;
            Size = Stats.baseBytes_ + Stats.activeRecordBytes_;
            Action = FoldAction::MergeBase;
        } else if (Stats.nextCompactBytes_) {
            if (Stats.nextCompactBytes_ > UINT64_MAX / 2) return FoldAction::DeferredSpace;
            Size = 2 * Stats.nextCompactBytes_; // 최종 압축 파일과 병합 구역 임시 쓰기
            Action = FoldAction::CompactJournal;
        } else if (Stats.liveJournalBytes_ <= Stats.journalBytes_
            && Stats.runBytes_ <= Stats.journalBytes_ - Stats.liveJournalBytes_
            && Stats.journalBytes_ - Stats.liveJournalBytes_ - Stats.runBytes_
                >= std::max(JournalReclaimMinimum, Stats.liveJournalBytes_)) {
            Size = Stats.liveJournalBytes_;
            Action = FoldAction::RewriteJournal;
        }
        if (Action == FoldAction::None) return Action;
        const auto Margin = Size / 10 + (Size % 10 != 0);
        if (Size > Conditions.availableBytes_ || Margin > Conditions.availableBytes_ - Size) return FoldAction::DeferredSpace;
        return Action;
    }

    FoldConditions ReadFoldConditions(const QString& DataFolder)
    {
        FoldConditions Conditions;
        Conditions.nowSeconds_ = uint64_t(std::max<qint64>(0, QDateTime::currentSecsSinceEpoch()));
        const QStorageInfo Volume(DataFolder);
        if (Volume.isValid() && Volume.bytesAvailable() > 0) Conditions.availableBytes_ = Volume.bytesAvailable();
        SYSTEM_POWER_STATUS Power{};
        Conditions.acPower_ = GetSystemPowerStatus(&Power) && Power.ACLineStatus == 1;
        if (Conditions.acPower_) Conditions.idleSeconds_ = interactiveIdleSeconds();
        return Conditions;
    }
}
