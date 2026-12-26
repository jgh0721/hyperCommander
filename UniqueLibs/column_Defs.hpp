#pragma once
#include "commonLibs/columns/builtInColumns.hpp"
#include <memory>

// Model indices belong only to this UI binding, never to persisted identities.
struct Column
{
    int Index = 0;
    hc::columns::ColumnDefinition definition_;
    hc::columns::CompiledTemplate compiled_;
};

struct ColumnView
{
    hc::columns::ColumnProfile profile_;
    QVector<Column> VecColumns;
    // 넓은 목록처럼 덧씌운 세트를 묶었으면 원래 세트. 저장과 비교는 이것으로 한다.
    std::shared_ptr<const hc::columns::ColumnProfile> base_;
};

inline ColumnView BindColumnProfile(const hc::columns::ColumnProfile& Profile)
{
    ColumnView View; View.profile_ = Profile;
    // Navigation/editing has one primary name binding at model column zero.
    // User order is visual and UUID based; it does not change file identity.
    for (const auto& Definition : Profile.columns_)
        if (Definition.id_ == Profile.primaryNameId_) View.VecColumns.append({0, Definition, hc::columns::CompileTemplate(Definition.template_)});
    for (const auto& Definition : Profile.columns_)
        if (Definition.id_ != Profile.primaryNameId_) View.VecColumns.append({int(View.VecColumns.size()), Definition, hc::columns::CompileTemplate(Definition.template_)});
    return View;
}
