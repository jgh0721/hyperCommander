#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <array>
#include <cstdint>
#include <string_view>

namespace hc::index::content::format
{
    // 정수 필드는 모두 리틀 엔디언이다. 파일 버전과 토크나이저 버전은 독립적으로 검사한다.
    inline constexpr uint32_t Version = 1;
    inline constexpr uint32_t TokenizerVersion = 2;
    inline constexpr std::string_view TokenizerName = "hcko2";
    inline constexpr uint32_t SectionAlignment = 4096;
    inline constexpr uint32_t RecordAlignment = 64;
    inline constexpr uint32_t BodyBlockBytes = 64 * 1024;
    inline constexpr uint32_t BodyCacheBlocks = 8;
    inline constexpr uint32_t PostingSkipInterval = 128;
    inline constexpr uint32_t DictionaryGroupKeys = 32;
    inline constexpr uint32_t UpdatePostingLimit = 2'000'000;
    inline constexpr uint32_t BuildPostingLimit = 4'000'000;
    inline constexpr uint32_t DeltaByteLimit = 32 * 1024 * 1024;
    inline constexpr uint32_t CommitIntervalSeconds = 30;

    // .hcci는 SegmentFile 목차 뒤에 페이지 정렬 구역을 둔다. 저널 속 구역은 64바이트 정렬이다.
    inline constexpr auto SegmentSections = std::to_array<std::string_view>({
        "dict", "pm", "cpos", "docs", "blocks", "body", "meta"
    });
    inline constexpr auto CatalogSections = std::to_array<std::string_view>({
        "files", "refs", "contents", "hashes", "tomb"
    });

    struct SegmentMeta
    {
        uint32_t version_;
        uint32_t tokenizerVersion_;
        uint32_t documents_;
        uint32_t reserved_;
        uint64_t postings_;
    };

    // dict는 머리, 고정 크기 그룹 목차, 그룹의 차분 varint 항목을 차례로 둔다.
    // 항목은 키 차분, (문서 수 << 1) | 비트맵 여부, pm 길이, cpos 길이 순이다.
    struct DictionaryHeader { uint32_t groups_; uint32_t keys_; };
    struct DictionaryGroup
    {
        uint64_t firstKey_;
        uint64_t offset_;
        uint64_t postings_;
        uint64_t positions_;
    };
    static_assert(sizeof(SegmentMeta) == 24 && sizeof(DictionaryGroup) == 32);

    enum class RecordKind : uint32_t { Checkpoint = 1, Delta = 2, Compact = 3, SwitchBase = 4, SwitchCatalog = 5, Run = 6 };
    inline constexpr uint64_t JournalRunFileBit = uint64_t{1} << 63;
    inline constexpr std::string_view RecordMagic = "HCINDEXJ";
    // 레코드 머리 뒤에 payload와 0 패딩이 온다. CRC32C는 CRC 필드를 0으로 둔 머리와 payload를 검사한다.
    // 길이는 패딩을 빼고 기록하며, 알 수 없는 종류나 버전은 유효한 레코드로 재생하지 않는다.
    struct RecordHeader
    {
        char magic_[8];
        uint32_t version_;
        RecordKind kind_;
        uint64_t payloadBytes_;
        uint64_t generation_;
        uint64_t sequence_;
        uint64_t usn_;
        uint32_t crc32c_;
        uint32_t tokenizerVersion_;
        uint64_t journalId_;
    };
    static_assert(sizeof(RecordHeader) == RecordAlignment);

    struct JournalRun
    {
        uint64_t file_, bytes_, weight_, written_, journalId_, usn_;
        uint32_t first_, count_, headerCrc_, reserved_;
    };
    static_assert(sizeof(JournalRun) == 64);
}
