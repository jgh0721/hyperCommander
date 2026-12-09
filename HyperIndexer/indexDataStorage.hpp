#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QString>
#include <functional>

namespace hc::index
{
    struct DataMoveResult {
        QString path_;
        quint32 error_ = 0;
        int remainingFiles_ = 0;
        bool restart_ = false;
        quint32 restartError_ = 0;
    };

    QString UserDataDirectory();
    DataMoveResult RelocateUserData(const QString& Parent);
    DataMoveResult RelocateServiceData(const QString& Parent, const QString& InstallRoot);

    // The caller must stop its writer before copying and publish the new location before old files are removed.
    DataMoveResult MoveIndexData(const QString& Source, const QString& Parent,
        const std::function<quint32(const QString&)>& Publish,
        const std::function<bool(const QString&)>& CreatePrivate = {});
}
