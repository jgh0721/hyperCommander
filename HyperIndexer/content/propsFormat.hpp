#pragma once
#include "collect/directoryCollector.hpp"
#include <QByteArrayView>

namespace hc::index::content::props
{
    // SegmentMeta v2 안의 독립된 props v1. 키는 이름 색인과 같은 128비트 원시 값.
    // 허용 목록 밖의 키는 저장하지 않는다. 조회 응답에서 '저장 대상 아님'과 '값 없음'을 구분해
    // 해당 키를 쓰는 검색과 열은 사용자별 meta.db 또는 직접 읽기로 넘긴다. 권한 거부는 우회하지 않는다.
    inline constexpr quint32 SegmentVersion = 2;
    inline constexpr quint32 Version = 1;
    inline constexpr quint32 MaxRecord = 900 * 1024;

    struct Header
    {
        quint32 magic_ = 0x50504348, version_ = Version; // HCPP
        quint64 count_ = 0;
    };

    // 정렬된 목차 + 레코드별 LZ4 블록. 길이가 모두 0이면 삭제.
    struct Entry
    {
        FileKey key_{};
        quint64 offset_ = 0;
        quint32 packed_ = 0, raw_ = 0;
    };
    static_assert(sizeof(Header) == 16 && sizeof(Entry) == 32);
}
