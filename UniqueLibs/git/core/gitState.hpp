#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitRepository.hpp"
#include "gitInternal.hpp"
#include "gitBatch.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QMutex>
#include <QSet>
#include <QFileInfo>
#include <QHash>

namespace hc::git
{
    struct TreeData
    {
        QList<TreeEntry> items_;
        QHash<QByteArray, int> names_;
    };

    struct Repository::State
    {
        RepositoryInfo info_;
        QString trusted_;
        QMutex lock_;
        QHash<QByteArray, TreeData> trees_;
        QSet<ObjectId> prepared_;
        QHash<ObjectId, Commit> commits_;
        QHash<QByteArray, QList<LastChange>> dates_;
        std::unique_ptr<Batch> batch_;

        Invocation batchCall( const ObjectId& Filters = {} ) const
        {
            // 상시 프로세스의 현재 폴더가 저장소의 이름 변경을 막지 않아야 한다.
            auto Call = call( { "--git-dir=" + info_.gitDirectory_.toUtf8() } );
            // 변환은 사용자가 고른 작업 중에만 유지하고 상대 경로 필터를 작업 폴더에서 실행한다.
            if( Filters.isEmpty() ) Call.directory_ = QFileInfo( info_.program_.path_ ).absolutePath();
            if( !info_.bare_ ) Call.arguments_ << "--work-tree=" + info_.workTree_.toUtf8();
            if( Filters.isEmpty() ) Call.arguments_ << "cat-file" << "--batch-command";
            else {
                Call.arguments_ << "--attr-source=" + Filters << "cat-file" << "--batch" << "--filters" << "-Z";
                Call.automatic_ = false;
            }
            return Call;
        }

        Result<QList<Change>> changes( QByteArrayList Args, bool Stats, bool Work, const OperationContext& Context ) const;
        bool valid( const ObjectId& Id ) const { return Id.size() == info_.idLength_ && hexId( Id ); }
        Invocation call( QByteArrayList Args ) const
        {
            Invocation Call{ std::move( Args ), info_.bare_ ? info_.gitDirectory_ : info_.workTree_ };
            Call.trustedPath_ = trusted_;
            return Call;
        }

        Result<QByteArray> run( QByteArrayList Args, const OperationContext& Context, QList<int> Accepted = { 0 } ) const
        {
            auto Call = call( std::move( Args ) );
            Call.accepted_ = Accepted;
            return RunGit( info_.program_, Call, Context );
        }
    };
}
