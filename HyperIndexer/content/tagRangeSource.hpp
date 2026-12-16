#pragma once
#include "extract.hpp"
#include "commonLibs/meta/metaTypes.hpp"
#include <QtCore/qt_windows.h>
#include <QDeadlineTimer>

namespace hc::index::content
{
    inline constexpr quint32 HcxwVersion = 2;
    inline constexpr int RangeBytes = 65536;
    inline constexpr int MaxRanges = 4096;

    // 한 번의 추출에만 유효하다. 읽을 수 있는 파일은 감독의 지역 객체가 정한다.
    class TagRangeSource
    {
    public:
        explicit TagRangeSource(const QString& Path);
        ~TagRangeSource();
        TagRangeSource(const TagRangeSource&) = delete;
        TagRangeSource& operator=(const TagRangeSource&) = delete;
        bool Valid() const { return file_ != INVALID_HANDLE_VALUE; }
        bool Unchanged() const;
        const meta::FileKey& Key() const { return key_; }
        qint64 Bytes() const { return bytes_; }
        int Requests() const { return requests_; }
        ExtractFailure Read(qint64 Offset, qint64 Length, char* Buffer, DWORD& Done,
            const std::atomic_bool& Cancel, QDeadlineTimer Deadline);

    private:
        HANDLE file_ = INVALID_HANDLE_VALUE;
        HANDLE event_ = nullptr;
        meta::FileKey key_;
        qint64 bytes_ = 0;
        int requests_ = 0;
    };

    // HCXW v2. 요청과 응답은 같은 이벤트 쌍을 번갈아 사용한다.
    struct RangeFrame
    {
        qint64 size_, offset_, length_;
        quint32 sequence_, returned_, request_, ack_;
    };

    ExtractOutcome ReadWorkerTags(QByteArrayView Extension, quint32 Id, RangeFrame& Frame, char* Block,
        HANDLE Request, HANDLE Response, bool TestHooks);
}
