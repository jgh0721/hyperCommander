#pragma once
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace hc::index
{
    // 색인 데이터 폴더의 hc-indexd.log에 JSON 한 줄을 덧붙인다. 1 MiB를 넘으면 hc-indexd.log.1로 돌린다.
    inline void AppendIndexLog(const QString& Data, QJsonObject Entry)
    {
        if (Data.isEmpty()) return;
        QFile Log(QDir(Data).filePath("hc-indexd.log"));
        if (Log.size() >= 1024 * 1024) {
            const auto Previous = Log.fileName() + ".1";
            if (QFile::exists(Previous) && !QFile::remove(Previous)) return;
            if (!QFile::rename(Log.fileName(), Previous)) return;
        }
        Entry.insert("time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        if (Log.open(QIODevice::WriteOnly | QIODevice::Append)) Log.write(QJsonDocument(Entry).toJson(QJsonDocument::Compact) + '\n');
    }
}
