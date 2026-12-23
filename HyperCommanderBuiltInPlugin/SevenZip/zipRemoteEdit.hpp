#pragma once
#include "commonLibs/storage/writableStorage.hpp"
#include <QString>
namespace hc::plugins {
// One entry of the archive listing, at its ordinal.
struct RemoteZipMember {
    enum class Change { Remove, Keep, Rename };
    std::string name_, target_; // '/' separators, without a trailing one
    uint64_t size_ = 0;
    uint32_t crc_ = 0; // 0 if the listing has none
    bool directory_ = false;
    Change change_ = Change::Remove;
    bool origin_ = false; // a new entry inherits its metadata
};
// Edits a ZIP on a file server. The server copies the members which stay, and
// only new members and the directory cross the network. The checksums of the
// copied members are not verified again.
class IRemoteZipEdit {
public:
    virtual ~IRemoteZipEdit() = default;
    // A small local archive with the metadata of the origins, but no contents.
    virtual storage::Result<storage::Unit> WriteOrigins(const QString& Path, storage::OperationContext Context) = 0;
    // The complete, uncommitted archive. Added is empty or a local ZIP with the
    // new members. No session: the server refused, and nothing was left behind.
    virtual storage::Result<std::unique_ptr<storage::IWriteSession>> Assemble(const QString& Added, storage::IWritableStorage& Writer,
        storage::Locator Target, storage::DestinationExpectation Expected, uint64_t Limit, storage::OperationContext Context) = 0;
};
// Source denies other writers until the edit is destroyed. No edit: this archive
// or this change needs the ordinary path.
storage::Result<std::unique_ptr<IRemoteZipEdit>> OpenRemoteZip(std::shared_ptr<storage::IReadStream> Source, uint64_t Size,
    std::shared_ptr<const storage::ServerCopyKey> Key, std::vector<RemoteZipMember> Members, storage::OperationContext Context);
}
