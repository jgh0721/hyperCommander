#pragma once
#include "workerHost.hpp"
#include <QJsonObject>
#include <QString>
namespace hc::compare
{
    struct Request;
    struct Result;
    struct Snapshot;
    inline constexpr qsizetype imageInputLimit = 16 * 1024 * 1024;
    inline constexpr int imageDimensionLimit = 8192;
    inline constexpr int imagePixelLimit = 16 * 1024 * 1024;
    inline constexpr int imageRasterLimit = 4 * 1024 * 1024;
    bool TryExtensionComparison(const Request& Input, Result& Value, const Budget& Limits, bool Save = false);
    QJsonObject ProbeExtension(const QString& Format, const Snapshot& Input, const Budget& Limits);
    QJsonObject ImageWorkerRequest(const QJsonObject& Payload, const WorkerProgress& Progress = {});
}
