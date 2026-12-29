#pragma once

#include <QHash>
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
    int transmission_ = 0; // White minus black in a constant-opacity overlay, 0 for ordinary templates.
    bool allowed_ = false;
    bool ungas_ = false;
    bool toon_ = false;
    bool badge_ = false;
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
using SourceSizes = QHash<qint64, QSize>;
Pattern LearnLettering(const QList<QImage> &Samples, const SourceSizes &Sizes = {});
// 이 장에 찍힌 내장 문구. 한 장만 보므로 되풀이되는 문구인지는 부르는 쪽에서 확인한다.
// Certain 이면 지워 보아 매끄러워지는 것까지 확인하므로 한 장만 보고도 지울 수 있다.
Pattern FindFooter(const QImage &Image, bool Certain = false);
bool HasBadgeBands(const QImage &Image);
Pattern LearnStamp(const QList<QImage> &Samples, std::stop_token Stop = {});
Pattern Discover(const QList<QImage> &Samples, std::stop_token Stop = {});
Decision Check(const QImage &Image, const Pattern &Rule, QSize Original = {});
QImage Display(const QImage &Image, const Pattern &Rule, std::stop_token Stop = {}, QSize Original = {});

// Compare the revision under the file lock so that another reader's exclusions cannot be lost.
bool Read(const QString &Path, QJsonObject &Data, bool Marks = false);
bool Write(const QString &Path, const QJsonObject &Previous, const QJsonObject &Next, bool Marks = false);
}
