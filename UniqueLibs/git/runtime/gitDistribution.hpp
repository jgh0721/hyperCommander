#pragma once

/// 모듈
#include "gitRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git::runtime
{
    struct Distribution
    {
        RuntimePart         part_;
        const char*         executable_;
        const char*         versionOutput_;
        qint64              installedBytes_;
        int                 files_;
    };

    // GitHub 릴리스의 크기·SHA-256과 실제 파일을 대조한다. LFS는 sha256sums.asc도 대조한다.
    inline constexpr Distribution MinGit{
        { "Git for Windows", "2.56.1", "MinGit-2.56.1.2-64-bit.zip",
          "https://github.com/git-for-windows/git/releases/download/v2.56.1.windows.2/MinGit-2.56.1.2-64-bit.zip",
          52686313, "e9a9cad9be796c049d2bf709aadb728d85615011675b8e0c67548bda66f30d28" },
        "cmd/git.exe", "git version 2.56.1.windows.2", 128228921, 332
    };
    inline constexpr Distribution Lfs{
        { "Git LFS", "3.8.1", "git-lfs-windows-amd64-v3.8.1.zip",
          "https://github.com/git-lfs/git-lfs/releases/download/v3.8.1/git-lfs-windows-amd64-v3.8.1.zip",
          5870805, "5bb771c12b3dacc535e912d0270a010c209d4da2e63819c5918e3547c2defed9" },
        "git-lfs-3.8.1/git-lfs.exe", "git-lfs/3.8.1 ", 15320675, 75
    };
    const Distribution& Package( Part Which );
}
