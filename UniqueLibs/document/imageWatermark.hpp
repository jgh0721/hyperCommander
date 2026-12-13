#pragma once

#include <QImage>
#include <QJsonObject>
#include <QSet>
#include <stop_token>

namespace hc::document::watermark
{
struct Pattern
{
    QString id_, name_;
    QRect area_, protect_;
    QSize canvas_;
    QImage reference_;
    int strength_ = 90;
    bool allowed_ = false;
    QRect Map(const QRect &Rect, QSize Size) const;
    QJsonObject Encode() const;
    static Pattern Decode(const QJsonObject &Data);
};

struct Target
{
    int page_ = -1;
    quint64 generation_ = 0;
    QString key_;
    QRect crop_;
    QPoint source_;
};

struct Decision
{
    bool safe_ = false;
    QString reason_;
    int score_ = 0;
};

QPoint SourcePoint(QRectF Placement, QRect Crop, QPointF Point);
Pattern Sample(const QImage &Image, QRect Area);
Pattern Discover(const QList<QImage> &Samples, std::stop_token Stop = {});
Decision Check(const QImage &Image, const Pattern &Rule);
QImage Display(const QImage &Image, const Pattern &Rule, std::stop_token Stop = {});

// Compare the revision under the file lock so that another reader's exclusions cannot be lost.
bool Read(const QString &Path, QJsonObject &Data);
bool Write(const QString &Path, const QJsonObject &Previous, const QJsonObject &Next);
}
