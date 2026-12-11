#pragma once

/// 모듈
#include "content/contentQuery.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArrayView>
#include <QStringList>
#include <QStringView>
#include <functional>
#include <optional>
#include <vector>

namespace hc::index::content::bench
{
    using Rows = std::vector<quint32>;
    using Answers = std::vector<Rows>;
    using Document = std::function<bool(quint32, QByteArrayView, quint64, QByteArrayView)>;

    struct Corpus
    {
        QStringList documents_;
        QStringList queries_;
        Answers expected_;
    };

    std::optional<Corpus> LoadCorpus();
    std::optional<QStringList> LoadQueries();
    QString OracleNormalize(QStringView Text);
    Answers Oracle(const QStringList& Queries, const QStringList& Documents, ContentBoundary Boundary = ContentBoundary::None);
    std::optional<Answers> PackOracle(const QString& Directory, const QStringList& Queries,
        ContentBoundary Boundary = ContentBoundary::None);
    bool ReadPack(const QString& Directory, const Document& Visit);
    bool ReadOrderedPack(const QString& Directory, const Document& Visit);
}
