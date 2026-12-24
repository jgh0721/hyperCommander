#include "stdafx.h"
#include "tstComicOnline.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/comic/comicFound.hpp"
#include "UniqueLibs/comic/comicRidi.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicOnlineTests, "hc.tests.comicOnline")

using namespace hc::comic;

namespace
{
    FoundBook Volume(const QString& Series, int Number, const QString& Writer = QStringLiteral("한여울"), const QString& Service = QStringLiteral("YES24"))
    {
        FoundBook Out; Out.service_ = Service; Out.series_ = Series; Out.title_ = QStringLiteral("%1 %2권").arg(Series).arg(Number); Out.volume_ = Number;
        if (!Writer.isEmpty()) Out.writers_ << Writer;
        Out.publisher_ = QStringLiteral("예시출판"); Out.date_ = QStringLiteral("2024-%1-15").arg(Number, 2, 10, QChar('0'));
        return Out;
    }
    QList<FoundBook> Volumes(const QString& Series, int Count, const QString& Writer = QStringLiteral("한여울"))
    {
        QList<FoundBook> Out; for (int I = 1; I <= Count; ++I) Out << Volume(Series, I, Writer);
        return Out;
    }
    WantedWork Wanted(const QString& Title, const QStringList& Authors, int First, int Last)
    {
        WantedWork Out; Out.title_ = Title; Out.authors_ = Authors; for (int I = First; I <= Last; ++I) Out.volumes_ << I;
        return Out;
    }
}

namespace
{
    // The shape comes from the notes of other projects, the values are invented.
    QJsonObject RidiValues(const QJsonArray& Cells, bool Search = false, const QJsonArray& Linked = {})
    {
        const QJsonObject Grid{{"riGrid", QJsonObject{{"grid", QJsonObject{{"cells", Cells}}}}}};
        const QJsonObject Page = Search ? QJsonObject{{"gridData", Grid}} : QJsonObject{{"sectionProps", QJsonObject{{"gridQuery", Grid}}}};
        return {{"next", QString::fromUtf8(QJsonDocument(QJsonObject{{"props", QJsonObject{{"pageProps", Page}}}}).toJson(QJsonDocument::Compact))}, {"linked", Linked}, {"check", false}};
    }
    QJsonObject RidiHeader(const QString& Book, const QString& Title, const QJsonObject& Series, const QString& Notice = {})
    {
        const auto Group = [](const QString& Role, const QString& Name) { return QJsonObject{{"title", Role}, {"authors", QJsonArray{QJsonObject{{"name", Name}}}}}; };
        return {{"cell__BookDetailHomeHeader", QJsonObject{{"thumbnail", QJsonObject{{"cover", QJsonObject{{"xxlarge", "https://img.ridicdn.net/cover/" + Book + "/xxlarge#1"}}}}},
            {"information", QJsonObject{{"bookId", Book}, {"title", QJsonObject{{"title", Title}}}, {"series", Series}, {"category", QJsonArray{QJsonObject{{"parentCategory", QJsonObject{{"name", QStringLiteral("만화 e북")}}}, {"childCategory", QJsonObject{{"name", QStringLiteral("판타지")}}}}}},
                {"authorGroups", QJsonArray{Group(QStringLiteral("글"), QStringLiteral("한여울")), Group(QStringLiteral("그림"), QStringLiteral("서이안"))}}}},
            {"notice", QJsonObject{{"notices", QJsonArray{QJsonObject{{"title", Notice}}}}}}}}};
    }
}

void ComicOnlineTests::shopTitles_data()
{
    QTest::addColumn<QString>("Title"); QTest::addColumn<QString>("Expected");
    // 작품 | 번호 | 연재 | 세트
    const auto Row = [](const char* Title, const char* Expected) { QTest::newRow(Title) << QString::fromUtf8(Title) << QString::fromUtf8(Expected); };
    Row("별빛 서점의 고양이 1", "별빛 서점의 고양이|1||");
    Row("별빛 서점의 고양이 01권", "별빛 서점의 고양이|1||");
    Row("[고화질] 별빛 서점의 고양이 03권 (완결)", "별빛 서점의 고양이|3||");
    Row("별빛 서점의 고양이 [연재] 12화", "별빛 서점의 고양이|12|연재|");
    Row("별빛 서점의 고양이 1~12 세트", "별빛 서점의 고양이|||세트");
    Row("별빛 서점의 고양이 1-12권 세트 (전12권)", "별빛 서점의 고양이|||세트");
    Row("[세트] 별빛 서점의 고양이 (총 12권/완결)", "별빛 서점의 고양이|||세트");
    Row("강철의 정원사 개정판 2", "강철의 정원사 개정판|2||");
    Row("[대여] [고화질] 강철의 정원사 5권", "강철의 정원사|5||");
    Row("강철의 정원사 4 &amp; 화보집", "강철의 정원사 4 & 화보집|||");
    Row("오후 네 시의 탐정 (상)", "오후 네 시의 탐정|1||");
}
void ComicOnlineTests::shopTitles()
{
    QFETCH(QString, Title); QFETCH(QString, Expected);
    FoundBook Book; SplitShopTitle(Title, Book);
    QCOMPARE(QStringList({Book.series_, Book.volume_ ? QString::number(*Book.volume_) : QString{}, Book.chapters_ ? QStringLiteral("연재") : QString{}, Book.set_ ? QStringLiteral("세트") : QString{}}).join('|'), Expected);
}

void ComicOnlineTests::people_data()
{
    QTest::addColumn<QString>("Text"); QTest::addColumn<bool>("Penciller"); QTest::addColumn<QString>("Expected");
    const auto Row = [](const char* Text, bool Penciller, const char* Expected) { QTest::newRow(Text) << QString::fromUtf8(Text) << Penciller << QString::fromUtf8(Expected); };
    Row("한여울 글그림", false, "한여울|한여울|");
    Row("한여울 글/그림", false, "한여울|한여울|");
    Row("한여울 글 · 그림", false, "한여울|한여울|");
    Row("한여울", false, "한여울||");
    Row("한여울", true, "|한여울|");
    Row("한여울 저", false, "한여울||");
    Row("한여울 글/서이안 그림", false, "한여울|서이안|");
    Row("한여울 글, 서이안 그림, 이새벽 역", false, "한여울|서이안|이새벽");
    Row("한여울 글/서이안 그림/이새벽 옮김", false, "한여울|서이안|이새벽");
    // 만화규장각 문서의 응답 예시와 같은 모양
    Row("다이크 루언, 필립 탄, 세바스티안 쳉 그림", true, "|다이크 루언, 필립 탄, 세바스티안 쳉|");
    Row("진 루엔 양 글", false, "진 루엔 양||");
    Row("김만화", false, "김만화||");
    Row("서이안 만화", false, "서이안|서이안|");
    Row("한여울 원작/서이안 작화/박감수 감수", false, "한여울|서이안|");
    Row("한여울(글), 서이안(그림)", false, "한여울|서이안|");
}
void ComicOnlineTests::people()
{
    QFETCH(QString, Text); QFETCH(bool, Penciller); QFETCH(QString, Expected);
    const auto Out = ParsePeople(Text, Penciller);
    QCOMPARE(QStringList({Out.writers_.join(QStringLiteral(", ")), Out.pencillers_.join(QStringLiteral(", ")), Out.translators_.join(QStringLiteral(", "))}).join('|'), Expected);
}

void ComicOnlineTests::values()
{
    QCOMPARE(AgeRatingOf(QStringLiteral("전체 이용가")), QStringLiteral("Everyone")); QCOMPARE(AgeRatingOf(QStringLiteral("12세 이상")), QStringLiteral("Teen"));
    QCOMPARE(AgeRatingOf(QStringLiteral("15세 이용가")), QStringLiteral("MA15+")); QCOMPARE(AgeRatingOf(QStringLiteral("19세 이상")), QStringLiteral("Adults Only 18+"));
    QCOMPARE(AgeRatingOf({}, true), QStringLiteral("Adults Only 18+")); QVERIFY(AgeRatingOf({}).isEmpty()); QVERIFY(AgeRatingOf(QStringLiteral("등급 미정")).isEmpty());
    QCOMPARE(DateOf("20210826"), QString("2021-08-26")); QCOMPARE(DateOf("2024-03-15"), QString("2024-03-15")); QCOMPARE(DateOf(QStringLiteral("2024년 3월 5일")), QString("2024-03-05"));
    QCOMPARE(DateOf("2024.3.5"), QString("2024-03-05")); QVERIFY(DateOf("20211399").isEmpty()); QVERIFY(DateOf("202103").isEmpty()); QVERIFY(DateOf({}).isEmpty());
    QCOMPARE(PlainSummary(QStringLiteral("<p>밤에만 <b>문을</b> 여는 서점</p><br/><br><br>고양이 &amp; 책<script>alert(1)</script>\r\n1 &lt; 2")), QStringLiteral("밤에만 문을 여는 서점\n\n고양이 & 책\n1 < 2"));
    QVERIFY(IsSalesTag(QStringLiteral("별점1000개이상"))); QVERIFY(IsSalesTag(QStringLiteral("5권이하"))); QVERIFY(IsSalesTag(QStringLiteral("#리뷰500개이상"))); QVERIFY(!IsSalesTag(QStringLiteral("고양이"))); QVERIFY(!IsSalesTag(QStringLiteral("힐링물")));
}

void ComicOnlineTests::kmasReply()
{
    const auto Item = [](QJsonObject More) {
        QJsonObject Out{{"prdctNm", QStringLiteral("별빛 서점의 고양이")}, {"title", QStringLiteral("별빛 서점의 고양이 1")}, {"pictrWritrNm", QStringLiteral("한여울 그림")}, {"sntncWritrNm", QStringLiteral("한여울 글")}, {"plscmpnIdNm", QStringLiteral("예시출판")},
            {"pblicteDe", "20240315"}, {"isbn", "9788900000015"}, {"mainGenreCdNm", QStringLiteral("판타지")}, {"outline", QStringLiteral("밤에만 문을 여는 서점")}, {"ageGradCdNm", QStringLiteral("전체연령")}, {"fnshYn", "Y"}, {"orginlNationCd", "KOR"},
            {"listSeCd", "2"}, {"imageDownloadUrl", "https://www.kmas.or.kr/image/1"}};
        for (auto At = More.begin(); At != More.end(); ++At) Out[At.key()] = At.value();
        return Out;
    };
    const QJsonArray List{Item({}), Item({{"title", QStringLiteral("별빛 서점의 고양이")}, {"listSeCd", "1"}, {"imageDownloadUrl", "http://www.kmas.or.kr/image/2"}}), Item({{"listSeCd", "5"}})};
    const QJsonObject Result{{"resultState", "success"}, {"totalCount", 3}};
    auto Inside = Result; Inside["itemList"] = List;
    // 목록이 result의 안에 있어도 옆에 있어도 읽는다.
    for (const auto& Root : {QJsonObject{{"result", Inside}}, QJsonObject{{"result", Result}, {"itemlist", List}}}) {
        const auto Out = ParseKmas(QJsonDocument(Root).toJson()); QVERIFY(Out.error_.isEmpty()); QCOMPARE(Out.total_, 3); QCOMPARE(Out.books_.size(), 2);
        const auto& Book = Out.books_[0]; QCOMPARE(Book.series_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(Book.volume_, 1); QCOMPARE(Book.writers_, QStringList{QStringLiteral("한여울")}); QCOMPARE(Book.pencillers_, Book.writers_);
        QCOMPARE(Book.date_, QString("2024-03-15")); QCOMPARE(Book.age_, QString("Everyone")); QCOMPARE(Book.country_, QString("KR")); QCOMPARE(Book.isbn_, QString("9788900000015")); QVERIFY(Book.complete_); QVERIFY(!Book.chapters_); QVERIFY(!Book.cover_.isEmpty());
        QVERIFY(Out.books_[1].webtoon_); QVERIFY(Out.books_[1].chapters_); QVERIFY(Out.books_[1].cover_.isEmpty());
    }
    // 실제 서버가 틀린 키에 보낸 답이다(2026-12-24).
    QCOMPARE(ParseKmas(QStringLiteral(R"({"result":{"resultState":"error","resultMessage":"잘못된 키 값 입니다. "}})").toUtf8()).error_, QString("comic-online-key"));
    QCOMPARE(ParseKmas("{}").error_, QString("comic-online-response")); QCOMPARE(ParseKmas("<html>").error_, QString("comic-online-response"));
    QVERIFY(ParseKmas(QJsonDocument(QJsonObject{{"result", QJsonObject{{"resultState", "success"}, {"totalCount", 0}}}}).toJson()).books_.isEmpty());
}

void ComicOnlineTests::yes24Reply()
{
    const QJsonArray Items{
        QJsonObject{{"itemId", 1001}, {"title", QStringLiteral("별빛 서점의 고양이 1")}, {"author", QStringLiteral("한여울 글그림")}, {"goodsType", QStringLiteral("국내도서")}, {"adultYn", "N"}, {"publisher", QStringLiteral("예시출판")}, {"isbn13", "9788900000015"}, {"publishDate", "2024-03-15"},
            {"cover", "https://image.yes24.com/goods/1001/L"}, {"link", "https://www.yes24.com/product/goods/1001"}, {"contentDetail", QJsonObject{{"bookIntroduction", QStringLiteral("밤에만<br>문을 여는 서점")}}}, {"starScore", 9.4}},
        QJsonObject{{"itemId", 1002}, {"title", QStringLiteral("강철의 정원사 2")}, {"author", QStringLiteral("서이안 저/이새벽 역")}, {"goodsType", "BOOK"}, {"adultYn", "Y"}, {"publishDate", "2024-04-01"}, {"cover", "https://evil.example/1"}, {"link", "javascript:alert(1)"}},
        QJsonObject{{"itemId", 1003}, {"title", QStringLiteral("별빛 서점의 고양이 OST")}, {"goodsType", QStringLiteral("음반")}}};
    const auto Out = ParseYes24(QJsonDocument(QJsonObject{{"success", true}, {"data", QJsonObject{{"totalCount", 3}, {"items", Items}}}}).toJson());
    QVERIFY(Out.error_.isEmpty()); QCOMPARE(Out.total_, 3); QCOMPARE(Out.books_.size(), 2);
    const auto& Book = Out.books_[0]; QCOMPARE(Book.series_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(Book.volume_, 1); QCOMPARE(Book.date_, QString("2024-03-15")); QCOMPARE(Book.url_, QString("https://www.yes24.com/product/goods/1001"));
    QCOMPARE(Book.summary_, QStringLiteral("밤에만\n문을 여는 서점")); QCOMPARE(Book.rating_, 4.7); QVERIFY(Book.age_.isEmpty()); QVERIFY(Book.country_.isEmpty());
    // 옮긴이가 있으면 국내 만화가 아니다. 다른 곳의 주소는 받지 않는다.
    QCOMPARE(Out.books_[1].country_, QString("XX")); QCOMPARE(Out.books_[1].translators_, QStringList{QStringLiteral("이새벽")}); QCOMPARE(Out.books_[1].age_, QString("Adults Only 18+")); QVERIFY(Out.books_[1].url_.isEmpty()); QVERIFY(Out.books_[1].cover_.isEmpty());
    // 실제 서버가 키 없이 부른 요청에 보낸 답이다(2026-12-24).
    QCOMPARE(ParseYes24(QStringLiteral(R"({"success":false,"message":"API Key 값이 없습니다.","data":null,"errorCode":"AUTH_001"})").toUtf8()).error_, QString("comic-online-key"));
    QCOMPARE(ParseYes24(R"({"success":false,"errorCode":"RATE_002"})").error_, QString("comic-online-limit")); QVERIFY(ParseYes24(R"({"success":false,"errorCode":"SEARCH_001"})").error_.isEmpty()); QCOMPARE(ParseYes24("[]").error_, QString("comic-online-response"));
}

void ComicOnlineTests::works()
{
    auto Books = Volumes(QStringLiteral("별빛 서점의 고양이"), 3);
    FoundBook Work; Work.service_ = QStringLiteral("만화규장각"); Work.series_ = QStringLiteral("별빛 서점의 고양이"); Work.writers_ = Work.pencillers_ = {QStringLiteral("한여울")}; Work.genre_ = QStringLiteral("판타지"); Work.age_ = "Everyone"; Work.country_ = "KR";
    auto Serial = Work; Serial.chapters_ = true;
    auto Set = Volume(QStringLiteral("별빛 서점의 고양이"), 1); Set.volume_.reset(); Set.set_ = true;
    const auto Out = GroupWorks(QList<FoundBook>{Work, Serial, Set} + Books + QList{Volume(QStringLiteral("별빛 서점의 고양이"), 1, QStringLiteral("다른사람")), Volume(QStringLiteral("별빛 서점의 고양이 개정판"), 1)});
    QCOMPARE(Out.size(), 4);
    const auto& First = Out[0]; QCOMPARE(First.highest_, 3); QCOMPARE(First.volumes_.size(), 3); QCOMPARE(First.services_, (QStringList{QStringLiteral("만화규장각"), QStringLiteral("YES24")})); QVERIFY(!First.count_);
    // 작품 값은 먼저 온 서비스가, 권별 값은 그 권을 아는 서비스가 정한다.
    QCOMPARE(First.values_[Key::Genre], (FoundValue{QStringLiteral("판타지"), QStringLiteral("만화규장각")})); QCOMPARE(First.values_[Key::Publisher].label_, QStringLiteral("YES24"));
    QCOMPARE(First.ValueOf(2, Key::Date), (FoundValue{QStringLiteral("2024-02-15"), QStringLiteral("YES24 · 2권")})); QVERIFY(First.ValueOf(4, Key::Date).text_.isEmpty());
    QCOMPARE(First.Detail(), QStringLiteral("한여울 · 예시출판 · 3권")); QCOMPARE(First.Detail(false), QStringLiteral("한여울 · 3권")); QVERIFY(Out[1].chapters_);
    QCOMPARE(Out[2].authors_, QStringList{QStringLiteral("다른사람")}); QCOMPARE(Out[3].title_, QStringLiteral("별빛 서점의 고양이 개정판"));
}

void ComicOnlineTests::scores_data()
{
    QTest::addColumn<QString>("Title"); QTest::addColumn<QString>("Author"); QTest::addColumn<int>("Count"); QTest::addColumn<bool>("Chapters");
    QTest::addColumn<QString>("Name"); QTest::addColumn<QString>("WantedAuthor"); QTest::addColumn<int>("First"); QTest::addColumn<int>("Last"); QTest::addColumn<int>("Score"); QTest::addColumn<QString>("Reason");
    const auto Row = [](const char* Name, const char* Title, const char* Author, int Count, bool Chapters, const char* Wanted, const char* WantedAuthor, int First, int Last, int Score, const char* Reason) {
        QTest::newRow(Name) << QString::fromUtf8(Title) << QString::fromUtf8(Author) << Count << Chapters << QString::fromUtf8(Wanted) << QString::fromUtf8(WantedAuthor) << First << Last << Score << QString::fromUtf8(Reason); };
    // 시안의 숫자와 문구
    Row("same", "별빛 서점의 고양이", "한여울", 12, false, "별빛 서점의 고양이", "한여울", 1, 12, 100, "제목 · 작가 · 권수 같음");
    Row("serial", "별빛 서점의 고양이", "한여울", 96, true, "별빛 서점의 고양이", "한여울", 1, 5, 85, "제목 · 작가 같음, 단위 다름");
    Row("some volumes", "별빛 서점의 고양이", "한여울", 12, false, "별빛 서점의 고양이", "한여울", 1, 5, 95, "제목 · 작가 같음, 12권 중 5권");
    Row("edition", "강철의 정원사 개정판", "서이안", 5, false, "강철의 정원사", "서이안", 1, 5, 97, "제목 · 작가 · 권수 같음, “개정판” 표시");
    Row("no author", "별빛 서점의 고양이", "한여울", 12, false, "별빛 서점의 고양이", "", 1, 5, 93, "제목 같음, 12권 중 5권");
    Row("spacing", "별빛서점의 고양이!", "한여울", 5, false, "별빛 서점의 고양이", "한여울", 1, 5, 100, "제목 · 작가 · 권수 같음");
    Row("beyond", "별빛 서점의 고양이", "한여울", 3, false, "별빛 서점의 고양이", "한여울", 1, 5, 85, "제목 · 작가 같음, 3권까지만 있음");
    Row("other author", "별빛 서점의 고양이", "다른사람", 5, false, "별빛 서점의 고양이", "한여울", 1, 5, 75, "제목 · 권수 같음, 작가 다름");
}
void ComicOnlineTests::scores()
{
    QFETCH(QString, Title); QFETCH(QString, Author); QFETCH(int, Count); QFETCH(bool, Chapters); QFETCH(QString, Name); QFETCH(QString, WantedAuthor); QFETCH(int, First); QFETCH(int, Last); QFETCH(int, Score); QFETCH(QString, Reason);
    FoundWork Work; Work.title_ = Title; Work.authors_ = {Author}; Work.count_ = Count; Work.chapters_ = Chapters;
    Compare(Work, Wanted(Name, WantedAuthor.isEmpty() ? QStringList{} : QStringList{WantedAuthor}, First, Last));
    QCOMPARE(Work.score_, Score); QCOMPARE(Work.reason_, Reason);
}
void ComicOnlineTests::certain()
{
    const auto Files = Wanted(QStringLiteral("강철의 정원사"), {QStringLiteral("서이안")}, 1, 5);
    auto Ranked = RankWorks(GroupWorks(Volumes(QStringLiteral("강철의 정원사"), 8, QStringLiteral("서이안")) + Volumes(QStringLiteral("강철의 정원사 개정판"), 5, QStringLiteral("서이안")) + Volumes(QStringLiteral("전혀 다른 이야기"), 5, QStringLiteral("아무개"))), Files);
    // 시안: 97%와 95%. 차이가 5%보다 작으면 사용자가 고른다.
    QCOMPARE(Ranked.size(), 2); QCOMPARE(Ranked[0].score_, 97); QCOMPARE(Ranked[1].score_, 95); QVERIFY(!IsCertain(Ranked, 90));
    Ranked.removeLast(); QVERIFY(IsCertain(Ranked, 90)); QVERIFY(!IsCertain(Ranked, 98)); QVERIFY(!IsCertain({}, 0));
    // 이름에서 온 값
    BookName A, B; A.title_ = QStringLiteral("강철의 정원사"); A.volume_ = 3; A.unit_ = BookName::Unit::Volume; B = A; B.volume_ = 1; B.authors_ = {QStringLiteral("서이안")}; B.last_ = 8; B.complete_ = true;
    const auto Of = WantedOf({A, B}); QCOMPARE(Of.volumes_, (QList{1, 3})); QCOMPARE(Of.count_, 8); QCOMPARE(Of.Query(), QStringLiteral("강철의 정원사 서이안")); QVERIFY(!Of.chapters_);
    BookName C; C.title_ = QStringLiteral("북쪽 등대지기"); C.number_ = "3"; C.unit_ = BookName::Unit::Chapter; QVERIFY(WantedOf({C}).chapters_); QCOMPARE(WantedOf({C}).volumes_, QList{3}); QVERIFY(Of.Id() != WantedOf({C}).Id());
}

void ComicOnlineTests::ridiWork()
{
    const auto Row = [](const char* Id, const QString& Title) { return QJsonObject{{"bookId", Id}, {"title", Title}}; };
    const QJsonArray Cells{QJsonObject{{"cell__Panel", QJsonValue::Null}}, RidiHeader("101", QStringLiteral("별빛 서점의 고양이 1권"), {{"id", "100"}, {"openedBookCount", 12}, {"property", QJsonObject{{"title", QStringLiteral("별빛 서점의 고양이")}, {"is_serial_complete", true}}}}, QStringLiteral("15세 이용가 안내")),
        QJsonObject{{"cell__BookDetailHomeBookIntroduction", QJsonObject{{"introductionHtml", QStringLiteral("밤에만 문을 여는<br>서점")}}}},
        QJsonObject{{"cell__BookDetailHomeKeywordTab", QJsonObject{{"tabInfos", QJsonArray{QJsonObject{{"name", QStringLiteral("#고양이")}}, QJsonObject{{"name", QStringLiteral("별점1000개이상")}}, QJsonObject{{"name", QStringLiteral("서점")}}}}}}},
        QJsonObject{{"cell__BookDetailHomeEpisodeBookList", QJsonObject{{"books", QJsonArray{Row("101", QStringLiteral("별빛 서점의 고양이 1권")), Row("102", QStringLiteral("별빛 서점의 고양이 2권"))}}}}}};
    const QJsonArray Linked{"{broken", QStringLiteral(R"({"@type":"Book","url":"https://ridibooks.com/books/999","publisher":{"name":"다른출판"}})"), QStringLiteral(R"({"@type":"Book","url":"https://ridibooks.com/books/101","publisher":{"name":"예시출판"},"datePublished":"2024-03-15","isbn":"9788900000015"})")};
    const QUrl Url("https://ridibooks.com/books/101?_s=search");
    const auto Page = ParseRidi(Url, RidiValues(Cells, false, Linked)); QCOMPARE(Page.kind_, RidiPage::Kind::Work); QCOMPARE(Page.id_, QString("101")); QCOMPARE(Page.books_.size(), 3);
    const auto Works = GroupWorks(Page.books_); QCOMPARE(Works.size(), 1); const auto& Work = Works[0];
    QCOMPARE(Work.title_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(Work.count_, 12); QVERIFY(Work.complete_); QCOMPARE(Work.Detail(), QStringLiteral("한여울, 서이안 · 예시출판 · 12권 완결"));
    const auto Value = [&](Key Id) { return Work.values_.value(Id).text_; };
    QCOMPARE(Value(Key::Writer), QStringLiteral("한여울")); QCOMPARE(Value(Key::Penciller), QStringLiteral("서이안")); QCOMPARE(Value(Key::Genre), QStringLiteral("판타지")); QCOMPARE(Value(Key::Tags), QStringLiteral("고양이, 서점"));
    QCOMPARE(Value(Key::AgeRating), QString("MA15+")); QCOMPARE(Value(Key::Publisher), QStringLiteral("예시출판")); QCOMPARE(Value(Key::Web), QString("https://ridibooks.com/books/100")); QCOMPARE(Value(Key::Summary), QStringLiteral("밤에만 문을 여는\n서점"));
    // 연 권만 출간일이 있고, 목록에만 있는 권은 주소만 안다.
    QCOMPARE(Work.ValueOf(1, Key::Date), (FoundValue{QStringLiteral("2024-03-15"), QStringLiteral("리디북스 · 1권")})); QCOMPARE(Work.ValueOf(1, Key::Gtin).text_, QString("9788900000015")); QVERIFY(Work.ValueOf(2, Key::Date).text_.isEmpty()); QCOMPARE(Work.Address(2), QString("https://ridibooks.com/books/102"));
    // 다른 책의 데이터가 남아 있으면 읽지 않는다.
    const auto Stale = ParseRidi(QUrl("https://ridibooks.com/books/555"), RidiValues(Cells, false, Linked)); QVERIFY(Stale.stale_); QVERIFY(Stale.books_.isEmpty()); QCOMPARE(Stale.kind_, RidiPage::Kind::Other);
}
void ComicOnlineTests::ridiSearch()
{
    const auto Person = [](const QString& Name, const char* Role) { return QJsonObject{{"name", Name}, {"role", Role}}; };
    const QJsonArray Books{QJsonObject{{"id", "100"}, {"title", QJsonObject{{"main", QStringLiteral("별빛 서점의 고양이 [연재]")}}}, {"authors", QJsonArray{Person(QStringLiteral("한여울"), "AUTHOR"), Person(QStringLiteral("서이안"), "ILLUSTRATOR"), Person(QStringLiteral("이새벽"), "TRANSLATOR")}}, {"publicationInfo", QJsonObject{{"name", QStringLiteral("예시출판")}}}, {"isAdultOnly", true}},
        QJsonObject{{"id", 200}, {"title", QJsonObject{{"main", QStringLiteral("별빛 서점의 고양이 1권")}}}, {"series", QJsonObject{{"openedBookCount", 12}}}}, QJsonObject{{"title", "x"}}};
    const auto Page = ParseRidi(RidiSearch(QStringLiteral("별빛 서점의 고양이 한여울")), RidiValues({QJsonObject{{"cell__SearchBookListWithTab", QJsonObject{{"books", Books}}}}}, true));
    QCOMPARE(Page.kind_, RidiPage::Kind::Search); QCOMPARE(Page.books_.size(), 2); const auto& Book = Page.books_[0];
    QVERIFY(Book.chapters_); QCOMPARE(Book.writers_, QStringList{QStringLiteral("한여울")}); QCOMPARE(Book.pencillers_, QStringList{QStringLiteral("서이안")}); QCOMPARE(Book.translators_, QStringList{QStringLiteral("이새벽")}); QCOMPARE(Book.age_, QString("Adults Only 18+"));
    QCOMPARE(Page.books_[1].count_, 12); QVERIFY(!Page.books_[1].volume_); QCOMPARE(Page.books_[1].url_, QString("https://ridibooks.com/books/200"));
    QCOMPARE(RidiSearch(QStringLiteral("a&b 한")).toEncoded(), QByteArray("https://ridibooks.com/search?q=a%26b%20%ED%95%9C"));
}
void ComicOnlineTests::ridiOther()
{
    const QUrl Url("https://ridibooks.com/books/101"); const QJsonArray Cells{RidiHeader("101", "a 1", {})};
    QCOMPARE(ParseRidi(Url, {{"check", true}}).kind_, RidiPage::Kind::Check);
    QCOMPARE(ParseRidi(Url, {{"next", R"({"props":{"pageProps":{"adultBridge":{"a":1}}}})"}}).kind_, RidiPage::Kind::Adult);
    // 데이터가 없거나 모양이 다르면 아무 값도 읽지 않는다.
    for (const char* Text : {"", "{}", "[]", "{broken", R"({"props":{"pageProps":{"sectionProps":7}}})"}) { const auto Page = ParseRidi(Url, {{"next", Text}}); QCOMPARE(Page.kind_, RidiPage::Kind::Other); QVERIFY(Page.books_.isEmpty()); }
    QCOMPARE(ParseRidi(QUrl("https://ridibooks.com/"), RidiValues(Cells)).kind_, RidiPage::Kind::Other); QCOMPARE(ParseRidi(QUrl("https://ridibooks.com.example/books/101"), RidiValues(Cells)).kind_, RidiPage::Kind::Other);
    QVERIFY(RidiBook(QUrl("http://ridibooks.com/books/1")).isEmpty()); QVERIFY(RidiBook(QUrl("https://evil.example/books/1")).isEmpty()); QCOMPARE(RidiBook(QUrl("https://ridibooks.com/books/12/")), QString("12")); QVERIFY(RidiBook(QUrl("https://ridibooks.com/books/12a")).isEmpty());
}

QTEST_GUILESS_MAIN(ComicOnlineTests)
