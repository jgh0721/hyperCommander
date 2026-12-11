#pragma once

#include <QByteArrayView>
#include <QFile>
#include <QHash>
#include <QList>
#include <functional>
#include <memory>
#include <span>
#include <vector>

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

    struct SegmentStreamSection
    {
        QByteArray name_;
        QIODevice* source_ = nullptr;
        std::function<bool(QIODevice&)> stream_;
    };

    struct SegmentSectionRange
    {
        QByteArray name_;
        quint64 offset_, bytes_;
        quint32 crc_;
    };

    class SegmentMapping
    {
    public:
        struct View
        {
            std::shared_ptr<const void> owner_;
            QByteArrayView bytes_;
        };
        static std::shared_ptr<const SegmentMapping> Open(qintptr FileHandle);
        ~SegmentMapping();
        View Map(quint64 Offset, quint64 Bytes) const;
    private:
        explicit SegmentMapping(void* Mapping) : mapping_(Mapping) {}
        void* mapping_;
    };

    // 읽기 전용 매핑 또는 저널 레코드의 구역을 참조한다. 호출자가 매핑의 수명을 소유한다.
    class SegmentImage
    {
    public:
        bool Open(QByteArrayView Bytes, qsizetype Alignment);
        bool VerifySections() const;
        QByteArrayView Section(const QByteArray& Name) const;
        bool Contains(const QByteArray& Name) const { return sections_.contains(Name); }
    private:
        struct CheckedSection { QByteArrayView data_; quint32 crc_; };
        QHash<QByteArray, CheckedSection> sections_;
    };

    bool WriteSegmentImage(QIODevice& Output, std::span<const SegmentStreamSection> Sections, qsizetype Alignment);
    bool WriteSegmentImage(const QString& Path, std::span<const SegmentStreamSection> Sections, qsizetype Alignment);
    bool VerifySegmentImage(QIODevice& Input, qsizetype Alignment);
    std::vector<SegmentSectionRange> ReadSegmentRanges(QByteArrayView Directory, quint64 Total, qsizetype Alignment);
}
