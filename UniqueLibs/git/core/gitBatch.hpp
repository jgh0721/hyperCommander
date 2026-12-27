#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitProcess.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git
{
    class Batch;

    // 한 폴더의 항목을 변환하는 동안만 자식을 공유한다.
    class FilterSession final
    {
        friend class Repository;
        ObjectId commit_;
        QString directory_;
        std::unique_ptr<Batch> batch_;
    };

    class Batch final
    {
    public:
        Batch( Program Git, Invocation Call );
        ~Batch();
        Result<qint64> BlobSize( const ObjectId& Id, const OperationContext& Context );
        Result<storage::Unit> Contents( const ObjectId& Id, const QByteArray& Kind, const OutputSink& Sink, const OperationContext& Context,
                                        const RepoPath& FilterPath = {} );
    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
