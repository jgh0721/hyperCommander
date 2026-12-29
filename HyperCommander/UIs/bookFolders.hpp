#pragma once

/// 고유 라이브러리
#include "UniqueLibs/books/core/bookTypes.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <algorithm>

namespace hc::books
{
    inline QString FolderKey(const QString& Path)
    {
        return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded();
    }

    inline bool AppendFolders(Settings& Value, const QStringList& Paths)
    {
        const auto Before = Value.folders_.size();
        for (const auto& Path : Paths) {
            const auto Key = FolderKey(Path);
            if (!Path.isEmpty() && std::ranges::none_of(Value.folders_, [&](const Folder& F) { return FolderKey(F.path_) == Key; }))
                Value.folders_.append(Folder{Path});
        }
        return Value.folders_.size() != Before;
    }

    // 열어 둔 동안 들어온 설정은 보존한다. 폴더는 행 번호가 아니라 경로로 맞춘다.
    inline Settings MergeSettings(const Settings& Base, const Settings& Edited, Settings Latest)
    {
        const auto Update = [&](auto Field) {
            if (Base.*Field != Edited.*Field) Latest.*Field = Edited.*Field;
        };
        Update(&Settings::initialView_);
        Update(&Settings::grouped_);
        Update(&Settings::resume_);
        Update(&Settings::newDays_);
        Update(&Settings::direction_);
        Update(&Settings::finishOnLastPage_);
        Update(&Settings::askNext_);

        const auto Find = [](auto& Folders, const Folder& F) {
            return std::ranges::find(Folders, FolderKey(F.path_), [](const Folder& Item) { return FolderKey(Item.path_); });
        };
        Latest.folders_.removeIf([&](const Folder& F) {
            return Find(Base.folders_, F) != Base.folders_.end() && Find(Edited.folders_, F) == Edited.folders_.end();
        });
        for (const auto& F : Edited.folders_) {
            const auto Old = Find(Base.folders_, F);
            const auto Now = Find(Latest.folders_, F);
            if (Old == Base.folders_.end()) {
                if (Now == Latest.folders_.end()) Latest.folders_.append(F);
            } else if (Now != Latest.folders_.end()) {
                const auto Copy = [&](auto Field) { if ((*Old).*Field != F.*Field) (*Now).*Field = F.*Field; };
                Copy(&Folder::path_);
                Copy(&Folder::kinds_);
                Copy(&Folder::recursive_);
                Copy(&Folder::automatic_);
                Copy(&Folder::exclusions_);
            }
        }
        return Latest;
    }
}
