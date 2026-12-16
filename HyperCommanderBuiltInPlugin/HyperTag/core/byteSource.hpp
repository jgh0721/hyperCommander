#pragma once

#include "api.h"
#include <QtCore/qtypes.h>

namespace hc::tag
{
    // C++ stays inside the module. Short reads are valid, 0 = EOF, -1 = LastError().
    // Reject negative/overflowing ranges, check cancellation, deadline and total
    // read budget on every call. The caller owns the destination buffer.
    class IByteSource
    {
    public:
        virtual ~IByteSource() = default;
        virtual qint64 Size() const = 0;
        virtual qint64 ReadAt(qint64 Offset, char* Buffer, qint64 Length) = 0;
        virtual int LastError() const = 0;
    };

    inline bool Compatible(const HcTagSource* Source)
    {
        return Source && Source->size >= sizeof(HcTagSource) && Source->version == HC_TAG_ABI_VERSION
            && Source->length && Source->readAt && Source->lastError && Source->cancelled;
    }
    inline bool Compatible(const HcTagApi* Api)
    {
        return Api && Api->size >= sizeof(HcTagApi) && Api->version == HC_TAG_ABI_VERSION
            && Api->probe && Api->read && Api->writeCopy && Api->describe && Api->free;
    }
}
