#pragma once
#include "recycleBin.hpp"
#include "commonLibs/columns/builtInColumns.hpp"

namespace hc::recycle
{
    // 휴지통 항목의 원래 위치 · 지운 날짜 · 폴더 크기를 열 값으로 옮긴다. 다른 항목은 바꾸지 않는다.
    inline void FillColumns(hc::columns::FileSnapshot& File, const hc::storage::EntrySnapshot& Entry)
    {
        if (const auto Deleted = DeletedUtcMs(Entry)) File.deleted_ = QDateTime::fromMSecsSinceEpoch(*Deleted);
        if (const auto Path = OriginalPath(Entry); !Path.isEmpty()) File.originalFolder_ = ParentFolder(Path);
        if (const auto It = Entry.hints_.find(OwnerHint); It != Entry.hints_.end()) File.deletedBy_ = QString::fromStdString(It->second);
        // 지운 폴더의 크기는 $I 에 적혀 있다. 폴더 크기를 따로 계산했으면 그 값을 쓴다.
        if (File.directory_ && !File.size_) File.size_ = RecordedSize(Entry);
    }
}
