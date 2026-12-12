#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QString>
#include <cstdint>
#include <optional>
#include <span>

namespace hc::index::content
{
    struct VolumeStats;

    enum class FoldAction { None, CompactJournal, RewriteJournal, MergeBase, DeferredSpace, Failed };
    struct FoldConditions
    {
        uint64_t availableBytes_ = 0;
        uint32_t idleSeconds_ = 0;
        bool acPower_ = false;
        uint64_t nowSeconds_ = 0;
    };

    // 디스크에 게시된 델타의 상한이다. 검색용 메모리 묶음은 별도로 제한한다.
    inline constexpr uint32_t JournalRunLimit = 29;
    inline constexpr uint64_t JournalRunTarget = 96 * 1024 * 1024;
    inline constexpr uint64_t JournalReclaimMinimum = 1024 * 1024;

    struct JournalRunCost
    {
        uint64_t weight_, bytes_;
    };

    struct JournalCompaction
    {
        uint32_t first_, count_;
        uint64_t weight_, bytes_;
    };

    std::optional<JournalCompaction> ChooseJournalCompaction(std::span<const JournalRunCost> Runs);
    FoldAction ChooseContentFold(const VolumeStats& Stats, FoldConditions Conditions);
    FoldConditions ReadFoldConditions(const QString& DataFolder);
}
