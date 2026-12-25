#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/storage/write.hpp"

namespace hc::compare
{
    struct Budget;
    struct Snapshot;

    // Keep canonical URIs separate from display names and Windows paths.
    bool RemotePath(const QString &Path);
    QString ComparePath(const QString &Path, const QString &Base = {});
    QString CompareKey(const QString &Path);
    // Use the connection codec only for SFTP name components. PC and archive names are UTF-8.
    QByteArray CompareCharset(const QString &Path);
    QString CompareDisplay(const QString &Path);
    QString CompareChild(const QString &Parent, const QString &Relative);
    QString CompareParent(const QString &Path);
    storage::Locator CompareLocation(const QString &Path);

    // One broker client per process. Route construction performs no network I/O.
    void InitializeCompareStorage(QString Directory);
    std::shared_ptr<remote::Client> CompareClient();
    remote::Endpoint CompareEndpoint(const storage::Locator &At);
    std::shared_ptr<storage::IStorageProvider> CompareReader(const storage::Locator &At);
    std::shared_ptr<storage::IWritableStorage> CompareWriter(const storage::Locator &At,
        std::optional<remote::SaveBaseline> Original = {});
    std::optional<storage::EntrySnapshot> CompareInspect(const QString &Path, const Budget &Limits);
    // Remote BeginWrite carries the open-time digest. BeginCopy does not.
    storage::Result<storage::WriteReceipt> SaveCompareBytes(storage::IWritableStorage &Writer,
        storage::Locator At, storage::DestinationExpectation Expected, std::span<const std::byte> Bytes,
        storage::OperationContext Context);
    void ObserveRemote(Snapshot &Source);
    std::optional<remote::SaveBaseline> CompareBaseline(const Snapshot &Source);
    QJsonObject CompareProfiles();
    QString CompareConnectionName(const QString &Path);
    QString CompareRemoteError(const QString &Code);
}
