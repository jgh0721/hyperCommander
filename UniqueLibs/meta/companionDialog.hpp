#pragma once
#include "companionJob.hpp"

class QWidget;
namespace hc::meta
{
    enum class CompanionChoice { Include, Omit, Cancel };
    CompanionChoice confirmCompanions(QWidget* Parent,CompanionPlan& Plan,operations::FileOperation Op,
        bool Permanent,CompanionConflict& Policy, bool FixedPolicy=false);
    storage::Result<operations::PreparedJob> prepareWithCompanions(QWidget* Parent,
        const operations::FileOperationRequest& Request,const storage::OperationContext& Context,int& Count);
    bool expandRename(QWidget* Parent,QList<filetools::RenameRow>& Rows);
}
