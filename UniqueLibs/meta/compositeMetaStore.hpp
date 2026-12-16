#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "commonLibs/meta/metaStore.hpp"

namespace hc::meta
{
    // A miss is returned to Service's bounded, cancellable tag host batch.
    class CompositeMetaStore final : public IMetaStore
    {
    public:
        CompositeMetaStore(IMetaStore& Local, QString Database, QString Pipe, bool MemoryOnly = false);
        QList<ReadResult> ReadBatch(const QList<FileKey>& Keys, const FieldScope& Scope, CancelToken Cancel) override;
        QList<ReadResult> ReadFolder(const QString& Dir, CancelToken Cancel) override;
        StoreResult Put(const ReadResult& Result) override { return local_.Put(Result); }
        StoreResult Move(const FileKey& From, const FileKey& To) override { return local_.Move(From, To); }
        StoreResult Invalidate(const FileKey& Key) override { return local_.Invalidate(Key); }

        static void Written(const QString& Database, const ReadResult& Verified);
        static void Forget(const QString& Database);
    private:
        IMetaStore& local_;
        QString database_, pipe_;
        bool memoryOnly_;
    };
}
