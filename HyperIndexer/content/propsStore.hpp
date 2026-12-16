#pragma once
#include "propsFormat.hpp"
#include "commonLibs/meta/metaTypes.hpp"
#include <QJsonObject>
#include <QIODevice>
#include <QMap>
#include <atomic>
#include <span>

namespace hc::index::content::props
{
    struct Record
    {
        meta::FileKey file_;
        QMap<QString, int> providers_;
        QHash<QString, QList<meta::TagValue>> fields_;
        bool truncated_ = false;
    };

    // 경로는 저장하지 않는다. 조회 시 별도로 현재 이름과 권한을 확인해야 한다.
    std::optional<Record> Project(const meta::FileKey& File, const QJsonObject& Reply);
    bool Stored(const QString& Field);
    QByteArray Encode(const Record& Item);
    std::optional<Record> Decode(QByteArrayView Bytes);
    bool Validate(QByteArrayView Section);
    std::optional<QByteArray> Lookup(QByteArrayView Section, FileKey Key);
    bool Write(QIODevice& Output, const QMap<FileKey, QByteArray>& Rows);
    bool Merge(QIODevice& Output, std::span<const QByteArrayView> OldestFirst, bool Base, const std::atomic_bool* Cancel);
}
