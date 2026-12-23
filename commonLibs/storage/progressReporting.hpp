#pragma once
#include "storage.hpp"

namespace hc::storage
{
    // Every progress report of the returned context also restarts its stall limit.
    inline OperationContext AdvanceOnProgress(OperationContext Context)
    {
        if (!Context.progressClock_) return Context;
        Context.progress_ = [Clock = Context.progressClock_, Observer = std::move(Context.progress_)](std::uint64_t Done) {
            Clock->Advance();
            if (Observer) Observer(Done);
        };
        Context.reportProgress_ = [Clock = Context.progressClock_, Observer = std::move(Context.reportProgress_)](const OperationContext::Progress& Progress) {
            Clock->Advance();
            if (Observer) Observer(Progress);
        };
        return Context;
    }
}
