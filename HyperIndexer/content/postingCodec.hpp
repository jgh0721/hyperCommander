#pragma once

/// 모듈
#include "contentQuery.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QByteArrayView>

namespace hc::index::content
{
    void AppendVarint(QByteArray& Bytes, uint64_t Value);
    bool ReadVarint(const char*& Data, const char* End, uint64_t& Value);

    struct EncodedPostings
    {
        QByteArray bytes_;
        bool bitmap_ = false;
    };

    // 문서 번호열, 각 행의 u16 마스크, 128행마다 건너뛰기 항목을 차례로 둔다.
    std::optional<EncodedPostings> EncodePostings(std::span<const Posting> Rows, DocumentId Documents);
    bool DecodePostings(QByteArrayView Bytes, DocumentId Count, DocumentId Documents, bool Bitmap, Postings& Output);
    std::optional<uint32_t> PostingOrdinal(QByteArrayView Bytes, DocumentId Count, DocumentId Documents, bool Bitmap, DocumentId Want);

    // 문서마다 위치 개수 + 차분 위치를 쓰고 끝에 128행 단위의 오프셋 표를 붙인다.
    class PositionWriter
    {
    public:
        void Append(std::span<const uint32_t> Positions);
        QByteArray Finish();
    private:
        QByteArray bytes_;
        QByteArray skips_;
        uint32_t rows_ = 0;
    };
    bool DecodePositions(QByteArrayView Bytes, uint32_t Count, uint32_t Ordinal, std::vector<uint32_t>& Output);
    bool VisitEncodedPositionRows(QByteArrayView Bytes, uint32_t Count, const std::function<bool(uint32_t, QByteArrayView)>& Visit);
}
