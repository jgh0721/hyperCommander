#pragma once
#include "runtime/session.hpp"
#include <QSet>

namespace hc::compare
{
    struct SheetComparison
    {
        QStringList names_;
        QList<QStringList> rows_;
        QSet<QPair<int, int>> changed_;
        int moved_ = 0, invalid_ = 0, multiline_ = 0;
    };
    SheetComparison CompareSheet(const std::array<QByteArray, 2>& Text, QChar Delimiter, bool Header, int Key);
    QByteArray UnifiedPatch(const std::array<QByteArray, 2>& Text, const std::vector<PairChange>& Changes);
    QJsonObject CaptureReviewSnapshot(const DirectorySnapshot& Root, const DirectoryPolicy& Policy, const Budget& Limits);
    QString CompareReviewSnapshots(const QJsonObject& A, const QJsonObject& B);
    QByteArray OfflineReport(const Result& Comparison, int Pair);
}
