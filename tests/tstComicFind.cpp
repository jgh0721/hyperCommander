#include "stdafx.h"
#include "tstComicFind.hpp"
#include "comicLookupFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicBrowser.hpp"
#include "UniqueLibs/comic/comicForm.hpp"
#include "UniqueLibs/comic/comicMatch.hpp"
#include "UniqueLibs/comic/comicPanes.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QBuffer>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicFindTests, "hc.tests.comicFind")

using namespace comicFixture;

namespace
{
    struct Desk
    {
        QTemporaryDir store_, dir_; Host host_{store_.path()}; Port port_; ComicSettings settings_; std::shared_ptr<ComicSession> session_; ComicFinder* finder_ = nullptr; QStringList books_;
        explicit Desk(int Books = 1, const QByteArray& Info = {}, ComicSettings Settings = {}) : settings_(Settings)
        {
            port_.kmasReply_ = kmasList({kmasItem(Name + " 1")}); port_.yes24Reply_ = yes24List(12);
            const auto Folder = QStringLiteral("[한여울] %1 1-12 (완)").arg(Name); QDir(dir_.path()).mkpath(Folder);
            for (int I = 1; I <= Books; ++I) books_ << makePictures(dir_.filePath(Folder), QStringLiteral("%1 %2권.cbz").arg(Name).arg(I, 2, 10, QChar('0')), {60, 90}, 4, Info);
            session_ = std::make_shared<ComicSession>(&host_, settings_); finder_ = new ComicFinder(session_.get(), &port_);
        }
        bool Open(const QStringList& Books) { session_->Select(Books); return waitReady(*session_); }
        bool Open() { return Open(books_); }
        bool Wait(ComicFinder::State State) { return QTest::qWaitFor([&] { return finder_->Now() == State; }, 5000); }
        QString Text(Key Id) const { return session_->View(Id).text_; }
        QString Text(int Book, Key Id) const { return session_->ViewOne(books_[Book], Id).text_; }
    };
    template <class Kind> Kind* child(QWidget& Of, const char* Id) { return Of.findChild<Kind*>(Id); }
    QStringList buttons(const QWidget* Of) { QStringList Out; for (auto* Button : Of->findChildren<QAbstractButton*>()) if (!Button->isHidden()) Out << Button->text(); return Out; }
    void press(QWidget* Of, const QString& Text) { for (auto* Button : Of->findChildren<QAbstractButton*>()) if (!Button->isHidden() && Button->text() == Text) { Button->click(); return; } QFAIL(qPrintable(Text)); }

    // A page of the site, as its reader reports it.
    QJsonObject sitePage(const QString& Book, int Volume, const QString& Title = Name, const QString& Writer = QStringLiteral("한여울"), int Count = 12)
    {
        const auto Row = [&](int I) { return QJsonObject{{"bookId", QString::number(100 + I)}, {"title", QStringLiteral("%1 %2권").arg(Title).arg(I)}}; };
        QJsonArray List; for (int I = 1; I <= Count; ++I) List << Row(I);
        const QJsonArray Cells{QJsonObject{{"cell__BookDetailHomeHeader", QJsonObject{{"information", QJsonObject{{"bookId", Book}, {"title", QJsonObject{{"title", QStringLiteral("%1 %2권").arg(Title).arg(Volume)}}},
                {"series", QJsonObject{{"id", "100"}, {"openedBookCount", Count}, {"property", QJsonObject{{"title", Title}, {"is_serial_complete", true}}}}}, {"authorGroups", QJsonArray{QJsonObject{{"title", QStringLiteral("글/그림")}, {"authors", QJsonArray{QJsonObject{{"name", Writer}}}}}}}}}}}},
            QJsonObject{{"cell__BookDetailHomeEpisodeBookList", QJsonObject{{"books", List}}}}};
        const auto Next = QJsonDocument(QJsonObject{{"props", QJsonObject{{"pageProps", QJsonObject{{"sectionProps", QJsonObject{{"gridQuery", QJsonObject{{"riGrid", QJsonObject{{"grid", QJsonObject{{"cells", Cells}}}}}}}}}}}}}}).toJson(QJsonDocument::Compact);
        const auto Linked = QStringLiteral(R"({"@type":"Book","url":"https://ridibooks.com/books/%1","publisher":{"name":"예시출판"},"datePublished":"2024-%2-15"})").arg(Book).arg(Volume, 2, 10, QChar('0'));
        return {{"type", "page"}, {"url", "https://ridibooks.com/books/" + Book}, {"ok", true}, {"back", true}, {"forward", false}, {"values", QJsonObject{{"next", QString::fromUtf8(Next)}, {"linked", QJsonArray{Linked}}, {"check", false}}}};
    }
    QJsonObject siteSearch(const QJsonArray& Books)
    {
        const QJsonArray Cells{QJsonObject{{"cell__SearchBookListWithTab", QJsonObject{{"books", Books}}}}};
        const auto Next = QJsonDocument(QJsonObject{{"props", QJsonObject{{"pageProps", QJsonObject{{"gridData", QJsonObject{{"riGrid", QJsonObject{{"grid", QJsonObject{{"cells", Cells}}}}}}}}}}}}).toJson(QJsonDocument::Compact);
        return {{"type", "page"}, {"url", "https://ridibooks.com/search?q=a"}, {"ok", true}, {"values", QJsonObject{{"next", QString::fromUtf8(Next)}, {"check", false}}}};
    }
    QJsonObject siteHit(const QString& Id, const QString& Title, int Count) { return {{"id", Id}, {"title", QJsonObject{{"main", Title}}}, {"authors", QJsonArray{QJsonObject{{"name", QStringLiteral("한여울")}, {"role", "AUTHOR"}}}}, {"series", QJsonObject{{"openedBookCount", Count}}}}; }
}

void ComicFindTests::fillsOneBook()
{
    Desk Now; QVERIFY(Now.Open()); QCOMPARE(Now.finder_->Now(), ComicFinder::State::Idle); QCOMPARE(Now.finder_->Query(), Name + QStringLiteral(" 한여울"));
    Now.finder_->SearchOnce(); QCOMPARE(Now.finder_->Now(), ComicFinder::State::Searching); QVERIFY(Now.Wait(ComicFinder::State::Found));
    QCOMPARE(Now.port_.calls_.size(), 2); QVERIFY(Now.port_.calls_[0].path_.startsWith("/openapi/search/bookAndWebtoonList?title=" + QUrl::toPercentEncoding(Name) + "&")); QVERIFY(Now.port_.calls_[1].path_.contains(QUrl::toPercentEncoding(QStringLiteral("한여울"))));
    QCOMPARE(Now.finder_->Works().size(), 1); QCOMPARE(Now.finder_->Chosen(), 0); QCOMPARE(Now.finder_->Works()[0].services_, (QStringList{QStringLiteral("만화규장각"), "YES24"}));
    QCOMPARE(Now.Text(Key::Publisher), QStringLiteral("예시출판")); QCOMPARE(Now.Text(Key::Date), "2024-01-15"); QCOMPARE(Now.Text(Key::Genre), QStringLiteral("판타지")); QCOMPARE(Now.Text(Key::AgeRating), "Everyone"); QCOMPARE(Now.Text(Key::Volume), "1");
    QCOMPARE(Now.session_->View(Key::Publisher).source_, QStringLiteral("만화규장각")); QCOMPARE(Now.session_->View(Key::Date).source_, QStringLiteral("YES24 · 1권")); QCOMPARE(Now.session_->View(Key::Volume).source_, QStringLiteral("파일 이름"));
    // A Korean comic reads from the left. The services tell no number of volumes, and the introduction is left out.
    QCOMPARE(Now.Text(Key::Manga), "No"); QVERIFY(Now.Text(Key::Count).isEmpty()); QVERIFY(Now.Text(Key::Summary).isEmpty());
    QCOMPARE(Now.Text(Key::Web), "https://www.yes24.com/product/goods/1001"); QCOMPARE(Now.session_->Single()->Value(Field::Notes), "[YES24 (1001)] HyperCommander");
    // The same work is not looked up again, and going back brings the guesses.
    Now.finder_->SearchOnce(); QCOMPARE(Now.port_.calls_.size(), 2); Now.session_->ForgetFound(Now.books_[0]); QVERIFY(Now.Text(Key::Publisher).isEmpty()); QCOMPARE(Now.Text(Key::Series), Name); QCOMPARE(Now.session_->View(Key::Creators).source_, QStringLiteral("폴더 이름"));
    // Saving writes them.
    Now.finder_->Fill(); QVERIFY(Now.session_->Save(Now.books_)); QTRY_VERIFY_WITH_TIMEOUT(!Now.session_->Saving(), 20000); QVERIFY(waitReady(*Now.session_)); const auto Written = ReadBook(Now.books_[0]).Value().info_; QVERIFY(Written);
    QCOMPARE(Written->Value(Field::Publisher), QStringLiteral("예시출판")); QCOMPARE(Written->Value(Field::Year), "2024"); QCOMPARE(Written->Value(Field::Manga), "No"); QVERIFY(Written->Value(Field::Notes).contains("YES24"));
    // Now the document names its page.
    QCOMPARE(Now.finder_->LinkedPage(), QUrl("https://www.yes24.com/product/goods/1001"));
}

void ComicFindTests::severalFollow()
{
    Desk Now(5); QVERIFY(Now.Open(Now.books_.mid(0, 3))); Now.finder_->SearchOnce(); QVERIFY(Now.Wait(ComicFinder::State::Found)); QCOMPARE(Now.finder_->Linked(), 3);
    for (int I = 0; I < 3; ++I) { QCOMPARE(Now.Text(I, Key::Date), QStringLiteral("2024-0%1-15").arg(I + 1)); QCOMPARE(Now.Text(I, Key::Volume), QString::number(I + 1)); }
    // The next files are the same work: no question, no request.
    const auto Before = Now.port_.calls_.size(); QVERIFY(Now.Open(Now.books_.mid(3))); QCOMPARE(Now.finder_->Now(), ComicFinder::State::Found); QCOMPARE(Now.Text(3, Key::Date), "2024-04-15"); QCOMPARE(Now.Text(4, Key::Publisher), QStringLiteral("예시출판")); QCOMPARE(Now.port_.calls_.size(), Before);
    // One volume further for every file; after the last one from the start again.
    QVERIFY(Now.Open()); Now.finder_->Shift(); QCOMPARE(Now.finder_->VolumeOf(Now.books_[0]), 2); QCOMPARE(Now.Text(0, Key::Date), "2024-02-15"); QCOMPARE(Now.Text(0, Key::Volume), "2"); QCOMPARE(Now.session_->ViewOne(Now.books_[0], Key::Volume).source_, QStringLiteral("권 연결"));
    for (int I = 0; I < 7; ++I) Now.finder_->Shift(); QCOMPARE(Now.finder_->VolumeOf(Now.books_[0]), 1); QCOMPARE(Now.Text(0, Key::Volume), "1"); QCOMPARE(Now.Text(4, Key::Date), "2024-05-15");
    // Filling a hundred values tells the forms one time.
    QSignalSpy Told(Now.session_.get(), &ComicSession::changed); Now.finder_->Fill(); QCOMPARE(Told.size(), 1);
    // Files of two works cannot be looked up together.
    const auto Other = makePictures(Now.dir_.path(), QStringLiteral("[서이안] 강철의 정원사 01권.cbz"), {60, 90}, 4); QVERIFY(Now.Open({Now.books_[0], Other})); QVERIFY(!Now.finder_->OneWork()); QCOMPARE(Now.finder_->Now(), ComicFinder::State::Idle);
}

void ComicFindTests::states()
{
    using State = ComicFinder::State;
    { Desk Now; Now.port_.kmas_ = Now.port_.yes24_ = false; QVERIFY(Now.Open()); QCOMPARE(Now.finder_->Now(), State::NoKey); Now.finder_->SearchOnce(); QVERIFY(Now.port_.calls_.isEmpty()); }
    {
        // Nothing with the author: once more with the title alone.
        Desk Now; Now.port_.kmasReply_ = kmasList({}); Now.port_.yes24Reply_ = yes24List(0); QVERIFY(Now.Open()); Now.finder_->Search(); QVERIFY(Now.Wait(State::Nothing)); QCOMPARE(Now.port_.Count(LookupPort::Service::Yes24), 2); QVERIFY(!Now.port_.calls_.last().path_.contains(QUrl::toPercentEncoding(QStringLiteral("한여울")))); QCOMPARE(Now.finder_->Query(), Name + QStringLiteral(" 한여울"));
    }
    { Desk Now; Now.port_.error_ = "tag-online-reconnect"; QVERIFY(Now.Open()); Now.finder_->Search(); QVERIFY(Now.Wait(State::Failed)); QVERIFY(Now.finder_->Reason().contains(QStringLiteral("만화규장각: 키를"))); QVERIFY(Now.finder_->Reason().contains("YES24")); }
    {
        // One service fails, the other one answers: its results count and the failure is told.
        Desk Now; Now.port_.kmasReply_ = QStringLiteral(R"({"result":{"resultState":"error","resultMessage":"잘못된 키 값 입니다. "}})").toUtf8(); QVERIFY(Now.Open()); Now.finder_->Search(); QVERIFY(Now.Wait(State::Found)); QVERIFY(Now.finder_->Reason().contains(QStringLiteral("만화규장각"))); QCOMPARE(Now.Text(Key::Date), "2024-01-15");
    }
    { Desk Now; Now.port_.hold_ = true; QVERIFY(Now.Open()); Now.finder_->Search(); QCOMPARE(Now.finder_->Now(), State::Searching); Now.finder_->Stop(); QCOMPARE(Now.finder_->Now(), State::Idle); QCOMPARE(Now.port_.cancelled_, 1); }
    {
        // The document names the page of the book: nothing is looked up until the user wants another work.
        Desk Now(1, "<ComicInfo><Series>a</Series><Web>https://ridibooks.com/books/123</Web></ComicInfo>"); QVERIFY(Now.Open()); QCOMPARE(Now.finder_->Now(), State::Linked); Now.finder_->SearchOnce(); QVERIFY(Now.port_.calls_.isEmpty());
        QSignalSpy Asked(Now.finder_, &ComicFinder::browserRequested); Now.finder_->OpenBrowser(false); QCOMPARE(Asked.size(), 1); QCOMPARE(Asked[0][1].toUrl(), QUrl("https://ridibooks.com/books/123"));
        Now.finder_->Unlink(); QVERIFY(Now.finder_->Now() == State::Searching || Now.finder_->Now() == State::Found); QVERIFY(!Now.port_.calls_.isEmpty());
    }
    {
        Desk Now; QVERIFY(Now.Open()); QSignalSpy Asked(Now.finder_, &ComicFinder::browserRequested); Now.finder_->SetWhere(ComicSettings::Finder::Ridi); QCOMPARE(Now.finder_->Now(), State::Pick); Now.finder_->Search(QStringLiteral("고양이")); QCOMPARE(Asked.size(), 1); QCOMPARE(Asked[0][0].toString(), QStringLiteral("고양이")); QCOMPARE(Asked[0][2].toBool(), false);
        Now.finder_->SetCheck(); QCOMPARE(Now.finder_->Now(), State::Check); QVERIFY(Now.port_.calls_.isEmpty());
        // Accepted in the browser.
        const auto Page = sitePage("101", 1); const auto Read = ParseRidi(QUrl(Page["url"].toString()), Page["values"].toObject()); QCOMPARE(Read.kind_, RidiPage::Kind::Work); Now.finder_->Take(Read.books_); QCOMPARE(Now.finder_->Now(), State::Found); QCOMPARE(Now.Text(Key::Count), "12"); QCOMPARE(Now.Text(Key::Date), "2024-01-15"); QCOMPARE(Now.Text(Key::Web), "https://ridibooks.com/books/101"); QCOMPARE(Now.session_->Single()->Value(Field::Notes), "[RIDI (101)] HyperCommander");
    }
    {
        // The program reads the results itself.
        ComicSettings Direct; Direct.finder_ = ComicSettings::Finder::Ridi; Direct.ridiMode_ = ComicSettings::RidiMode::Direct; Desk Now(1, {}, Direct); QVERIFY(Now.Open()); Now.finder_->SearchOnce(); QCOMPARE(Now.finder_->Now(), State::Pick);
        QSignalSpy Asked(Now.finder_, &ComicFinder::browserRequested); Now.finder_->Search(); QCOMPARE(Asked.size(), 1); QCOMPARE(Asked[0][2].toBool(), true); QCOMPARE(Now.finder_->Now(), State::Searching);
        const auto Page = siteSearch({siteHit("100", Name, 12), siteHit("300", Name + QStringLiteral(" [연재]"), 96)}); Now.finder_->Offer(ParseRidi(QUrl(Page["url"].toString()), Page["values"].toObject()).books_); QCOMPARE(Now.finder_->Now(), State::Found); QCOMPARE(Now.finder_->Works().size(), 2); QCOMPARE(Now.finder_->Chosen(), 0); QCOMPARE(Now.Text(Key::Creators), QStringLiteral("한여울"));
        Now.finder_->Search(); Now.finder_->Fail("x"); QCOMPARE(Now.finder_->Now(), State::Failed); QCOMPARE(Now.finder_->Reason(), "x");
        // Results which come after that are late.
        Now.finder_->Offer(ParseRidi(QUrl(Page["url"].toString()), Page["values"].toObject()).books_); QCOMPARE(Now.finder_->Now(), State::Failed);
    }
}

void ComicFindTests::closeScores()
{
    // Two works which fit equally well: the user has to choose, and saving waits.
    Desk Now; auto Second = QJsonDocument::fromJson(yes24List(12, Name + QStringLiteral(" 완전판"))).object(); auto Both = QJsonDocument::fromJson(yes24List(12)).object(); auto Data = Both["data"].toObject(); auto Items = Data["items"].toArray(); for (const auto& One : Second["data"].toObject()["items"].toArray()) Items << One; Data["items"] = Items; Both["data"] = Data;
    Now.port_.kmasReply_ = kmasList({}); Now.port_.yes24Reply_ = QJsonDocument(Both).toJson(); QVERIFY(Now.Open()); Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); QCOMPARE(Now.finder_->Works().size(), 2); QCOMPARE(Now.finder_->Chosen(), -1); QVERIFY(Now.finder_->Undecided()); QVERIFY(Now.Text(Key::Date).isEmpty());
    FinderResults View(Now.finder_, CandidateList::Look::Rows); QVERIFY(child<QLabel>(View, "comicFinderWarning")->text().contains("5%")); Now.finder_->Choose(1); QVERIFY(!Now.finder_->Undecided()); QCOMPARE(Now.Text(Key::Date), "2024-01-15"); QVERIFY(!child<QLabel>(View, "comicFinderWarning")->text().contains("5%"));
}

void ComicFindTests::userValuesStay()
{
    Desk Now; Now.port_.yes24Reply_ = yes24List(12, Name, QStringLiteral("다른이")); QVERIFY(Now.Open()); Now.session_->Edit(Key::Publisher, QStringLiteral("내 출판사")); Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); Now.finder_->Choose(0);
    QCOMPARE(Now.Text(Key::Publisher), QStringLiteral("내 출판사"));
    // A document keeps its values, too: only what is empty is filled.
    Desk Old(1, QStringLiteral("<ComicInfo><Series>%1</Series><Publisher>옛 출판사</Publisher><Manga>YesAndRightToLeft</Manga></ComicInfo>").arg(Name).toUtf8()); QVERIFY(Old.Open()); Old.finder_->SearchOnce(); QVERIFY(Old.port_.calls_.isEmpty()); Old.finder_->Search(); QVERIFY(Old.Wait(ComicFinder::State::Found));
    QCOMPARE(Old.Text(Key::Publisher), QStringLiteral("옛 출판사")); QCOMPARE(Old.Text(Key::Manga), "YesAndRightToLeft"); QCOMPARE(Old.Text(Key::Date), "2024-01-15");
}

void ComicFindTests::searchBar()
{
    Desk Now; QVERIFY(Now.Open()); QWidget Window; auto* Box = new QVBoxLayout(&Window); auto* Bar = new FinderBar(Now.finder_); Box->addWidget(Bar); Window.show(); Window.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&Window)); auto* Words = Bar->Words();
    int Saves = 0; struct Filter : QObject { int* count_; bool eventFilter(QObject*, QEvent* Event) override { if (Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Return) ++*count_; return false; } } Watch; Watch.count_ = &Saves; Window.installEventFilter(&Watch);
    QCOMPARE(Words->text(), Name + QStringLiteral(" 한여울")); Words->setFocus(); Words->selectAll(); QTest::keyClicks(Words, "cat"); QTest::keyClick(Words, Qt::Key_Return); QCOMPARE(Saves, 0); QCOMPARE(Now.finder_->Query(), "cat"); QVERIFY(Now.port_.calls_.first().path_.contains("title=cat&")); QVERIFY(QTest::qWaitFor([&] { return Now.finder_->Now() != ComicFinder::State::Searching; })); QCOMPARE(Words->text(), "cat");
    // In a narrow panel the words keep the whole line.
    Window.resize(330, 200); QTRY_VERIFY(Bar->Where()->y() > Words->y()); QCOMPARE(Words->width(), Bar->width()); Window.resize(600, 200); QTRY_COMPARE(Bar->Where()->y(), Words->y()); QVERIFY(Words->width() > 300);
    // Ctrl+Enter still belongs to the form.
    QTest::keyClick(Words, Qt::Key_Return, Qt::ControlModifier); QCOMPARE(Saves, 1);
    Bar->Where()->setCurrentIndex(1); emit Bar->Where()->activated(1); QCOMPARE(Now.finder_->Where(), ComicSettings::Finder::Ridi);
    // Files of several works have nothing to look up.
    const auto Other = makePictures(Now.dir_.path(), QStringLiteral("[서이안] 강철의 정원사 01권.cbz"), {60, 90}, 4); QVERIFY(Now.Open({Now.books_[0], Other})); QVERIFY(!Words->isEnabled()); QVERIFY(Words->text().isEmpty());
}

void ComicFindTests::candidateList()
{
    Desk Now; Now.port_.kmasReply_ = kmasList({kmasItem(Name + " 1"), kmasItem(Name, true)}); Now.port_.picture_ = picture({100, 150}); QVERIFY(Now.Open()); FinderResults View(Now.finder_, CandidateList::Look::Rows); View.resize(520, 200); View.show(); QVERIFY(View.isHidden() || !View.List()->isVisible());
    Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); View.show(); QVERIFY(View.List()->isVisible()); QVERIFY(!View.Notice()->isVisible()); QCOMPARE(View.List()->model()->rowCount(), 2); QCOMPARE(View.List()->currentIndex().row(), 0);
    QVERIFY(View.List()->model()->index(0, 0).data().toString().contains(QStringLiteral("일치율 100%"))); QVERIFY(View.List()->sizeHint().height() >= 112);
    // YES24 wants its name and a link.
    const auto Credit = child<QLabel>(View, "comicCredit")->text(); QVERIFY(Credit.contains("YES24")); QVERIFY(Credit.contains("https://www.yes24.com/product/goods/1001"));
    // The keyboard chooses the second one; the values change with it.
    View.List()->setFocus(); QTest::keyClick(View.List(), Qt::Key_Down); QCOMPARE(Now.finder_->Chosen(), 0); QTest::keyClick(View.List(), Qt::Key_Return); QCOMPARE(Now.finder_->Chosen(), 1); QVERIFY(Now.Text(Key::Date).isEmpty()); QVERIFY(Now.finder_->Work()->chapters_);
    View.grab(); QTRY_VERIFY(!Now.finder_->Cover(Now.finder_->Works()[0]).isNull()); QCOMPARE(Now.port_.Count(LookupPort::Service::Yes24, true), 1);
    for (const auto Look : {CandidateList::Look::Cards, CandidateList::Look::Table}) { FinderResults Other(Now.finder_, Look); Other.resize(640, 260); Other.show(); shoot(Other, Look == CandidateList::Look::Cards ? "find-cards" : "find-table"); QVERIFY(Other.List()->isVisible()); QTest::mouseClick(Other.List()->viewport(), Qt::LeftButton, {}, Other.List()->visualRect(Other.List()->model()->index(0, 0)).center()); QCOMPARE(Now.finder_->Chosen(), 0); }
    shoot(View, "find-rows");
}

void ComicFindTests::matchTab()
{
    Desk Now; QVERIFY(Now.Open()); MatchTab View(Now.session_.get(), Now.finder_); View.resize(700, 760); View.show(); QStringList Roles; for (const auto& Part : PartsOf(Now.session_->Items())) Roles << Part.text_ + '/' + Part.role_;
    QCOMPARE(Roles, (QStringList{QStringLiteral("[한여울]/작가 · 폴더"), Name + QStringLiteral("/제목"), QStringLiteral("01권/권"), QStringLiteral("(완)/완결")})); QVERIFY(!View.CanApply());
    Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); auto* Table = View.Values(); QVERIFY(Table->isVisible()); QVERIFY(!View.Links()->isVisible());
    const auto Row = [&](const QString& Head) { for (int I = 0; I < Table->rowCount(); ++I) if (Table->item(I, 0)->text() == Head) return I; return -1; };
    const int Date = Row(Caption(Key::Date)), About = Row(Caption(Key::Summary)); QVERIFY(Date >= 0); QVERIFY(About >= 0); QCOMPARE(Table->item(Date, 1)->text(), QStringLiteral("없음")); QCOMPARE(Table->item(Date, 2)->text(), "2024-01-15"); QCOMPARE(Table->item(Date, 0)->checkState(), Qt::Checked); QCOMPARE(Table->item(About, 0)->checkState(), Qt::Unchecked);
    QCOMPARE(View.Summary(), QStringLiteral("넣을 항목 %1개 중 %2개 선택").arg(Table->rowCount()).arg(Table->rowCount() - 1)); QVERIFY(View.CanApply()); shoot(View, "match-tab");
    // The user takes one out and another one in.
    Table->item(Date, 0)->setCheckState(Qt::Unchecked); Table->item(About, 0)->setCheckState(Qt::Checked); View.Apply(); QVERIFY(Now.Text(Key::Date).isEmpty()); QCOMPARE(Now.Text(Key::Summary), QStringLiteral("밤에만 문을 여는 서점"));
}

void ComicFindTests::linksTable()
{
    Desk Now(3); Now.port_.yes24Reply_ = yes24List(2); QVERIFY(Now.Open()); MatchTab View(Now.session_.get(), Now.finder_); View.resize(700, 760); View.show(); Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); Now.finder_->Choose(0, false);
    auto* Table = View.Links(); QVERIFY(Table->isVisible()); QCOMPARE(Table->rowCount(), 3); QCOMPARE(Table->item(1, 1)->text(), QStringLiteral("2권")); QCOMPARE(Table->item(1, 2)->text(), "2024-02-15"); QCOMPARE(Table->item(1, 3)->text(), QStringLiteral("연결됨")); QCOMPARE(Table->item(2, 3)->text(), QStringLiteral("작품 값만")); QCOMPARE(child<QLabel>(View, "comicLinkState")->text(), QStringLiteral("3개 중 2개 연결")); QCOMPARE(View.Summary(), QStringLiteral("작품은 한 번만 고릅니다")); shoot(View, "match-links");
}

void ComicFindTests::popupParts()
{
    // The place below the list, with the cards.
    Desk Now(4); QVERIFY(Now.Open()); ComicBar Bar(Now.session_); Bar.resize(700, 380); Bar.show(); QCOMPARE(Bar.Finder()->Words()->text(), Name + QStringLiteral(" 한여울")); QTRY_VERIFY(Bar.Results()->List()->isVisible()); QCOMPARE(Bar.Form()->InputFor(Key::Publisher)->Editor()->property("text").toString(), QStringLiteral("예시출판")); shoot(Bar, "bar-found");
    QCOMPARE(Bar.Finder()->Where()->currentIndex(), 0); Now.port_.error_ = "tag-online-limit"; Bar.Finder()->Start(); QTRY_VERIFY(buttons(Bar.Results()->Notice()).contains(QStringLiteral("다시 찾기"))); QVERIFY(Bar.Results()->Notice()->isVisible());
    // Moving on through the list asks no service.
    const auto Other = makePictures(Now.dir_.path(), QStringLiteral("[서이안] 강철의 정원사 01권.cbz"), {60, 90}, 4); const auto Before = Now.port_.calls_.size(); QVERIFY(Now.Open({Other})); QTest::qWait(30); QCOMPARE(Now.port_.calls_.size(), Before);
}

void ComicFindTests::browserOneWork()
{
    QList<QJsonObject> Sent; ComicBrowser View(new QWidget, [&](const QJsonObject& Message) { Sent << Message; }); ComicBrowser::Subject Wanted; Wanted.query_ = QStringLiteral("별빛 한여울"); Wanted.title_ = Name; Wanted.wanted_.title_ = Name; Wanted.wanted_.authors_ = {QStringLiteral("한여울")}; for (int I = 1; I <= 12; ++I) Wanted.wanted_.volumes_ << I; Wanted.files_ = FilesText(Wanted.wanted_); QCOMPARE(Wanted.files_, Name + QStringLiteral(" 01–12권"));
    View.resize(1200, 868); View.show(); View.Open({Wanted}); QCOMPARE(Sent.size(), 2); QCOMPARE(Sent[0]["type"].toString(), "reader"); QCOMPARE(Sent[1]["url"].toString(), QString::fromLatin1(RidiSearch(Wanted.query_).toEncoded()));
    auto* Use = child<QAbstractButton>(View, "comicUse"); const auto State = [&] { return child<QLabel>(View, "comicPageState")->text(); }; QVERIFY(!Use->isEnabled()); QVERIFY(State().contains(QStringLiteral("여는 중")));
    View.Report(siteSearch({siteHit("100", Name, 12)})); QVERIFY(State().startsWith(QStringLiteral("검색 결과 페이지"))); QVERIFY(!Use->isEnabled());
    View.Report({{"type", "loading"}, {"on", true}}); View.Report(sitePage("101", 1)); QCOMPARE(State(), QStringLiteral("작품 페이지입니다")); QVERIFY(Use->isEnabled()); QVERIFY(child<QLabel>(View, "comicMatchText")->text().contains(QStringLiteral("제목, 작가, 권수가 모두 같습니다"))); QCOMPARE(child<QLabel>(View, "comicVolumesRead")->text(), QStringLiteral("1권 페이지까지 읽음 · 1 / 12")); shoot(View, "browser");
    // The page of another volume adds its date.
    View.Report(sitePage("102", 2)); QCOMPARE(child<QLabel>(View, "comicVolumesRead")->text(), QStringLiteral("2권 페이지까지 읽음 · 2 / 12"));
    // The site changed only the address: the page is read again, one time.
    auto Stale = sitePage("102", 2); Stale["url"] = "https://ridibooks.com/books/555"; Sent.clear(); View.Report(Stale); QCOMPARE(Sent.size(), 1); QCOMPARE(Sent[0]["type"].toString(), "reload"); View.Report(Stale); QCOMPARE(Sent.size(), 1); QVERIFY(!Use->isEnabled());
    View.Report({{"type", "page"}, {"url", "https://ridibooks.com/books/101"}, {"values", QJsonObject{{"check", true}}}}); QVERIFY(State().contains(QStringLiteral("사람 확인"))); QVERIFY(!Use->isEnabled());
    // Only the button hands the values over.
    QSignalSpy Used(&View, &ComicBrowser::used); View.Report(sitePage("102", 2)); QCOMPARE(Used.size(), 0); Use->click(); QCOMPARE(Used.size(), 1); QCOMPARE(View.result(), int(QDialog::Accepted)); const auto Books = Used[0][1].value<QList<FoundBook>>(); const auto Works = GroupWorks(Books); QCOMPARE(Works.size(), 1); QCOMPARE(Works[0].ValueOf(1, Key::Date).text_, "2024-01-15"); QCOMPARE(Works[0].ValueOf(2, Key::Date).text_, "2024-02-15");
    // The address line: words are looked up, another site is not opened here.
    auto* Address = child<QLineEdit>(View, "comicAddress"); View.show(); Sent.clear(); Address->setText("https://example.com/"); emit Address->returnPressed(); QVERIFY(Sent.isEmpty()); QVERIFY(State().contains(QStringLiteral("리디북스 주소만"))); Address->setText("ridibooks.com/books/7"); emit Address->returnPressed(); QCOMPARE(Sent.last()["url"].toString(), "https://ridibooks.com/books/7"); Address->setText("cat"); emit Address->returnPressed(); QCOMPARE(Sent.last()["url"].toString(), "https://ridibooks.com/search?q=cat");
}

void ComicFindTests::browserSeveralWorks()
{
    QList<QJsonObject> Sent; ComicBrowser View(new QWidget, [&](const QJsonObject& Message) { Sent << Message; }); QList<ComicBrowser::Subject> List; for (const char* Title : {"a", "b", "c"}) { ComicBrowser::Subject One; One.title_ = One.query_ = One.wanted_.title_ = Title; One.detail_ = QStringLiteral("CBZ 2개"); List << One; }
    View.show(); View.Open(List); auto *Use = child<QAbstractButton>(View, "comicUse"), *Skip = child<QAbstractButton>(View, "comicSkip"); QCOMPARE(View.windowTitle(), QStringLiteral("리디북스에서 고르기 · 작품 1 / 3")); QCOMPARE(Use->text(), QStringLiteral("이 작품 사용하고 다음")); QVERIFY(Skip->isVisible()); QSignalSpy Used(&View, &ComicBrowser::used), Skipped(&View, &ComicBrowser::skipped);
    View.Report(sitePage("101", 1)); Use->click(); QCOMPARE(View.Current(), 1); QCOMPARE(Sent.last()["url"].toString(), "https://ridibooks.com/search?q=b"); QVERIFY(!Use->isEnabled()); QCOMPARE(child<QLabel>(View, "comicWorksHead")->text(), QStringLiteral("3개 중 1개 완료")); shoot(View, "browser-many");
    Skip->click(); QCOMPARE(View.Current(), 2); QCOMPARE(Skipped.size(), 1); QCOMPARE(Use->text(), QStringLiteral("이 작품 사용")); View.Report(sitePage("101", 1)); Use->click(); QCOMPARE(Used.size(), 2); QCOMPARE(Used[1][0].toInt(), 2); QVERIFY(!View.isVisible());
}

void ComicFindTests::browserReadsOnce()
{
    ComicBrowser::Subject Wanted; Wanted.query_ = "a"; const auto Make = [&](QList<QJsonObject>& Sent) { auto Out = std::make_unique<ComicBrowser>(new QWidget, [&Sent](const QJsonObject& Message) { Sent << Message; }); Out->ReadSearch(Wanted); return Out; };
    { QList<QJsonObject> Sent; const auto View = Make(Sent); QVERIFY(View->Quiet()); QVERIFY(!View->isVisible()); QSignalSpy Results(View.get(), &ComicBrowser::results), Blocked(View.get(), &ComicBrowser::blocked); View->Report(siteSearch({siteHit("100", Name, 12)})); QCOMPARE(Results.size(), 1); QCOMPARE(Results[0][0].value<QList<FoundBook>>().size(), 1); QCOMPARE(Blocked.size(), 0); QCOMPARE(std::ranges::count_if(Sent, [](const auto& One) { return One["type"] == "open"; }), 1); }
    // A question for a person ends it. Nothing is tried again.
    { QList<QJsonObject> Sent; const auto View = Make(Sent); QSignalSpy Blocked(View.get(), &ComicBrowser::blocked); View->Report({{"type", "page"}, {"url", "https://ridibooks.com/search?q=a"}, {"values", QJsonObject{{"check", true}}}}); QCOMPARE(Blocked.size(), 1); QCOMPARE(Blocked[0][0].value<RidiPage::Kind>(), RidiPage::Kind::Check); QCOMPARE(Sent.size(), 2); QVERIFY(!View->isVisible()); }
}

void ComicFindTests::covers()
{
    // The cover of the volume itself comes first; with the setting it goes into a new file.
    ComicSettings Settings; Settings.cover_ = true; Desk Now(2, {}, Settings); Now.port_.picture_ = picture({300, 450}); QVERIFY(Now.Open({Now.books_[1]})); Now.finder_->Search(); QVERIFY(Now.Wait(ComicFinder::State::Found)); const auto Found = Now.finder_->Covers(Now.books_[1]); QVERIFY(!Found.isEmpty()); QCOMPARE(Found[0].url_, "https://image.yes24.com/goods/1002/L"); QCOMPARE(Found[0].service_, "YES24");
    QTRY_VERIFY(Now.session_->Single()->cover_); QCOMPARE(Now.session_->Single()->cover_->width_, 300);
    Desk Plain; Plain.port_.picture_ = picture({300, 450}); QVERIFY(Plain.Open()); Plain.finder_->Search(); QVERIFY(Plain.Wait(ComicFinder::State::Found)); QTest::qWait(30); QVERIFY(!Plain.session_->Single()->cover_); QCOMPARE(Plain.port_.Count(LookupPort::Service::Yes24, true), 0);
}
void ComicFindTests::initTestCase() { dress(); }

QTEST_MAIN(ComicFindTests)
