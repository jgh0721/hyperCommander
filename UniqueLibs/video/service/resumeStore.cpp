#include "stdafx.h"
#include "resumeStore.hpp"
#include "commonLibs/remote/ipc/identity.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    ResumeStore::ResumeStore(const QString &Config) : file_(QDir(Config).filePath("video-resume.json"))
    {
        QFile F(file_);
        if (!F.open(QIODevice::ReadOnly) || F.size() > 131072)
            return;
        for (auto V : QJsonDocument::fromJson(F.readAll()).array())
        {
            auto A = V.toArray();
            if (A.size() == 2 && A[0].toString().size() == 64 && A[1].toInteger() > 0)
                entries_.append(A);
            if (entries_.size() == 500)
                break;
        }
    }
    QString ResumeStore::FileKey(const QString &Path)
    {
        QFileInfo Info(Path);
        if (!Info.isFile())
            return {};
        QJsonArray Id{QDir::cleanPath(Info.absoluteFilePath()).toCaseFolded(), Info.size(),
                      Info.lastModified().toMSecsSinceEpoch()};
        return ipc::Digest(Id);
    }
    qint64 ResumeStore::Lookup(const QString &Key) const
    {
        for (auto V : entries_)
        {
            auto A = V.toArray();
            if (A[0] == Key)
                return A[1].toInteger();
        }
        return -1;
    }
    void ResumeStore::Save(const QString &Key, qint64 PositionMs, qint64 DurationMs)
    {
        if (Key.isEmpty() || DurationMs <= 300000)
            return;
        for (int I = entries_.size() - 1; I >= 0; --I)
            if (entries_[I].toArray()[0] == Key)
                entries_.removeAt(I);
        if (PositionMs > 0 && PositionMs <= DurationMs * .95)
            entries_.prepend(QJsonArray{Key, PositionMs});
        if (entries_.size() > 500)
            entries_.removeLast();
        QSaveFile F(file_);
        auto Bytes = QJsonDocument(entries_).toJson(QJsonDocument::Compact);
        if (F.open(QIODevice::WriteOnly) && F.write(Bytes) == Bytes.size())
            F.commit();
    }
} // namespace hc::video
