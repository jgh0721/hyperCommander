#pragma once
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"

namespace hc::media
{
class InputPin final
{
  public:
    explicit InputPin(const QString &Path, bool LockContent = false)
    {
        const auto Native = hc::storage::native::FilePath(Path).toStdWString();
        handle_ = CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES,
                              LockContent ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        BY_HANDLE_FILE_INFORMATION Info{};
        if (handle_ != INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle_, &Info))
        {
            revision_ = QString::fromStdString(hc::storage::native::HandleRevision(handle_, Info, Native).token_);
            if (Info.nFileIndexHigh || Info.nFileIndexLow)
                identity_ = QString::fromStdString(hc::storage::native::PersistentIdentity(handle_, Info));
        }
    }
    InputPin(const InputPin &) = delete;
    InputPin &operator=(const InputPin &) = delete;
    ~InputPin()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    const QString &Revision() const
    {
        return revision_;
    }
    const QString &Identity() const
    {
        return identity_;
    }

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    QString revision_, identity_;
};
} // namespace hc::media
