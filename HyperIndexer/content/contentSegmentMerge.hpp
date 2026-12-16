#pragma once

/// 모듈
#include "contentSegmentReader.hpp"

namespace hc::index::content
{
    bool MergeContentSegments(QIODevice& Output, qsizetype Alignment, const QString& WorkDirectory,
        std::span<const std::shared_ptr<ContentSegmentReader>> Inputs, const std::function<bool(ContentId)>& Keep,
        std::span<const SegmentStreamSection> Extra, const std::atomic_bool* Cancel = nullptr, bool Base = false);
}
