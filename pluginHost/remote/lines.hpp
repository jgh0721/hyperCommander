#pragma once

/// 모듈
#include "quote.hpp"
#include "work.hpp"

namespace hc::remote
{
    // Only count LF bytes in a verified regular file. Keep failures from head
    // visible even in shells without pipefail (wc could otherwise report zero).
    template<class Run, class Verify>
    bool CountViewLines(Work &Task, const QByteArray &Path, Run Execute, Verify Matches)
    {
        const auto &Args = Task.request_.args_;
        const auto Offset = Args.value(3).toInteger(-1);
        const auto Quoted = Quote(Path);
        using E = storage::ErrorCategory;
        if (Offset < 0 || Args.size() != 3 || Quoted.isEmpty())
            Task.Fail("name.invalid", E::InvalidRequest);
        else
        {
            const auto Output = Execute(Interruptible("{ head -c " + QByteArray::number(Offset) + " < " + Quoted +
                                                      " || printf x >&3; } | wc -l")).trimmed();
            bool Valid = false;
            auto Lines = Output.toLongLong(&Valid);
            if (Task.Cancelled())
                Task.Fail("cancel", E::Cancelled);
            else if (!Valid || Lines < 0 || Lines > Offset || QByteArray::number(Lines) != Output)
                Task.Fail("permission.unsupported", E::Unsupported);
            else if (!Matches())
                Task.Fail("save.changed", E::StaleRevision);
            else
                Task.Reply({{1, Lines}});
        }
        return true;
    }
}
