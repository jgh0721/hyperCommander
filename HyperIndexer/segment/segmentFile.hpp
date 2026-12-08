#pragma once

#include <QByteArrayView>
#include <QFile>
#include <QHash>
#include <QList>

namespace hc::index
{
    struct SegmentSection
    {
        QByteArray name_;
        QByteArrayView data_;
    };

    class SegmentFile
    {
    public:
        bool Open(const QString& Path);
        QByteArrayView Section(const QByteArray& Name) const { return sections_.value(Name); }
        bool Contains(const QByteArray& Name) const { return sections_.contains(Name); }
        static bool Write(const QString& Path, const QList<SegmentSection>& Sections);
    private:
        QFile file_;
        uchar* mapping_ = nullptr;
        QHash<QByteArray, QByteArrayView> sections_;
    };
}
