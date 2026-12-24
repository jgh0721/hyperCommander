#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <optional>

namespace hc::comic
{
    inline constexpr auto InfoFileName = "ComicInfo.xml";
    // Elements of ComicInfo 2.1, in the order of its schema (an xs:sequence).
    enum class Field
    {
        Title, Series, Number, Count, Volume, AlternateSeries, AlternateNumber, AlternateCount, Summary, Notes,
        Year, Month, Day, Writer, Penciller, Inker, Colorist, Letterer, CoverArtist, Editor, Translator,
        Publisher, Imprint, Genre, Tags, Web, PageCount, LanguageISO, Format, BlackAndWhite, Manga,
        Characters, Teams, Locations, ScanInformation, StoryArc, StoryArcNumber, SeriesGroup, AgeRating,
        Pages, CommunityRating, MainCharacterOrTeam, Review, GTIN, FieldCount
    };
    QString FieldName(Field Id);
    std::optional<Field> FieldFromName(QStringView Name);

    struct Page
    {
        int image_ = 0;
        // Empty: Story, the schema default. The type can list several values.
        QString type_;
        bool doublePage_ = false;
        qint64 imageSize_ = 0;
        QString key_, bookmark_;
        int width_ = 0, height_ = 0;
        QList<QPair<QString, QString>> other_;
        bool operator==(const Page&) const = default;
    };
    struct ParseFailure
    {
        QString code_, message_;
        qint64 line_ = 0, column_ = 0;
    };
    struct FieldIssue
    {
        Field field_;
        QString code_;
        bool operator==(const FieldIssue&) const = default;
    };

    // A ComicInfo.xml document. An edit touches only its own element: unknown
    // elements, comments, attributes and the element order stay as they were read.
    class ComicInfo final
    {
    public:
        static std::optional<ComicInfo> Parse(const QByteArray& Bytes, ParseFailure* Failure = nullptr);
        // UTF-8 without a BOM. Elements without a value are left out.
        QByteArray ToXml() const;

        QString Value(Field Id) const;
        // An empty value removes the element. Characters XML cannot hold are dropped.
        void Set(Field Id, const QString& Value);
        // Numbers below zero mean "not set" in the schema.
        std::optional<int> Integer(Field Id) const;
        void SetInteger(Field Id, std::optional<int> Value);
        QStringList ListOf(Field Id) const;
        void SetList(Field Id, const QStringList& Values);
        QList<Page> Pages() const { return pages_; }
        void SetPages(QList<Page> Pages);

        bool IsEmpty() const;
        QList<Field> Fields() const;
        // Elements HyperCommander does not edit, by name.
        QStringList UnknownElements() const;
        // Values the 2.1 schema does not allow. Such a document can still be saved.
        QList<FieldIssue> Validate() const;
        // Fields whose value differs, Pages included.
        QList<Field> Changed(const ComicInfo& Before) const;

    private:
        struct Node
        {
            // Without a field, text_ holds the serialized node as it was read.
            std::optional<Field> field_;
            QString name_, attributes_, text_;
        };
        qsizetype find(Field Id) const;
        qsizetype insertionPoint(Field Id) const;
        void removeAll(Field Id);

        QString rootAttributes_, prolog_, epilog_;
        QList<Node> nodes_;
        QList<Page> pages_;
        // Attributes and children of Pages other than Page.
        QString pagesOther_;
    };

    // Allowed values of the enumerated elements, in the order of the schema.
    QStringList AgeRatings();
    QStringList MangaValues();
    QStringList PageTypes();
    // Korean age limits: 0, 12, 15 and 19 (18).
    QString AgeRatingFor(int MinimumAge);
    // EAN-8, UPC-A, EAN-13 or ISBN-10 with a correct check digit, digits only.
    std::optional<QString> NormalizedGtin(const QString& Text);
    // Book descriptions of the services contain HTML; line breaks stay.
    QString PlainText(const QString& Html);
}
