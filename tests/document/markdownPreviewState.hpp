#pragma once
#include <QJsonObject>

namespace hc::tests
{
// Only for non-empty Markdown fixtures. A blank document can legitimately have no blocks.
inline bool MarkdownRendered(const QJsonObject &State)
{
    const auto Blocks = State["blocks"].toObject();
    return State["mode"] != "source" && State["error"].toString().isEmpty()
        && State["revision"].toInteger() > 0
        && State["renderedRevision"].toInteger(-1) >= State["revision"].toInteger()
        && Blocks["built"].toInt() + Blocks["reused"].toInt() > 0;
}
} // namespace hc::tests
