#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "git/core/gitLocation.hpp"
#include "git/core/gitWindowsPath.hpp"

/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git
{
    inline std::optional<operations::ItemOutcome> Skipped(const storage::EntrySnapshot& Entry)
    {
        if (Entry.id_.providerId_.value_ != "git" || !Entry.locator_.root_.starts_with("git://")) return {};
        const auto Kind = Entry.hints_.find("git.kind");
        const auto Bad = Entry.hints_.find("git.copyError");
        const bool Module = Kind != Entry.hints_.end() && Kind->second == "submodule";
        if (!Module && Bad == Entry.hints_.end() && WindowsPath(QByteArray::fromStdString(Entry.name_))) return {};
        const auto Reason = Module ? code::Submodule : Bad == Entry.hints_.end() ? "windows-name-invalid" : Bad->second;
        return operations::ItemOutcome{Entry.locator_.root_, operations::ItemOutcome::Status::Skipped,
            storage::Error{storage::ErrorCategory::Unsupported, Reason}, false, false, Entry};
    }

    // 달라진 파일은 선택한 커밋의 반대쪽에서 올 수도 있다. 원본 주소를 검증하고 실제 경로를 보존한다.
    inline bool InSelection(const storage::EntrySnapshot& Entry, const storage::Locator& Root)
    {
        const auto At = ParseLocation(Entry.locator_);
        const auto Folder = ParseLocation(Root);
        return At && Folder && At->repository_ == Folder->repository_ && Entry.id_.key_ == Entry.locator_.root_ &&
            Entry.locator_.nesting_.empty() && (Entry.hints_.contains("git.path") || ParentOf(*At) == Folder);
    }

    inline QByteArray RelativePath(const storage::EntrySnapshot& Entry)
    {
        // 압축 계획은 git.exe나 저장소에 접근하지 않고 검증된 상대 경로만 받는다.
        const auto Raw = Entry.hints_.find("git.relative");
        if (Entry.id_.providerId_.value_ == "git" && Raw != Entry.hints_.end() && !Entry.hints_.contains("git.gather")) {
            const auto Path = QByteArray::fromStdString(Raw->second);
            if (WindowsPath(Path)) return Path;
        }
        return QByteArray::fromStdString(Entry.name_);
    }
}
