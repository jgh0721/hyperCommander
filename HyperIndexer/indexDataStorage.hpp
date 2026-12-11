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

    // 데이터 폴더에서 색인기가 소유하는 파일인가(옮기기·정리 대상). 이름 색인(.hcix·.hcj), 본문 색인 v2(.hcci·.hccj와 병합·전환
    // 임시 파일, content-state.json), v1 content.db와 그 저널, 로그.
    bool IndexDataFile(const QString& Name);
    QString UserDataDirectory();
    DataMoveResult RelocateUserData(const QString& Parent);
    DataMoveResult RelocateServiceData(const QString& Parent, const QString& InstallRoot);

    // The caller must stop its writer before copying and publish the new location before old files are removed.
    DataMoveResult MoveIndexData(const QString& Source, const QString& Parent,
        const std::function<quint32(const QString&)>& Publish,
        const std::function<bool(const QString&)>& CreatePrivate = {});
}
