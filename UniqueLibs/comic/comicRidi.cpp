#include "stdafx.h"
#include "comicRidi.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicInfo.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrlQuery>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicRidi, "hc.comic.ridi")

namespace hc::comic
{
    namespace
    {
        const QString Service = QStringLiteral("리디북스");

        // The numbers of books are texts in one place and numbers in another.
        QString Id(const QJsonValue& Value) { return Value.isDouble() ? QString::number(Value.toInteger()) : Value.toString(); }
        QString NameIn(const QJsonValue& Value) { return Value.isObject() ? Value.toObject()["name"].toString().simplified() : Value.toString().simplified(); }
        QString Address(const QString& Book) { return QStringLiteral("https://ridibooks.com/books/") + Book; }

        QJsonArray Cells(const QJsonObject& Page)
        {
            // The book page and the search page keep the same grid at two places.
            for (const auto& Grid : {Page["sectionProps"].toObject()["gridQuery"].toObject(), Page["gridData"].toObject(), Page["gridQuery"].toObject()})
                if (const auto Cells = Grid["riGrid"].toObject()["grid"].toObject()["cells"].toArray(); !Cells.isEmpty()) return Cells;
            return {};
        }
        QJsonObject Cell(const QJsonArray& Cells, const QString& Name)
        {
            for (const auto& Value : Cells) if (const auto Found = Value.toObject()["cell__" + Name]; Found.isObject()) return Found.toObject();
            return {};
        }
        // "글", "그림", "글/그림", "원작", "번역"; the search tells it in English.
        void Give(FoundBook& Book, const QString& Role, const QStringList& Names)
        {
            const auto Add = [&](QStringList& To) { for (const auto& Name : Names) if (!Name.isEmpty() && !To.contains(Name)) To << Name; };
            const auto As = Role.toLower();
            if (As.contains(QStringLiteral("번역")) || As.contains(QStringLiteral("옮")) || As == QStringLiteral("역") || As.contains("translator")) { Add(Book.translators_); return; }
            if (As.contains(QStringLiteral("감수")) || As.contains(QStringLiteral("편집")) || As.contains(QStringLiteral("출판")) || As.contains("editor")) return;
            const bool Art = As.contains(QStringLiteral("그림")) || As.contains(QStringLiteral("작화")) || As.contains("illustrator"), Both = As.contains(QStringLiteral("만화")) || As.contains("comic");
            if (!Art || Both || As.contains(QStringLiteral("글"))) Add(Book.writers_);
            if (Art || Both) Add(Book.pencillers_);
        }
        QString Genre(const QJsonArray& Categories, bool* Webtoon)
        {
            QStringList Out;
            for (const auto& Value : Categories) {
                const auto One = Value.toObject(); const auto Parent = NameIn(One["parentCategory"]); auto Name = NameIn(One["childCategory"]); if (Name.isEmpty()) Name = NameIn(One["name"]);
                if (Webtoon && (Parent.contains(QStringLiteral("웹툰")) || Name.contains(QStringLiteral("웹툰")))) *Webtoon = true;
                // "만화 e북" and "국내 만화" are shelves, not genres.
                static const QRegularExpression Shelf(QStringLiteral(R"(^(?:국내|해외|일본|기타)?\s*(?:만화|웹툰|e북|단행본|만화\s*e북|웹툰\s*연재|연재)$)"), QRegularExpression::CaseInsensitiveOption);
                if (!Name.isEmpty() && !Shelf.match(Name).hasMatch() && !Out.contains(Name)) Out << Name;
            }
            return Out.join(QStringLiteral(", "));
        }
        bool AdultOnly(const QJsonObject& Object) { return Object["isAdultOnly"].toBool() || Object["is_adult_only"].toBool(); }
        // A series the site calls finished. The flag was only seen in answers of the service.
        bool Finished(const QJsonObject& Series) { const auto Property = Series["property"].toObject(); return Property["is_serial_complete"].toBool() || Property["isSerialComplete"].toBool() || Series["isSerialComplete"].toBool() || Series["isCompleted"].toBool(); }

        // A child with a book number of its own describes another book.
        const QJsonObject LinkedBook(const QJsonArray& Texts, const QString& Book)
        {
            for (const auto& Text : Texts) {
                const auto Json = QJsonDocument::fromJson(Text.toString().toUtf8()); auto List = Json.isArray() ? Json.array() : QJsonArray{Json.object()};
                if (List.size() == 1) if (const auto Graph = List[0].toObject()["@graph"].toArray(); !Graph.isEmpty()) List = Graph;
                for (const auto& Value : List) {
                    const auto One = Value.toObject(); const auto Type = One["@type"];
                    if (Type.toString() != "Book" && !Type.toArray().contains(QJsonValue("Book"))) continue;
                    const auto Address = One["url"].toString() + One["@id"].toString();
                    if (const auto Other = RidiBook(QUrl(One["url"].toString().isEmpty() ? One["@id"].toString() : One["url"].toString())); !Address.isEmpty() && !Other.isEmpty() && Other != Book) continue;
                    return One;
                }
            }
            return {};
        }

        void ReadWork(RidiPage& Out, const QJsonArray& Cells, const QJsonArray& Linked)
        {
            const auto Header = Cell(Cells, QStringLiteral("BookDetailHomeHeader")), Info = Header["information"].toObject(), Series = Info["series"].toObject();
            FoundBook Work; Work.service_ = Service; Work.id_ = Out.id_;
            const auto Title = Info["title"].isObject() ? Info["title"].toObject()["title"].toString(Info["title"].toObject()["main"].toString()) : Info["title"].toString();
            SplitShopTitle(Title, Work); if (Work.title_.isEmpty()) return;
            if (const auto Name = Series["property"].toObject()["title"].toString(Series["title"].toString()); !Name.isEmpty()) { FoundBook Named; SplitShopTitle(Name, Named); if (!Named.series_.isEmpty()) Work.series_ = Named.series_; Work.chapters_ |= Named.chapters_; Work.complete_ |= Named.complete_; }
            Work.genre_ = Genre(Info["category"].toArray(), &Work.webtoon_);
            for (const auto& Value : Info["authorGroups"].toArray()) {
                const auto Group = Value.toObject(); QStringList Names; for (const auto& One : Group["authors"].toArray()) Names << NameIn(One);
                Give(Work, Group["title"].toString(), Names);
            }
            for (const auto& Format : Cell(Cells, QStringLiteral("BookDetailHomeMetadata"))["fileInfo"].toObject()["formats"].toArray()) Work.webtoon_ |= Format.toString().toUpper() == "WEBTOON";
            Work.chapters_ |= Work.webtoon_;
            Work.summary_ = PlainSummary(Cell(Cells, QStringLiteral("BookDetailHomeBookIntroduction"))["introductionHtml"].toString());
            for (const auto& Value : Cell(Cells, QStringLiteral("BookDetailHomeKeywordTab"))["tabInfos"].toArray()) if (const auto Tag = NameIn(Value).remove('#'); !Tag.isEmpty() && !IsSalesTag(Tag) && !Work.tags_.contains(Tag)) Work.tags_ << Tag;
            bool Adult = AdultOnly(Info) || AdultOnly(Header); QString Age = Id(Info["ageLimit"].isUndefined() ? Header["ageLimit"] : Info["ageLimit"]);
            for (const auto& Value : Header["notice"].toObject()["notices"].toArray()) if (const auto Text = Value.toObject()["title"].toString(); Text.contains(QStringLiteral("이용가"))) Age = Text;
            Work.age_ = Age == "0" ? QStringLiteral("Everyone") : AgeRatingOf(Age, Adult);
            const auto Cover = Header["thumbnail"].toObject()["cover"].toObject(); const QUrl Picture(Cover["xxlarge"].toString(Cover["large"].toString()));
            if (Picture.scheme() == "https" && Picture.host().endsWith("ridicdn.net")) Work.cover_ = Picture.toString();
            if (const int Count = Series["openedBookCount"].toInt(); Count > 0) Work.count_ = Count;
            Work.complete_ |= Finished(Series);
            // Data for search engines: of the book of this page only.
            const auto Book = LinkedBook(Linked, Out.id_); Work.publisher_ = NameIn(Book["publisher"].isArray() ? Book["publisher"].toArray().at(0) : Book["publisher"]);
            if (Work.publisher_.isEmpty()) Work.publisher_ = NameIn(Info["publisher"]);
            auto Isbn = Book["isbn"].toString(); if (Isbn.isEmpty()) Isbn = Book["workExample"].toArray().at(0).toObject()["isbn"].toString();
            Work.rating_ = Book["aggregateRating"].toObject()["ratingValue"].toVariant().toDouble();
            auto Own = Work; Own.url_ = Address(Out.id_); Own.date_ = DateOf(Book["datePublished"].toString()); Own.isbn_ = Isbn.remove('-');
            // The page of a series shows its first book: the work has the address of the series.
            const auto Whole = Id(Series["id"]); Work.volume_.reset(); Work.url_ = Address(Whole.isEmpty() ? Out.id_ : Whole); Work.title_ = Work.series_;
            Out.books_ << Work;
            const auto List = Cell(Cells, QStringLiteral("BookDetailHomeEpisodeBookList"))["books"].toArray();
            if (!Own.volume_ && !Own.set_) for (const auto& Value : List) if (Id(Value.toObject()["bookId"]) == Out.id_) { FoundBook Named; SplitShopTitle(Value.toObject()["title"].toString(), Named); Own.volume_ = Named.volume_; Own.title_ = Named.title_; }
            if (Own.volume_ && !Own.set_) Out.books_ << Own;
            for (const auto& Value : List) {
                const auto Item = Value.toObject(); FoundBook One; One.service_ = Service; One.id_ = Id(Item["bookId"]); SplitShopTitle(Item["title"].toString(), One);
                // The introduction of the page is not the one of the other volumes.
                if (One.id_.isEmpty() || One.id_ == Out.id_ || !One.volume_ || One.set_) continue;
                One.series_ = Work.series_; One.chapters_ = Work.chapters_; One.writers_ = Work.writers_; One.pencillers_ = Work.pencillers_; One.url_ = Address(One.id_); Out.books_ << One;
            }
            Out.kind_ = RidiPage::Kind::Work;
        }
        void ReadSearch(RidiPage& Out, const QJsonObject& List)
        {
            Out.kind_ = RidiPage::Kind::Search;
            for (const auto& Value : List["books"].toArray()) {
                const auto Item = Value.toObject(); FoundBook Book; Book.service_ = Service; Book.id_ = Id(Item["id"].isUndefined() ? Item["bookId"] : Item["id"]); if (Book.id_.isEmpty()) continue;
                const auto Title = Item["title"]; SplitShopTitle(Title.isObject() ? Title.toObject()["main"].toString() : Title.toString(), Book); if (Book.title_.isEmpty()) continue;
                const auto Series = Item["series"].toObject();
                if (const auto Name = Series["property"].toObject()["title"].toString(Series["title"].toString()); !Name.isEmpty()) { FoundBook Named; SplitShopTitle(Name, Named); if (!Named.series_.isEmpty()) Book.series_ = Named.series_; }
                for (const auto& Author : Item["authors"].toArray()) Give(Book, Author.toObject()["role"].toString(), {NameIn(Author)});
                Book.publisher_ = NameIn(Item["publicationInfo"]); Book.genre_ = Genre(Item["categories"].toArray(), &Book.webtoon_); Book.chapters_ |= Book.webtoon_; Book.age_ = AgeRatingOf({}, AdultOnly(Item));
                Book.summary_ = PlainSummary(Item["introduction"].toObject()["description"].toString()); Book.url_ = Address(Book.id_); Book.complete_ |= Finished(Series);
                if (const int Count = Series["openedBookCount"].toInt(Series["total"].toInt()); Count > 0) Book.count_ = Count;
                // One entry stands for the whole series.
                if (Book.count_.value_or(0) > 1) Book.volume_.reset();
                Out.books_ << Book;
            }
        }
    }

    bool IsRidi(const QUrl& Url) { return Url.scheme() == "https" && (Url.host() == "ridibooks.com" || Url.host().endsWith(".ridibooks.com")); }
    QString RidiBook(const QUrl& Url)
    {
        static const QRegularExpression Pattern("^/books/(\\d{1,20})(?:/|$)");
        return IsRidi(Url) ? Pattern.match(Url.path()).captured(1) : QString{};
    }
    QUrl RidiSearch(const QString& Query)
    {
        QUrl Out(QStringLiteral("https://ridibooks.com/search")); QUrlQuery Items; Items.addQueryItem("q", QString::fromLatin1(QUrl::toPercentEncoding(Query))); Out.setQuery(Items);
        return Out;
    }
    RidiPage ParseRidi(const QUrl& Url, const QJsonObject& Values)
    {
        RidiPage Out; if (!IsRidi(Url)) return Out;
        if (Values["check"].toBool()) { Out.kind_ = RidiPage::Kind::Check; return Out; }
        const auto Props = QJsonDocument::fromJson(Values["next"].toString().toUtf8()).object()["props"].toObject()["pageProps"].toObject();
        if (!Props["adultBridge"].isUndefined() && !Props["adultBridge"].isNull() && Props["adultBridge"] != QJsonValue(false)) { Out.kind_ = RidiPage::Kind::Adult; return Out; }
        const auto Grid = Cells(Props);
        if (const auto Book = RidiBook(Url); !Book.isEmpty()) {
            const auto Header = Cell(Grid, QStringLiteral("BookDetailHomeHeader"));
            if (Header.isEmpty()) return Out;
            if (Id(Header["information"].toObject()["bookId"]) != Book) { Out.stale_ = true; return Out; }
            Out.id_ = Book; ReadWork(Out, Grid, Values["linked"].toArray());
        } else if (const auto List = Cell(Grid, QStringLiteral("SearchBookListWithTab")); !List.isEmpty() && Url.path().startsWith("/search")) ReadSearch(Out, List);
        return Out;
    }
    QString RidiReader()
    {
        return QStringLiteral(R"JS((function () {
    const text = (node) => node && node.textContent.length < 8000000 ? node.textContent : '';
    return JSON.stringify({
        title: document.title,
        next: text(document.getElementById('__NEXT_DATA__')),
        linked: Array.from(document.querySelectorAll('script[type="application/ld+json"]')).slice(0, 20).map(text),
        check: !document.getElementById('__NEXT_DATA__') && !!document.querySelector('#challenge-form, #challenge-running, #challenge-error-text, script[src*="/cdn-cgi/challenge-platform/"], iframe[src*="challenges.cloudflare.com"]')
    });
})())JS");
    }
}
