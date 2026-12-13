#pragma once
#include "commonLibs/storage/writableStorage.hpp"
#include <QStringList>
namespace hc::plugins {
struct ZipxSnapshot {
    QStringList names_;
    QList<QByteArray> identities_;
    uint64_t capacity_ = 0;
};
storage::Result<ZipxSnapshot> StageZipxSet(const QString& Path, const QString& Single,
    uint64_t Limit, storage::OperationContext Context);
storage::Result<std::unique_ptr<storage::IWriteSession>> PrepareZipxSet(
    const QString& Single, storage::Locator Target, storage::DestinationExpectation Expected,
    uint64_t Capacity, storage::OperationContext Context, ZipxSnapshot Previous = {});
}
