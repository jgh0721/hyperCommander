#pragma once
#include "commonLibs/plugins/archiveBackend.hpp"
#include <QJsonObject>

namespace hc::plugins
{
    QJsonObject EncodeSevenZipSettings(const SevenZipCreateSettings& Settings);
    storage::Result<SevenZipCreateSettings> DecodeSevenZipSettings(const QJsonObject& Object);
    QJsonObject EncodeContextV2(const storage::OperationContext& Context);
    storage::Result<storage::OperationContext> DecodeContextV2(const QJsonObject& Object);
    QJsonObject EncodeArchiveHeader(const ArchiveHeader& Header);
    storage::Result<ArchiveHeader> DecodeArchiveHeader(const QJsonObject& Object);
    // Listings carry many headers. A batch is a row of compact records of at most this size.
    inline constexpr qsizetype ArchiveRecordLimit = 42 + 2 * 3 * 1024;
    storage::Result<storage::Unit> AppendArchiveRecord(const ArchiveHeader& Header, QByteArray& Out);
    storage::Result<std::vector<ArchiveHeader>> DecodeArchiveRecords(const QByteArray& Bytes);
    QJsonObject EncodeArchiveUpdate(const ArchiveUpdate& Update);
    storage::Result<ArchiveUpdate> DecodeArchiveUpdate(const QJsonObject& Object);
    QJsonObject EncodeContext(const storage::OperationContext& Context, unsigned MaximumMilliseconds = 60000);
    storage::Result<storage::OperationContext> DecodeContext(const QJsonObject& Object);
    storage::Result<std::uint64_t> WireUnsigned(const QJsonValue& Value);
}
