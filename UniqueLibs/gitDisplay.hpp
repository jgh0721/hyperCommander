#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "git/core/gitLocation.hpp"
#include "git/core/gitRegistry.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>

namespace hc::ui
{
    inline QString GitRevision(const QString& Label, const git::ObjectId& Commit)
    {
        const auto Short = git::ShortId(Commit);
        return Label.isEmpty() || Label == Short ? Short : QObject::tr("%1 (%2)").arg(Label, Short);
    }

    // 화면의 짧은 이름은 이동 · 다시 시도용 주소로 쓰지 않는다. 옮긴 저장소도 UUID로 다시 찾는다.
    inline QString GitDisplay(const QString& Path)
    {
        if (!Path.startsWith("git://")) return Path;
        const auto At = git::ParseLocation(Path);
        if (!At) return QObject::tr("커밋 폴더");
        auto& Registry = git::RepositoryRegistry::Shared();
        const auto Known = Registry.Find(At->repository_);
        const auto Recent = Registry.Opened(At->repository_, At->commit_);
        const auto Version = GitRevision(Recent ? Recent->label_ : QString{}, At->commit_);
        return (Known ? Known->name_ : QObject::tr("커밋 폴더")) + " @ " + Version +
            (At->path_.isEmpty() ? QString{} : "\\" + QDir::toNativeSeparators(git::DisplayPath(At->path_)));
    }
}
