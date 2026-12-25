#pragma once

/// 모듈
#include "approval.hpp"

namespace hc::remote::admin
{
// Only identities/revisions that A did not already know may be filled in by
// B's inspection. All path components, root slots, options and bytes are fixed.
inline bool Matches(const Challenge& Value, Job Expected, const QByteArray& A, const QByteArray& B,
    qint64 Generation, const QByteArray& Key)
{
    const auto& C = Value.context_;
    if (A != C.a_ || B != C.b_ || Generation != C.generation_ || Key != C.key_
        || Expected.items_.size() != Value.job_.items_.size() || Expected.EncodeJob().isEmpty()) return false;
    for (qsizetype Index = 0; Index < Expected.items_.size(); ++Index) {
        auto& I = Expected.items_[Index];
        const auto& V = Value.job_.items_[Index];
        if (I.sourceId_.isEmpty()) I.sourceId_ = V.sourceId_;
        if (I.sourceRevision_.isEmpty()) I.sourceRevision_ = V.sourceRevision_;
        if (I.targetId_.isEmpty()) I.targetId_ = V.targetId_;
        if (I.targetRevision_.isEmpty()) I.targetRevision_ = V.targetRevision_;
    }
    return Expected == Value.job_;
}
}
