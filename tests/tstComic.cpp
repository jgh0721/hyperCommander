#include "stdafx.h"
#include "tstComic.hpp"
#include "comicFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "UniqueLibs/comic/comicJob.hpp"
#include "UniqueLibs/comic/comicName.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QProcess>
#include <QtTest>
#include <qt_windows.h>
#include <atomic>
#include <thread>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace comicFixture;

void ComicTests::initTestCase()
{
    root_ = QFileInfo(qEnvironmentVariable("HC_SEVENZIP_CORPUS")).absolutePath();
    QVERIFY2(QFileInfo::exists(QDir(root_).filePath("test_read_format_rar5_compressed.rar")), "Build hc_sevenzip_corpus or set HC_SEVENZIP_CORPUS");
}

void ComicTests::infoKeepsUnknown()
{
    const QByteArray Source = QByteArray("\xEF\xBB\xBF") + R"(<?xml version="1.0"?>
<!-- made elsewhere -->
<ComicInfo xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xmlns:x="urn:x">
  <!-- first -->
  <Title>A &amp; B &lt;1&gt;</Title>
  <x:Rating x:by="me &quot;q&quot;">5<x:Note><![CDATA[a < b]]></x:Note> tail</x:Rating>
  <Series xsi:type="xsd:string">시리즈</Series>
  <Custom/>
  <Writer>가</Writer><Writer>나</Writer>
  <Summary>첫 줄
둘째 줄</Summary>
</ComicInfo>
<!-- end -->)";
    ParseFailure Failure; auto Info = ComicInfo::Parse(Source, &Failure); QVERIFY2(Info, qPrintable(Failure.code_ + Failure.message_));
    QCOMPARE(Info->Value(Field::Title), "A & B <1>"); QCOMPARE(Info->Value(Field::Series), QStringLiteral("시리즈")); QCOMPARE(Info->Value(Field::Writer), QStringLiteral("가"));
    QCOMPARE(Info->Value(Field::Summary), QStringLiteral("첫 줄\n둘째 줄"));
    QCOMPARE(Info->UnknownElements(), QStringList({"x:Rating", "Custom", "Writer"}));
    Info->Set(Field::Title, QStringLiteral("새 제목")); Info->Set(Field::Publisher, QStringLiteral("출판사"));
    const auto Xml = QString::fromUtf8(Info->ToXml());
    QVERIFY(Xml.startsWith("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- made elsewhere -->\n<ComicInfo xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:x=\"urn:x\">\n  <!-- first -->\n"));
    QVERIFY(Xml.contains("<x:Rating x:by=\"me &quot;q&quot;\">5<x:Note><![CDATA[a < b]]></x:Note> tail</x:Rating>"));
    QVERIFY(Xml.contains(QStringLiteral("<Series xsi:type=\"xsd:string\">시리즈</Series>"))); QVERIFY(Xml.contains(QStringLiteral("<Writer>나</Writer>")));
    QVERIFY(Xml.contains("<Custom></Custom>")); QVERIFY(Xml.endsWith("</ComicInfo>\n<!-- end -->\n"));
    // Reading and writing again changes nothing.
    const auto Again = ComicInfo::Parse(Info->ToXml()); QVERIFY(Again); QCOMPARE(Again->ToXml(), Info->ToXml()); QVERIFY(Again->Changed(*Info).isEmpty());
    // A new value replaces every element of that name.
    Info->Set(Field::Writer, {}); QVERIFY(!Info->ToXml().contains("Writer"));
}

void ComicTests::infoEdit()
{
    ComicInfo Info; QVERIFY(Info.IsEmpty());
    Info.Set(Field::Manga, "No"); Info.Set(Field::Title, "T"); Info.SetInteger(Field::Volume, 3); Info.SetInteger(Field::PageCount, 188); Info.Set(Field::Series, "S");
    Info.SetList(Field::Tags, {QStringLiteral("고양이"), " ", QStringLiteral("서점, 책"), QStringLiteral("고양이")});
    QCOMPARE(QString::fromUtf8(Info.ToXml()), QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ComicInfo>\n  <Title>T</Title>\n  <Series>S</Series>\n  <Volume>3</Volume>\n"
        "  <Tags>고양이, 서점 책</Tags>\n  <PageCount>188</PageCount>\n  <Manga>No</Manga>\n</ComicInfo>\n"));
    QCOMPARE(Info.ListOf(Field::Tags), QStringList({QStringLiteral("고양이"), QStringLiteral("서점 책")}));
    auto Next = Info; Next.Set(Field::Title, "  "); Next.SetInteger(Field::Volume, std::nullopt); Next.Set(Field::Notes, QString("a") + QChar(1) + "b\r\nc" + QChar(0xD800));
    QCOMPARE(Next.Changed(Info), QList<Field>({Field::Title, Field::Volume, Field::Notes})); QCOMPARE(Next.Value(Field::Notes).left(4), "ab\nc"); QVERIFY(!Next.Integer(Field::Volume));
    QVERIFY(ComicInfo::Parse(Next.ToXml()));
    // Numbers below zero are the schema's "not set".
    Info.Set(Field::Count, "-1"); QVERIFY(!Info.Integer(Field::Count)); QVERIFY(Info.Validate().isEmpty());
    QCOMPARE(FieldFromName(u"GTIN"), Field::GTIN); QVERIFY(!FieldFromName(u"gtin"));
}

void ComicTests::infoFailures()
{
    ParseFailure Failure;
    QVERIFY(!ComicInfo::Parse("<ComicInfo>\n<Title>a</Title>\n<Series>b</Serie>\n</ComicInfo>", &Failure)); QCOMPARE(Failure.code_, "comic-info-xml"); QCOMPARE(Failure.line_, 3);
    QVERIFY(!ComicInfo::Parse("<Other/>", &Failure)); QCOMPARE(Failure.code_, "comic-info-root");
    QVERIFY(!ComicInfo::Parse("", &Failure)); QVERIFY(!ComicInfo::Parse("<ComicInfo><Title>", &Failure)); QCOMPARE(Failure.code_, "comic-info-xml");
    QVERIFY(!ComicInfo::Parse("<!DOCTYPE a [<!ENTITY b \"c\">]><ComicInfo><Title>&b;</Title></ComicInfo>", &Failure)); QCOMPARE(Failure.code_, "comic-info-dtd");
    const auto Korean = QByteArray("<?xml version=\"1.0\" encoding=\"euc-kr\"?><ComicInfo><Title>") + QByteArray::fromHex("c7d1b1db") + "</Title></ComicInfo>";
    const auto Read = ComicInfo::Parse(Korean, &Failure); QVERIFY2(Read, qPrintable(Failure.message_)); QCOMPARE(Read->Value(Field::Title), QStringLiteral("한글"));
    QByteArray Wide("\xFF\xFE"); const auto Text = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-16\"?><ComicInfo><Title>한글</Title></ComicInfo>");
    Wide.append(reinterpret_cast<const char*>(Text.utf16()), Text.size() * 2);
    const auto Sixteen = ComicInfo::Parse(Wide, &Failure); QVERIFY2(Sixteen, qPrintable(Failure.message_)); QCOMPARE(Sixteen->Value(Field::Title), QStringLiteral("한글"));
}

void ComicTests::infoPages()
{
    auto Info = ComicInfo::Parse(R"(<ComicInfo><PageCount>3</PageCount><Pages foo="1"><Page Image="0" Type="FrontCover" ImageSize="10" ImageWidth="800" ImageHeight="1200" New="x"/>
<Page Image="1" Type="Story" DoublePage="True" Bookmark="1화 &quot;시작&quot;"/><Extra a="b"/></Pages></ComicInfo>)"); QVERIFY(Info);
    QCOMPARE(Info->Pages().size(), 2); QCOMPARE(Info->Pages()[0].width_, 800); QCOMPARE(Info->Pages()[0].other_.size(), 1);
    QVERIFY(Info->Pages()[1].doublePage_); QVERIFY(Info->Pages()[1].type_.isEmpty()); QCOMPARE(Info->Pages()[1].bookmark_, QStringLiteral("1화 \"시작\""));
    const auto Same = ComicInfo::Parse(Info->ToXml()); QVERIFY(Same); QCOMPARE(Same->Pages(), Info->Pages()); QVERIFY(Same->ToXml().contains("<Extra a=\"b\"></Extra>")); QVERIFY(Same->ToXml().contains("<Pages foo=\"1\">"));
    BookCover Cover{QByteArray(5, 'c'), "jpg", 640, 922}; InsertCover(*Info, Cover);
    QCOMPARE(Info->Integer(Field::PageCount), 4); QCOMPARE(Info->Pages().size(), 3); QCOMPARE(Info->Pages()[0].type_, "FrontCover"); QCOMPARE(Info->Pages()[0].width_, 640);
    QCOMPARE(Info->Pages()[1].image_, 1); QCOMPARE(Info->Pages()[1].type_, "InnerCover"); QCOMPARE(Info->Pages()[2].image_, 2); QVERIFY(Info->Validate().isEmpty());
    ComicInfo New; New.Set(Field::GTIN, "9791165654894"); New.Set(Field::AgeRating, "Teen"); New.SetPages({Page{0, "FrontCover"}, Page{1, "Story"}});
    const auto Xml = New.ToXml(); QVERIFY(Xml.indexOf("<AgeRating") < Xml.indexOf("<Pages")); QVERIFY(Xml.indexOf("</Pages") < Xml.indexOf("<GTIN")); QVERIFY(!Xml.contains("Story"));
    New.SetPages({}); QVERIFY(!New.ToXml().contains("Pages"));
}

void ComicTests::infoValidation()
{
    ComicInfo Info;
    for (const auto& [Id, Text] : {std::pair{Field::Count, "a"}, std::pair{Field::Year, "2023"}, std::pair{Field::Month, "2"}, std::pair{Field::Day, "29"}, std::pair{Field::Manga, "yes"},
            std::pair{Field::AgeRating, "15"}, std::pair{Field::CommunityRating, "5.5"}, std::pair{Field::GTIN, "9791165654895"}}) Info.Set(Id, Text);
    Info.SetPages({Page{0, "FrontCover Other"}, Page{1, "Cover"}});
    QCOMPARE(Info.Validate(), QList<FieldIssue>({{Field::Count, "number"}, {Field::Day, "day"}, {Field::Manga, "value"}, {Field::AgeRating, "value"}, {Field::CommunityRating, "rating"},
        {Field::GTIN, "gtin"}, {Field::Pages, "page-type"}}));
    Info.Set(Field::Year, "2024"); QVERIFY(!Info.Validate().contains({Field::Day, "day"}));
    Info.Set(Field::Month, "13"); QVERIFY(Info.Validate().contains({Field::Month, "month"}));
}

void ComicTests::infoValues()
{
    QCOMPARE(AgeRatingFor(0), "Everyone"); QCOMPARE(AgeRatingFor(12), "Teen"); QCOMPARE(AgeRatingFor(15), "MA15+"); QCOMPARE(AgeRatingFor(19), "Adults Only 18+"); QVERIFY(AgeRatingFor(-1).isEmpty());
    for (int Age : {0, 12, 15, 19}) QVERIFY(AgeRatings().contains(AgeRatingFor(Age)));
    QCOMPARE(NormalizedGtin("979-11-6565-489-4"), "9791165654894"); QCOMPARE(NormalizedGtin("0-8044-2957-X"), "080442957X"); QCOMPARE(NormalizedGtin("96385074"), "96385074");
    for (const auto* Bad : {"9791165654890", "0804429570", "", "123", "0000000000000", "97911X5654894", "979116565489a"}) QVERIFY2(!NormalizedGtin(Bad), Bad);
    QCOMPARE(PlainText(QStringLiteral("<p>밤에만&nbsp;문을 여는 &lt;서점&gt;</p><p>3 < 5 &amp;amp; <b>굵게</b><br/>끝&#44032;&#xAC01;</p>\n\n\n<script>x()</script>")),
        QStringLiteral("밤에만 문을 여는 <서점>\n3 < 5 &amp; 굵게\n끝가각"));
}

void ComicTests::nameRules_data()
{
    // Expected: author|title|volume|number|part|range|publisher|marks. The folder follows the name after "<".
    QTest::addColumn<QString>("Name"); QTest::addColumn<QString>("Expected");
    const auto Row = [](const char* Name, const char* Expected) { QTest::newRow(Name) << QString::fromUtf8(Name) << QString::fromUtf8(Expected); };
    Row("[한여울] 별빛 서점의 고양이 1-12 (완)/", "한여울|별빛 서점의 고양이||||1-12||complete unmarked");
    Row("별빛 서점의 고양이 01권 (2024) (Digital)<[한여울] 별빛 서점의 고양이 1-12 (완)", "한여울|별빛 서점의 고양이|1|||1-12||complete");
    Row("강철의 정원사 - 서이안 v03 [예시출판]", "서이안|강철의 정원사|3||||예시출판|");
    Row("오후 네 시의 탐정 상", "|오후 네 시의 탐정|1|||||");
    Row("오후 네 시의 탐정 전권", "|오후 네 시의 탐정|1|||||");
    Row("오후 네 시의 탐정 후권", "|오후 네 시의 탐정|2|||||");
    Row("별빛 서점의 고양이 3권 15화<[한여울] 별빛 서점의 고양이", "한여울|별빛 서점의 고양이|3|15||||");
    Row("북쪽 등대지기 시즌2 15화", "|북쪽 등대지기 시즌2|2|15||||");
    Row("별빛 서점의 고양이 외전 02<[한여울] 별빛 서점의 고양이 1-12 (완)", "한여울|별빛 서점의 고양이 외전|2|||||unmarked");
    Row("별빛 서점의 고양이 SP01<[한여울] 별빛 서점의 고양이", "한여울|별빛 서점의 고양이||||||special 1");
    Row("별빛 서점의 고양이 12.5화 [1200px][스캔]", "|별빛 서점의 고양이||12.5||||");
    Row("IMG_0291<[한여울] 별빛 서점의 고양이", "한여울|별빛 서점의 고양이||||||generic");
    Row("IMG_0291<다운로드", "|||||||generic");
    Row("01<새 폴더", "|||1||||unmarked");
    Row("제5권 별빛 서점의 고양이", "|별빛 서점의 고양이|5|||||");
    Row("별빛 서점의 고양이 38-1화", "|별빛 서점의 고양이||38|1|||");
    Row("별빛 서점의 고양이 01", "|별빛 서점의 고양이||1||||unmarked");
    Row("별빛 서점의 고양이 01<별빛 서점의 고양이 1-12권", "|별빛 서점의 고양이|1|||1-12||unmarked");
    Row("별빛서점01", "|별빛서점||1||||unmarked");
    Row("별빛 서점의 고양이 3장", "|별빛 서점의 고양이||3||||");
    Row("15화<3권<[한여울] 별빛 서점의 고양이", "한여울|별빛 서점의 고양이|3|15||||");
    Row("북쪽 등대지기 (연재)/", "|북쪽 등대지기||||||webtoon");
    Row("북쪽 등대지기 1~28화/", "|북쪽 등대지기||||1-28||");
    Row("[예시출판][글이·그림이] 강철의 정원사 개정판 02권", "글이,그림이|강철의 정원사 개정판|2|||||edition 개정판");
    Row("[동아리 (한여울)] 별빛 Vol.2", "한여울|별빛|2|||||");
    Row("Star_Cat_v01", "|Star Cat|1|||||");
    Row("1984", "|1984||||||");
    Row("0291<새 폴더 (2)", "|||291||||unmarked");
    Row("별빛 서점의 고양이 2권 (1)", "|별빛 서점의 고양이|2|||||");
    Row("[만화] 별빛 서점의 고양이 완전판 3", "|별빛 서점의 고양이 완전판||3||||unmarked edition 완전판");
    Row("별빛 서점의 고양이 제 7 화", "|별빛 서점의 고양이||7||||");
    Row("(완) 별빛 서점의 고양이 1~3/", "|별빛 서점의 고양이||||1-3||complete unmarked");
    Row("별빛 서점의 고양이 #12", "|별빛 서점의 고양이||12||||");
    Row("별빛 서점의 고양이 ch.004", "|별빛 서점의 고양이||4||||");
    Row("100% 완벽한 하루 2권", "|100% 완벽한 하루|2|||||");
    Row("3월의 고양이 5", "|3월의 고양이||5||||unmarked");
    Row("별빛 서점의 고양이 1부 3화", "|별빛 서점의 고양이 1부|1|3||||");
    Row("２０권의 비밀 3권", "|20권의 비밀|3|||||");
    Row("【한여울】 별빛 서점 3권 - 겨울 이야기", "한여울|별빛 서점|3|||||title 겨울 이야기");
    Row("강철의 정원사 - 두 번째 봄 1권", "|강철의 정원사 - 두 번째 봄|1|||||");
    Row("별빛 서점의 고양이 1-8권 완결/", "|별빛 서점의 고양이||||1-8||complete");
    Row("[별빛 서점의 고양이]/", "|별빛 서점의 고양이||||||");
}
void ComicTests::nameRules()
{
    QFETCH(QString, Name); QFETCH(QString, Expected); const bool Folder = Name.endsWith('/'); if (Folder) Name.chop(1);
    auto Folders = Name.split('<'); const auto Own = Folders.takeFirst(); const auto Out = ParseComicName(Own, Folders, {}, Folder);
    const auto Number = [](std::optional<int> Value) { return Value ? QString::number(*Value) : QString{}; };
    QStringList Marks; if (Out.complete_) Marks << "complete"; if (Out.webtoon_) Marks << "webtoon"; if (Out.generic_) Marks << "generic"; if (Out.unmarked_) Marks << "unmarked";
    if (Out.special_) Marks << "special " + Number(Out.special_); if (!Out.edition_.isEmpty()) Marks << "edition " + Out.edition_; if (!Out.volumeTitle_.isEmpty() && !Out.volumeTitle_.endsWith(QStringLiteral("권")) && Out.volumeTitle_.size() > 1) Marks << "title " + Out.volumeTitle_;
    const QStringList Actual{Out.authors_.join(','), Out.title_, Number(Out.volume_), Out.number_, Number(Out.part_), Out.last_ ? Number(Out.first_) + '-' + Number(Out.last_) : QString{}, Out.publisher_, Marks.join(' ')};
    QCOMPARE(Actual.join('|'), Expected);
}
void ComicTests::nameOfFiles()
{
    // "하" is the second volume when there is no "중"; a bare number follows its neighbours.
    QCOMPARE(ParseComicName(QStringLiteral("탐정 하"), {}, {QStringLiteral("탐정 상"), QStringLiteral("탐정 하")}).volume_, 2);
    QCOMPARE(ParseComicName(QStringLiteral("탐정 하"), {}, {QStringLiteral("탐정 상"), QStringLiteral("탐정 중"), QStringLiteral("탐정 하")}).volume_, 3);
    QCOMPARE(ParseComicName(QStringLiteral("탐정 02"), {}, {QStringLiteral("탐정 1권"), QStringLiteral("탐정 02")}).volume_, 2);
    QVERIFY(!ParseComicName(QStringLiteral("탐정 02"), {}, {QStringLiteral("다른 책 1권"), QStringLiteral("탐정 02")}).volume_);
    QTemporaryDir Dir; const auto Folder = Dir.filePath(QStringLiteral("[한여울] 별빛 서점")); QVERIFY(QDir().mkpath(Folder)); for (const auto* Name : {"별빛 서점 1권.cbz", "별빛 서점 02.cbz"}) QVERIFY(put(Folder + '/' + QString::fromUtf8(Name), "x"));
    const auto Name = NameOfBook(Folder + QStringLiteral("/별빛 서점 02.cbz"), false); QCOMPARE(Name.volume_, 2); QCOMPARE(Name.Query(), QStringLiteral("별빛 서점 한여울")); QVERIFY(Name.authorsFromFolder_);
    QCOMPARE(ComparableTitle(QStringLiteral("별빛 서점의  고양이! 개정판 (완결)")), ComparableTitle(QStringLiteral("별빛서점의 고양이"))); QCOMPARE(EditionMarks(QStringLiteral("별빛 개정판")), QStringList(QStringLiteral("개정판")));
}

void ComicTests::coverName()
{
    QCOMPARE(CoverEntryName({{"001.jpg"}, {"002.jpg"}}, "jpg"), "000_cover.jpg"); QCOMPARE(CoverEntryName({}, "png"), "000_cover.png");
    QCOMPARE(CoverEntryName({{QStringLiteral("1권/001.jpg")}}, "jpg"), "000_cover.jpg");
    // The name is free, sorts first and differs from an earlier cover in more than its extension.
    QCOMPARE(CoverEntryName({{"!a.jpg"}}, "jpg"), "!000_cover.jpg");
    const auto Second = CoverEntryName({{"000_cover.png"}, {"001.jpg"}}, "jpg"); QVERIFY(!Second.isEmpty()); QVERIFY(Second.startsWith("!000_cover"));
}

void ComicTests::readKinds()
{
    QTemporaryDir Dir; const auto Rar = QDir(root_).filePath("test_read_format_rar5_compressed.rar");
    QVERIFY(QFile::copy(Rar, Dir.filePath("rar.cbz"))); QCOMPARE(KindOf(Dir.filePath("rar.cbz")), BookKind::Rar); QVERIFY(!Book{.kind_ = BookKind::Rar}.Writable());
    QVERIFY(put(Dir.filePath("text.cbz"), "text")); QCOMPARE(KindOf(Dir.filePath("text.cbz")), BookKind::None);
    for (const auto* Name : {"a.part1.rar", "a.7z.001", "a.iso", "a.txt", "a.epub"}) QVERIFY2(!MayHoldBook(Name), Name);
    for (const auto* Name : {"a.CBZ", "a.cbr", "a.zip", "a.7z", "a.rar", "a.cb7"}) QVERIFY2(MayHoldBook(Name), Name);
    const auto Failed = ReadBook(Dir.filePath("text.cbz")); QVERIFY(!Failed.HasValue()); QCOMPARE(Failed.Failure().code_, std::string("comic-book-format"));
    QCOMPARE(ReadBook(Dir.filePath("none.cbz")).Failure().code_, std::string("comic-book-not-found"));
    // Only the entry in the root counts. A broken one is reported with its line.
    const auto Path = makeBook(Dir.path(), "broken.cbz", "zip", "<ComicInfo>\n<Title>"); QVERIFY(!Path.isEmpty());
    const auto Broken = ReadBook(Path); QVERIFY(Broken.HasValue()); QVERIFY(Broken.Value().HasInfo()); QVERIFY(!Broken.Value().info_); QCOMPARE(Broken.Value().failure_.line_, 2);
    QTemporaryDir Input; QVERIFY(QDir(Input.path()).mkpath("sub")); QVERIFY(put(Input.filePath("sub/ComicInfo.xml"), sample())); QVERIFY(put(Input.filePath("sub/2.jpg"), "2")); QVERIFY(put(Input.filePath("sub/10.jpg"), "10"));
    ArchiveUpdate Create{Dir.filePath("nested.zip").toStdString(), Input.path().toStdString(), {"sub/10.jpg", "sub/2.jpg", "sub/ComicInfo.xml"}}; Create.creation_ = hc::plugins::ArchiveCreationOptions{5, false};
    QVERIFY(MakeBookBackend()->Update(Create, {}).HasValue());
    const auto Nested = ReadBook(Dir.filePath("nested.zip")); QVERIFY(Nested.HasValue()); QVERIFY(!Nested.Value().HasInfo()); QCOMPARE(Nested.Value().nested_, QStringList("sub/ComicInfo.xml"));
    QCOMPARE(Nested.Value().images_.size(), 2); QCOMPARE(Nested.Value().images_.front().name_, "sub/2.jpg");
}

void ComicTests::busyArchive()
{
    // Another program holds the file for a moment and does not let it be replaced.
    QTemporaryDir Dir, Input; const auto Path = makeBook(Dir.path(), "busy.cbz", "zip"); QVERIFY(!Path.isEmpty()); QVERIFY(put(Input.filePath("ComicInfo.xml"), sample()));
    const auto Held = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr); QVERIFY(Held != INVALID_HANDLE_VALUE);
    std::atomic<bool> Free = false; std::jthread Holder([&] { Sleep(700); Free = true; CloseHandle(Held); });
    ArchiveUpdate Add{Path.toStdString(), Input.path().toStdString(), {"ComicInfo.xml"}}; const auto Done = MakeBookBackend()->Update(Add, {});
    QVERIFY2(Done.HasValue(), Done.HasValue() ? "" : Done.Failure().code_.c_str()); QVERIFY(Free); QVERIFY(ReadBook(Path).Value().HasInfo()); QCOMPARE(QDir(Dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList("busy.cbz"));
}

void ComicTests::archiveSave_data()
{
    QTest::addColumn<QString>("Name"); QTest::addColumn<QString>("Format"); QTest::addColumn<bool>("ReadOnly");
    QTest::newRow("cbz") << QStringLiteral("책 01권.cbz") << "zip" << false; QTest::newRow("cb7") << QStringLiteral("책 01권.cb7") << "7z" << false;
    QTest::newRow("zip") << "book.zip" << "zip" << false; QTest::newRow("7z in cbz") << "book.cbz" << "7z" << false;
    QTest::newRow("read-only") << "book.cbz" << "zip" << true;
}
void ComicTests::archiveSave()
{
    QFETCH(QString, Name); QFETCH(QString, Format); QFETCH(bool, ReadOnly); QTemporaryDir Dir;
    const auto Path = makeBook(Dir.path(), Name, Format); QVERIFY(!Path.isEmpty()); const auto Pages = pagesOf(Path); QCOMPARE(Pages.size(), 4);
    if (ReadOnly) QVERIFY(QFile::setPermissions(Path, QFileDevice::ReadOwner));
    const auto Attributes = [&] { return GetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16())); }; const auto Before = Attributes();
    const auto Restore = qScopeGuard([&] { QFile::setPermissions(Path, QFileDevice::ReadOwner | QFileDevice::WriteOwner); });
    auto First = ReadBook(Path); QVERIFY(First.HasValue()); QVERIFY(!First.Value().HasInfo()); QCOMPARE(First.Value().images_.size(), 3); QCOMPARE(First.Value().images_[2].name_, "010.jpg");
    // Add.
    QCOMPARE(write(editOf(First.Value(), sample())), QString{});
    auto Second = ReadBook(Path); QVERIFY(Second.HasValue()); QCOMPARE(Second.Value().infoEntry_, InfoFileName); QCOMPARE(Second.Value().infoBytes_, sample()); QVERIFY(Second.Value().info_);
    QCOMPARE(pagesOf(Path), Pages); QCOMPARE(Attributes(), Before); QCOMPARE(leftovers(Dir.path()), QStringList{});
    // Change it and add a cover. The time stays when asked to.
    auto Edit = editOf(Second.Value(), sample("B")); Edit.cover_ = BookCover{noise(5000, 9), "jpg", 10, 10}; Edit.keepTime_ = !ReadOnly; BookChange Change;
    QCOMPARE(write(Edit, &Change), QString{}); QCOMPARE(Change.coverEntry_, "000_cover.jpg");
    auto Third = ReadBook(Path); QVERIFY(Third.HasValue()); QCOMPARE(Third.Value().images_.front().name_, "000_cover.jpg"); QCOMPARE(Third.Value().infoBytes_, sample("B"));
    if (!ReadOnly) QCOMPARE(Third.Value().revision_.modified_, Second.Value().revision_.modified_);
    const auto Cover = ReadBookEntry(Path, "000_cover.jpg", 1 << 20); QVERIFY(Cover.HasValue()); QCOMPARE(Cover.Value(), noise(5000, 9));
    // Take both out again.
    Edit = editOf(Third.Value(), std::nullopt); Edit.remove_ << "000_cover.jpg"; QCOMPARE(write(Edit), QString{});
    const auto Last = ReadBook(Path); QVERIFY(Last.HasValue()); QVERIFY(!Last.Value().HasInfo()); QCOMPARE(pagesOf(Path), Pages); QCOMPARE(Attributes(), Before); QCOMPARE(leftovers(Dir.path()), QStringList{});
    // Another spelling is replaced by the name servers look for.
    if (ReadOnly) return;
    const auto Lower = makeBook(Dir.path(), "lower." + Name.section('.', -1), Format, sample(), "comicinfo.xml"); QVERIFY(!Lower.isEmpty());
    const auto Found = ReadBook(Lower); QVERIFY(Found.HasValue()); QCOMPARE(Found.Value().infoEntry_, "comicinfo.xml");
    QCOMPARE(write(editOf(Found.Value(), sample("C"))), QString{}); const auto Renamed = ReadBook(Lower); QVERIFY(Renamed.HasValue()); QCOMPARE(Renamed.Value().infoEntry_, InfoFileName); QCOMPARE(Renamed.Value().infoBytes_, sample("C"));
}

void ComicTests::folderSave()
{
    QTemporaryDir Dir; for (const auto* Name : {"2.png", "10.png", "Thumbs.db"}) QVERIFY(put(Dir.filePath(Name), Name));
    auto Now = ReadBook(Dir.path()); QVERIFY(Now.HasValue()); QCOMPARE(Now.Value().kind_, BookKind::Folder); QCOMPARE(Now.Value().images_.size(), 2); QCOMPARE(Now.Value().images_.front().name_, "2.png");
    auto Edit = editOf(Now.Value(), sample()); Edit.cover_ = BookCover{"cover", "png", 1, 1}; BookChange Change; QCOMPARE(write(Edit, &Change), QString{});
    QCOMPARE(bytesOf(Dir.filePath("ComicInfo.xml")), sample()); QCOMPARE(bytesOf(Dir.filePath(Change.coverEntry_)), QByteArray("cover"));
    // The file changed after it was read.
    QCOMPARE(write(Edit), "comic-info-changed"); Now = ReadBook(Dir.path()); QVERIFY(Now.HasValue()); QVERIFY(Now.Value().info_);
    Edit = editOf(Now.Value(), std::nullopt); Edit.remove_ << Change.coverEntry_; QCOMPARE(write(Edit), QString{});
    QVERIFY(!QFileInfo::exists(Dir.filePath("ComicInfo.xml"))); QCOMPARE(QDir(Dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 3);
}

void ComicTests::encryptedArchive()
{
    const auto Cli = QDir(root_).filePath("../sevenzip-tools/official/7z.exe"); QVERIFY(QFileInfo::exists(Cli)); QTemporaryDir Dir, Input;
    QVERIFY(put(Input.filePath("1.jpg"), noise(3000, 4))); QVERIFY(put(Input.filePath("ComicInfo.xml"), sample())); const auto Path = Dir.filePath("secret.cbz");
    QProcess Process; Process.setWorkingDirectory(Input.path()); Process.start(Cli, {"a", "-tzip", "-psecret", "-mem=AES256", "-y", Path, "*"}); QVERIFY(Process.waitForFinished(30000)); QCOMPARE(Process.exitCode(), 0);
    QVERIFY(!ReadBook(Path).HasValue());
    OperationContext Context; int Asked = 0;
    Context.passwordPrompt_ = [&](const std::string&, unsigned, const OperationContext&) -> Result<Password> { ++Asked; return Password("secret"); };
    const auto Now = ReadBook(Path, Context); QVERIFY2(Now.HasValue(), Now.HasValue() ? "" : Now.Failure().code_.c_str()); QVERIFY(Asked); QVERIFY(Now.Value().encrypted_); QVERIFY(Now.Value().info_);
    BookWriter Writer(editOf(Now.Value(), sample("B"))); const auto Prepared = Writer.Prepare(Context); QVERIFY2(Prepared.HasValue(), Prepared.HasValue() ? "" : Prepared.Failure().code_.c_str());
    QVERIFY(Writer.Commit(Context).HasValue()); const auto Next = ReadBook(Path, Context); QVERIFY(Next.HasValue()); QCOMPARE(Next.Value().infoBytes_, sample("B"));
}

void ComicTests::rarSidecar()
{
    QTemporaryDir Dir; const auto Path = Dir.filePath("book.cbr"); QVERIFY(QFile::copy(QDir(root_).filePath("test_read_format_rar5_compressed.rar"), Path)); const auto Bytes = bytesOf(Path);
    auto Now = ReadBook(Path); QVERIFY2(Now.HasValue(), Now.HasValue() ? "" : Now.Failure().code_.c_str()); QVERIFY(!Now.Value().Writable());
    auto Edit = editOf(Now.Value(), sample()); QCOMPARE(write(Edit), "comic-book-read-only-format"); QCOMPARE(bytesOf(Path), Bytes);
    Edit.sidecar_ = true; QCOMPARE(write(Edit), QString{}); QCOMPARE(bytesOf(Dir.filePath("book.xml")), sample()); QCOMPARE(bytesOf(Path), Bytes);
    Now = ReadBook(Path); QVERIFY(Now.HasValue()); QVERIFY(!Now.Value().HasInfo()); QVERIFY(Now.Value().info_); QVERIFY(!Now.Value().sidecar_.isEmpty());
    // A foreign XML file is neither read nor replaced.
    QVERIFY(put(Dir.filePath("book.xml"), "<other/>")); Now = ReadBook(Path); QVERIFY(Now.HasValue()); QVERIFY(!Now.Value().info_); QVERIFY(Now.Value().sidecar_.isEmpty());
    Edit = editOf(Now.Value(), sample()); Edit.sidecar_ = true; QCOMPARE(write(Edit), "comic-sidecar-occupied"); QCOMPARE(bytesOf(Dir.filePath("book.xml")), QByteArray("<other/>"));
}

void ComicTests::staleBook()
{
    QTemporaryDir Dir; const auto Path = makeBook(Dir.path(), "a.cbz", "zip"); const auto Now = ReadBook(Path); QVERIFY(Now.HasValue());
    { QFile File(Path); QVERIFY(File.open(QIODevice::Append)); File.write("x"); } QCOMPARE(write(editOf(Now.Value(), sample())), "comic-book-changed");
    const auto Other = makeBook(Dir.path(), "b.cbz", "zip"); const auto Open = ReadBook(Other); QVERIFY(Open.HasValue()); const auto Bytes = bytesOf(Other);
    const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Other.utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); QVERIFY(Handle != INVALID_HANDLE_VALUE);
    const auto Code = write(editOf(Open.Value(), sample())); CloseHandle(Handle); QCOMPARE(Code, "win32:32"); QCOMPARE(bytesOf(Other), Bytes); QCOMPARE(leftovers(Dir.path()), QStringList{});
}

void ComicTests::saveJob()
{
    QTemporaryDir Dir, Store; SaveRequest Request; Request.history_ = Store.filePath("history"); QStringList Paths; QList<QByteArray> Before; Request.run_ = ComicHistory::NewRun();
    for (int I = 0; I < 4; ++I)
    {
        Paths << makeBook(Dir.path(), QStringLiteral("책 %1권.cbz").arg(I + 1), "zip", I == 1 ? sample("old") : QByteArray{}); const auto Now = ReadBook(Paths.back()); QVERIFY(Now.HasValue());
        auto Edit = editOf(Now.Value(), sample("new" + QString::number(I))); if (!I) Edit.cover_ = BookCover{noise(1000, 7), "jpg", 1, 1}; Request.edits_ << Edit; Before << Now.Value().infoBytes_;
    }
    const auto Pages = pagesOf(Paths[0]);
    const auto Held = CreateFileW(reinterpret_cast<LPCWSTR>(Paths[2].utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); QVERIFY(Held != INVALID_HANDLE_VALUE);
    const auto Run = Request.run_; const auto Result = runJob(PrepareComicSave(std::move(Request))); CloseHandle(Held);
    // One failed item makes the whole job Failed; the others are saved.
    QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Result.items_.size(), std::size_t(4)); QCOMPARE(Result.snapshot_.completedItems_, 3u); QCOMPARE(Result.snapshot_.failedItems_, 1u);
    QVERIFY(Result.items_[2].status_ == ItemOutcome::Status::Failed); QCOMPARE(Result.items_[2].error_->code_, std::string("win32:32"));
    QCOMPARE(Result.snapshot_.progress_.bytesDone_, Result.snapshot_.progress_.bytesTotal_.value_or(0)); QCOMPARE(Result.snapshot_.metadata_.kind_, JobKind::ComicInfoSave);
    const ComicHistory History(Store.filePath("history")); QCOMPARE(History.Runs(), QStringList(Run)); const auto Records = History.Read(Run); QCOMPARE(Records.size(), 4);
    QCOMPARE(Records[0].cover_, "000_cover.jpg"); QCOMPARE(Records[1].before_, sample("old")); QVERIFY(Records[1].state_ == HistoryRecord::State::Done); QVERIFY(Records[2].state_ == HistoryRecord::State::Failed);
    // Someone edits the last book after the save.
    const auto Edited = ReadBook(Paths[3]); QVERIFY(Edited.HasValue()); QCOMPARE(write(editOf(Edited.Value(), sample("mine"))), QString{});
    const auto Undone = runJob(PrepareComicUndo({Store.filePath("history"), Run})); QCOMPARE(Undone.snapshot_.state_, JobState::Failed); QCOMPARE(Undone.items_.size(), std::size_t(3));
    QCOMPARE(Undone.snapshot_.completedItems_, 2u); QCOMPARE(Undone.items_[2].error_->code_, std::string("comic-info-changed"));
    for (int I : {0, 1}) { const auto Now = ReadBook(Paths[I]); QVERIFY(Now.HasValue()); QCOMPARE(Now.Value().infoBytes_, Before[I]); }
    QCOMPARE(pagesOf(Paths[0]), Pages); QCOMPARE(ReadBook(Paths[3]).Value().infoBytes_, sample("mine")); QCOMPARE(leftovers(Dir.path()), QStringList{});
    // Undo runs once.
    const auto Twice = PrepareComicUndo({Store.filePath("history"), Run, {0, 1}}); QVERIFY(!Twice.HasValue()); QCOMPARE(Twice.Failure().code_, std::string("comic-history-empty"));
}

void ComicTests::cancelledJob()
{
    QTemporaryDir Dir, Store; SaveRequest Request; Request.history_ = Store.path(); const auto Run = Request.run_; QStringList Paths;
    for (int I = 0; I < 12; ++I) { Paths << makeBook(Dir.path(), QString::number(I) + ".cbz", "zip"); const auto Now = ReadBook(Paths.back()); QVERIFY(Now.HasValue()); Request.edits_ << editOf(Now.Value(), sample()); }
    const auto Edits = Request.edits_;
    const auto Result = runJob(PrepareComicSave(std::move(Request)), [](JobScheduler& Scheduler, const std::string& Id) {
        for (int I = 0; I < 2000 && Scheduler.Snapshot(Id).Value().completedItems_ < 2; ++I) QThread::msleep(2);
        QVERIFY(Scheduler.Cancel(Id).HasValue());
    });
    QCOMPARE(Result.snapshot_.state_, JobState::Cancelled); QVERIFY(Result.items_.size() >= 2 && Result.items_.size() < 12); QCOMPARE(leftovers(Dir.path()), QStringList{});
    // Every book is either complete or untouched, and the rest can follow.
    SaveRequest Rest; Rest.history_ = Store.path(); int Saved = 0;
    for (int I = 0; I < 12; ++I) { const auto Now = ReadBook(Paths[I]); QVERIFY(Now.HasValue()); if (Now.Value().HasInfo()) ++Saved; else { QCOMPARE(Now.Value().revision_, Edits[I].revision_); Rest.edits_ << Edits[I]; } }
    QCOMPARE(Saved, int(Result.items_.size())); const auto Done = runJob(PrepareComicSave(std::move(Rest))); QCOMPARE(Done.snapshot_.state_, JobState::Completed); QCOMPARE(int(Done.snapshot_.completedItems_), 12 - Saved);
    for (const auto& Path : Paths) QVERIFY(ReadBook(Path).Value().HasInfo());
}

void ComicTests::historyExpires()
{
    QTemporaryDir Store; const ComicHistory History(Store.path()); HistoryRecord Record; Record.path_ = "a"; const auto Fresh = ComicHistory::NewRun();
    QVERIFY(History.Append("20260101-000000-000-aaaaaaaa", Record)); QVERIFY(History.Append(Fresh, Record)); QVERIFY(!History.Append("../x", Record));
    QVERIFY(put(Store.filePath("notes.jsonl"), "{}")); History.Expire(0); QCOMPARE(History.Runs().size(), 3); History.Expire(30); QVERIFY(History.Runs().contains(Fresh)); QCOMPARE(History.Runs().size(), 2);
    QVERIFY(QFileInfo::exists(Store.filePath("notes.jsonl")));
}

QTEST_GUILESS_MAIN(ComicTests)
