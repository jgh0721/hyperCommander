#pragma once
#include <QJsonObject>
#include <QJsonArray>

namespace hc::index
{
    inline constexpr int DefaultIdleTimeoutMs = 30000;
    inline const QString DefaultCompatibilityInstance = QStringLiteral("1.5a");
    inline QJsonObject DefaultIndexerConfig()
    {
        return {{"schema", 1}, {"volumes", QJsonObject{{"auto", true}, {"removable", true}, {"include", QJsonArray{}}, {"exclude", QJsonArray{}}}},
            {"exclude", QJsonArray{"System Volume Information", "$RECYCLE.BIN"}}, {"hiddenAndSystem", true},
            {"tracking", QJsonObject{{"ntfsWait", true}, {"refsActiveMs", 250}, {"refsIdleMs", 2000}}},
            {"merge", QJsonObject{{"deltaEntries", 100000}}}, {"initialPriority", "low"}, {"threads", 0},
            {"content", QJsonObject{{"enabled", false}, {"roots", QJsonArray{}}, {"exclude", QJsonArray{".git", "_build", "node_modules"}},
                {"maxFileKb", 512}, {"text", true}, {"office", false}, {"tokenizer", "hcko1"}}},
            {"compatibility", QJsonObject{{"sdk2", false}, {"sdk3", false}, {"instance", DefaultCompatibilityInstance}}}, {"log", QJsonObject{{"level", "normal"}}}};
    }
}
