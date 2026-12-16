#pragma once
#include "companionPlanner.hpp"
#include "UniqueLibs/batchRenameJournal.hpp"

namespace hc::meta
{
    storage::Result<operations::PreparedJob> prepareCompanions(operations::FileOperationRequest Request,
        const std::vector<operations::OperationSource>& Sources, const CompanionPlan& Plan,
        CompanionConflict Policy, const storage::OperationContext& Context, const QString& RenameDirectory = {});
    storage::Result<QList<filetools::RenameRow>> companionRows(const CompanionPlan& Plan,
        const QList<filetools::RenameRow>& Originals);
}
