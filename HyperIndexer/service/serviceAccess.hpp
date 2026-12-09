#pragma once
#include <QString>
#include <filesystem>

namespace hc::index::service
{
    // Validates existing local paths without changing ownership or permissions.
    // An empty return value means the complete installation passed inspection.
    QString InstallationFailure(const QString& Root, QString* FailedPath = nullptr);
    // serviceProtection.hpp가 받는 형식의 설치 경로(정규화한 Windows 경로).
    std::filesystem::path NativeInstallRoot(const QString& Root);
    QString ConfiguredDataDirectory();
    QString PrivateDataDirectory();
    bool CheckPrivateDataDirectory(const QString& Path);
    bool CreatePrivateDataDirectory(const QString& Path);
    quint32 StoreDataDirectory(const QString& Path);
}
