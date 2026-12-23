#pragma once
#include "commonLibs/storage/nativeTemporaryDirectory.hpp"
#include "commonLibs/storage/writableStorage.hpp"
#include <QStringList>
namespace hc::plugins {
struct ZipxSnapshot {
    QStringList names_;
    QList<QByteArray> identities_;
    uint64_t capacity_ = 0;
};
// A folder for the intermediate files of a set. It is on a local disk if the set
// is on a server and the disk has room; otherwise it is beside the set.
std::unique_ptr<storage::native::TemporaryDirectory> MakeZipxWorkFolder(const QString& Target, const QString& Prefix, uint64_t Bytes);
uint64_t ZipxSetBytes(const QString& Path);
storage::Result<ZipxSnapshot> StageZipxSet(const QString& Path, const QString& Single,
    uint64_t Limit, storage::OperationContext Context);
storage::Result<std::unique_ptr<storage::IWriteSession>> PrepareZipxSet(
    const QString& Single, storage::Locator Target, storage::DestinationExpectation Expected,
    uint64_t Capacity, storage::OperationContext Context, ZipxSnapshot Previous = {});
}
