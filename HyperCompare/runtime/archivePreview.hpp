#pragma once
#include "workerHost.hpp"
#include <QJsonArray>

namespace hc::compare
{
    inline QJsonObject ArchiveComparisonRow(const QJsonObject& Left, const QJsonObject& Right)
    {
        const auto state = Left.isEmpty() ? "RightOnly" : Right.isEmpty() ? "LeftOnly" :
            Left["directory"] != Right["directory"] ? "TypeChanged" :
            Left["sha256"] == Right["sha256"] && Left["size"] == Right["size"] ? "Equal" : "Changed";
        return {{"path", (Left.isEmpty() ? Right : Left)["path"]}, {"state", state}, {"left", Left}, {"right", Right}};
    }
    class ArchivePreview
    {
    public:
        explicit ArchivePreview(const WorkerProgress& Progress) : progress_(Progress) {}
        void Add(const QJsonObject& Row)
        {
            if (!progress_) return;
            ++compared_;
            if (compared_ <= 4096) rows_.append(QJsonObject{{"path", Row["path"]}, {"state", Row["state"]}});
            if (compared_ == 1 || compared_ % 32 == 0) Flush();
        }
        void Flush()
        {
            if (!progress_ || compared_ == published_) return;
            progress_({{"kind", "archive"}, {"compared", compared_}, {"entries", rows_}});
            rows_ = {};
            published_ = compared_;
        }
    private:
        const WorkerProgress& progress_;
        QJsonArray rows_;
        int compared_ = 0, published_ = 0;
    };
}
