#include "stdafx.h"
#include "tstComicUi.hpp"
#include "comicHostFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicCover.hpp"
#include "UniqueLibs/comic/comicForm.hpp"
#include "UniqueLibs/comic/comicPages.hpp"
#include "UniqueLibs/comic/comicProbe.hpp"
#include "UniqueLibs/comic/comicSettingsPage.hpp"
#include "UniqueLibs/comic/comicTabs.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/TokenField.h>
#include <QAbstractButton>
#include <QBuffer>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QCheckBox>
#include <QMessageBox>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTableWidget>
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace comicFixture;

void ComicUiTests::settingsRoundTrip()
{
    ComicSettings Now; QCOMPARE(ComicSettings::From({}), Now); QCOMPARE(ComicSettings::From(Now.To()), Now);
    Now.single_ = OpenPlace::Below; Now.several_ = OpenPlace::Below; Now.ridiMode_ = ComicSettings::RidiMode::Direct; Now.volume_ = ComicSettings::VolumeElement::Number;
    Now.bottomHeight_ = 420; Now.direction_ = ComicSettings::Direction::None; Now.rar_ = ComicSettings::RarPolicy::Sidecar; Now.keepDays_ = 0; Now.certain_ = 95; Now.summary_ = true; Now.language_ = "ja";
    QCOMPARE(ComicSettings::From(Now.To()), Now);
    // Wrong values keep their defaults, and a popup holds one file.
    const auto Wrong = ComicSettings::From({{"single", 3}, {"several", "popup"}, {"certain", 5}, {"keepDays", -1}, {"bottomHeight", 20}, {"direction", "up"}});
    QCOMPARE(Wrong, ComicSettings{}); QCOMPARE(Wrong.several_, OpenPlace::Opposite); QCOMPARE(Wrong.direction_, ComicSettings::Direction::Smart);
}

void ComicUiTests::fieldsCompose()
{
    ElementValues Values; const auto Get = [&](Field Element) { return Values.value(Element); };
    const auto Set = [&](Key Id, const QString& Text, NumberElement Target = NumberElement::Volume) {
        const auto Out = Split(Id, Text, Get, Target); if (!Out) return false;
        for (auto At = Out->cbegin(); At != Out->cend(); ++At) Values[At.key()] = At.value();
        return true;
    };
    QVERIFY(Set(Key::Volume, "3")); QCOMPARE(Values[Field::Volume], "3"); QCOMPARE(Compose(Key::Volume, Get, NumberElement::Volume), "3");
    QVERIFY(Set(Key::Volume, "15.5", NumberElement::Number)); QCOMPARE(Values[Field::Number], "15.5");
    QVERIFY(!Set(Key::Volume, "x")); QVERIFY(!Set(Key::Count, "-2")); QVERIFY(Set(Key::Count, "12"));
    QVERIFY(Set(Key::Date, "2024-3-5")); QCOMPARE(Values[Field::Year] + "/" + Values[Field::Month] + "/" + Values[Field::Day], "2024/3/5");
    QVERIFY(Set(Key::Date, "2023")); QVERIFY(Values[Field::Month].isEmpty() && Values[Field::Day].isEmpty()); QVERIFY(!Set(Key::Date, "2024-13-01"));
    QVERIFY(!Set(Key::Gtin, "9788901234560")); QVERIFY(Set(Key::Gtin, "978-89-01-23456-6") || Set(Key::Gtin, ""));
    QVERIFY(Set(Key::Creators, QStringLiteral("한여울"))); QCOMPARE(Values[Field::Writer], QStringLiteral("한여울")); QCOMPARE(Values[Field::Penciller], QStringLiteral("한여울"));
    QCOMPARE(SplitNames(QStringLiteral(" 판타지, 로맨스 ,, 판타지")), QStringList({QStringLiteral("판타지"), QStringLiteral("로맨스")}));
    for (int I = 0; I <= int(Key::Rating); ++I) { QVERIFY(!Caption(Key(I)).isEmpty()); QCOMPARE(KeyFromName(KeyName(Key(I))), Key(I)); QVERIFY(!ElementsOf(Key(I)).isEmpty()); }
}

void ComicUiTests::probeTellsBooks()
{
    QTemporaryDir Dir;
    const auto Pages = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); auto Found = ProbeBook(Pages);
    QCOMPARE(Found.pages_, 6); QVERIFY(!Found.info_ && !Found.strip_ && Found.writable_ && !Found.failed_);
    Found = ProbeBook(makePictures(Dir.path(), "strip.zip", {40, 200}, 4, sample())); QCOMPARE(Found.pages_, 4); QVERIFY(Found.info_ && Found.strip_);
    // A ZIP which is not a book: two pictures among other files.
    QTemporaryDir Input; ArchiveUpdate Create; for (const auto* Name : {"a.png", "b.png", "c.png", "readme.txt", "setup.exe", "x.dll"}) { put(Input.filePath(Name), "x"); Create.add_.push_back(Name); }
    const auto Plain = Dir.filePath("plain.zip"); Create.archive_ = Plain.toStdString(); Create.inputDirectory_ = Input.path().toStdString(); Create.creation_ = hc::plugins::ArchiveCreationOptions{5, false};
    QVERIFY(MakeBookBackend()->Update(Create, {}).HasValue()); QCOMPARE(ProbeBook(Plain).pages_, 0); QCOMPARE(ProbeBook(Input.path()).pages_, 0);
    QVERIFY(QDir().mkpath(Dir.filePath("images"))); for (int I = 0; I < 5; ++I) QVERIFY(put(Dir.filePath("images/%1.jpg").arg(I), "x"));
    QCOMPARE(ProbeBook(Dir.filePath("images")).pages_, 5); QVERIFY(put(Dir.filePath("broken.cbz"), "PK\x03\x04 nothing")); QVERIFY(ProbeBook(Dir.filePath("broken.cbz")).failed_);

    QHash<int, Probed> Out; auto Probe = std::make_unique<ComicProbe>([&](int Index, const Probed& Value) { Out[Index] = Value; });
    Probe->Start({{3, Pages}, {5, Plain}}); QTRY_COMPARE_WITH_TIMEOUT(Out.size(), 2, 20000); QCOMPARE(Out[3].pages_, 6); QCOMPARE(Out[5].pages_, 0);
    // No answer after the menu is gone.
    Out.clear(); Probe->Start({{3, Pages}, {5, Plain}}); Probe.reset(); QTest::qWait(1500); QVERIFY(Out.isEmpty());
}

void ComicUiTests::probeCost()
{
    QTemporaryDir Dir; QStringList Books; for (int I = 0; I < 8; ++I) Books << makePictures(Dir.path(), QString("%1.cbz").arg(I), {600, 900}, 40);
    const auto Backend = MakeBookBackend(); QElapsedTimer Time; Time.start(); QVERIFY(ProbeBook(Books[0], {}, Backend).pages_); const auto First = Time.restart();
    for (int I = 1; I < 8; ++I) QVERIFY(ProbeBook(Books[I], {}, Backend).pages_); const auto Rest = Time.restart(); QVERIFY(ReadBook(Books[0], {}, Backend).HasValue());
    qInfo() << "first" << First << "ms, next" << Rest / 7 << "ms each, list only" << Time.elapsed() << "ms";
}

void ComicUiTests::sessionGuesses()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {});
    const auto Path = makePictures(Dir.path(), QStringLiteral("[한여울] 별빛 서점의 고양이 01권.cbz"), {60, 90}); Session.Select({Path}); QVERIFY(Session.Reading()); QVERIFY(waitReady(Session));
    const auto* Book = Session.Single(); QVERIFY(Book && Book->Ready());
    QCOMPARE(Session.View(Key::Series).text_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(Session.View(Key::Series).source_, QStringLiteral("파일 이름")); QVERIFY(Session.View(Key::Series).own_);
    QCOMPARE(Session.View(Key::Volume).text_, "1"); QCOMPARE(Session.View(Key::Creators).text_, QStringLiteral("한여울")); QCOMPARE(Session.View(Key::Title).text_, QStringLiteral("별빛 서점의 고양이 1권"));
    // Unknown country: Japanese reading direction. A Korean book turns it.
    QCOMPARE(Session.View(Key::Manga).text_, "YesAndRightToLeft"); Session.SetSource(Path, "KR", false); QCOMPARE(Session.View(Key::Manga).text_, "No");
    // Nothing was done by the user yet, but there is something to save.
    QVERIFY(Session.Touched().isEmpty()); QCOMPARE(Session.Pending(), QStringList{Path});
    const auto Strip = makePictures(Dir.path(), QStringLiteral("북쪽 등대지기 15화.cbz"), {40, 200}); Session.Select({Strip}); QVERIFY(waitReady(Session));
    QVERIFY(Session.Single()->Webtoon()); QVERIFY(Session.View(Key::Manga).text_.isEmpty()); QCOMPARE(Session.EditOf(Strip)->after_->contains("<Number>15</Number>"), true);
    QVERIFY(!Session.EditOf(Strip)->after_->contains("<Manga>")); QVERIFY(!Session.EditOf(Strip)->after_->contains("<Volume>"));
    QVERIFY(Describe(*Session.Single()).contains(QStringLiteral("웹툰")));
}

void ComicUiTests::sessionKeepsEdits()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {});
    const auto One = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}, 4, sample()), Two = makePictures(Dir.path(), QStringLiteral("별빛 02권.cbz"), {60, 90}, 4);
    Session.Select({One}); QVERIFY(waitReady(Session)); QCOMPARE(Session.View(Key::Series).source_, QStringLiteral("기존 값")); QVERIFY(Session.Pending().isEmpty());
    Session.Edit(Key::Publisher, QStringLiteral("바람개비")); QVERIFY(Session.View(Key::Publisher).changed_); QCOMPARE(Session.Touched(), QStringList{One});
    // Another file and back: the change is still there.
    Session.Select({Two}); QVERIFY(waitReady(Session)); QVERIFY(Session.View(Key::Publisher).text_.isEmpty()); Session.Select({One}); QCOMPARE(Session.View(Key::Publisher).text_, QStringLiteral("바람개비"));
    // Several files: a common value, and a text which stands for each number.
    Session.Select({One, Two}); QVERIFY(waitReady(Session)); QVERIFY(Session.View(Key::Publisher).mixed_); QVERIFY(Session.View(Key::Volume).mixed_); Session.Edit(Key::Publisher, QStringLiteral("산들")); QVERIFY(!Session.View(Key::Publisher).mixed_);
    Session.Edit(Key::Title, QStringLiteral("별빛 (권)권")); QCOMPARE(Session.ViewOne(One, Key::Title).text_, QStringLiteral("별빛 1권")); QCOMPARE(Session.ViewOne(Two, Key::Title).text_, QStringLiteral("별빛 2권"));
    // A wrong text stays visible and blocks saving until it is right.
    Session.EditOne(One, Key::Date, "2024-13"); QVERIFY(!Session.Valid({One})); QVERIFY(Session.Valid({Two})); QVERIFY(!Session.ViewOne(One, Key::Date).valid_); QVERIFY(!Session.Save({One, Two}));
    Session.EditOne(One, Key::Date, "2024-12"); QVERIFY(Session.Valid({One, Two}));
    // Suggestions do not replace what the user or the file says.
    Session.Suggest(One, Key::Publisher, QStringLiteral("다른 곳"), Origin::Service, "YES24"); QCOMPARE(Session.ViewOne(One, Key::Publisher).text_, QStringLiteral("산들"));
    Session.Suggest(One, Key::Series, QStringLiteral("다른 이름"), Origin::Service, "YES24"); QCOMPARE(Session.ViewOne(One, Key::Series).text_, QStringLiteral("별빛 서점의 고양이"));
    Session.Suggest(Two, Key::Series, QStringLiteral("별빛 서점"), Origin::Service, "YES24"); QCOMPARE(Session.ViewOne(Two, Key::Series).text_, QStringLiteral("별빛 서점")); QCOMPARE(Session.ViewOne(Two, Key::Series).source_, "YES24");
    Session.Revert({One, Two}); QVERIFY(Session.Touched().isEmpty()); QVERIFY(Session.ViewOne(One, Key::Publisher).text_.isEmpty()); QCOMPARE(Session.ViewOne(Two, Key::Series).text_, QStringLiteral("별빛"));
}

void ComicUiTests::sessionSavesAndReloads()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); QStringList Done, Failed;
    connect(&Session, &ComicSession::saved, this, [&](const QStringList& A, const QStringList& B) { Done = A; Failed = B; });
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); Session.Select({Path}); QVERIFY(waitReady(Session));
    Session.Edit(Key::Creators, QStringLiteral("한여울")); QVERIFY(Session.Save({Path})); QVERIFY(Session.Saving()); QVERIFY(!Session.View(Key::Series).enabled_);
    QTRY_COMPARE_WITH_TIMEOUT(Done, QStringList{Path}, 20000); QVERIFY(Failed.isEmpty()); QVERIFY(waitReady(Session)); QVERIFY(Jobs.labels_.front().contains(QStringLiteral("별빛 01권.cbz")));
    QVERIFY(Session.Pending().isEmpty()); QVERIFY(Session.Single()->book_.HasInfo()); QCOMPARE(Session.View(Key::Creators).source_, QStringLiteral("기존 값"));
    const auto Info = ReadBook(Path).Value().info_; QVERIFY(Info); QCOMPARE(Info->Value(Field::Writer), QStringLiteral("한여울")); QCOMPARE(Info->Value(Field::PageCount), "6"); QCOMPARE(Info->Value(Field::LanguageISO), "ko");
    // The previous state can be found by the path.
    const auto [Run, Records] = ComicHistory(Store.path()).Latest({QDir::toNativeSeparators(Path).toUpper()}); QVERIFY(!Run.isEmpty()); QCOMPARE(Records.size(), 1); QVERIFY(Records.front().before_.isEmpty());
    const auto Back = runJob(PrepareComicUndo({Store.path(), Run, {}})); if (!Back.items_.empty() && Back.items_.front().error_) qInfo() << Back.items_.front().error_->code_.c_str(); QCOMPARE(Back.snapshot_.state_, JobState::Completed); QVERIFY(!ReadBook(Path).Value().HasInfo()); QVERIFY(ComicHistory(Store.path()).Latest({Path}).first.isEmpty());
}

void ComicUiTests::sessionReportsFailure()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); QStringList Failed; bool Ended = false;
    connect(&Session, &ComicSession::saved, this, [&](const QStringList&, const QStringList& B) { Failed = B; Ended = true; });
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); const auto Before = bytesOf(Path); Session.Select({Path}); QVERIFY(waitReady(Session));
    Session.Edit(Key::Publisher, QStringLiteral("산들")); { QFile Changed(Path); QVERIFY(Changed.open(QIODevice::Append)); Changed.write("x"); }
    QVERIFY(Session.Save({Path})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000); QCOMPARE(Failed, QStringList{Path}); QVERIFY(Session.Single()->saveError_);
    QCOMPARE(ErrorLine(*Session.Single()->saveError_), QStringLiteral("원본이 바뀌어 저장하지 않았습니다.")); QCOMPARE(bytesOf(Path), Before + "x");
    // The change is still there after the file is read again.
    { QFile Changed(Path); QVERIFY(Changed.resize(Before.size())); } Session.Reload(Path); QVERIFY(waitReady(Session)); QCOMPARE(Session.View(Key::Publisher).text_, QStringLiteral("산들")); Ended = false;
    QVERIFY(Session.Save({Path})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000); QVERIFY(Failed.isEmpty());
    // A damaged document is shown as such and replaced only on request.
    const auto Broken = makePictures(Dir.path(), "broken 02.cbz", {60, 90}, 4, "<ComicInfo>\n<Title>a</ComicInfo>"); Session.Select({Broken}); QVERIFY(waitReady(Session));
    QVERIFY(Session.Single()->Damaged()); QVERIFY(Session.Pending().isEmpty()); QCOMPARE(Session.Single()->book_.failure_.line_, 2); Session.ReplaceDamaged(Broken); QVERIFY(!Session.Single()->Damaged());
    QCOMPARE(Session.View(Key::Series).text_, "broken"); QCOMPARE(Session.Pending(), QStringList{Broken});
}

void ComicUiTests::formEdits()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); ComicForm Form(&Session); Form.resize(528, 300);
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); Form.SetRows({Key::Series, Key::Volume, Key::Count, Key::Creators, Key::Date, Key::Topics, Key::AgeRating});
    Session.Select({Path}); QVERIFY(waitReady(Session)); Form.show(); Form.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&Form));
    auto* Series = qobject_cast<QLineEdit*>(Form.InputFor(Key::Series)->Editor()); QVERIFY(Series); QCOMPARE(Series->text(), QStringLiteral("별빛")); QCOMPARE(Form.InputFor(Key::Series)->Source()->text(), QStringLiteral("파일 이름"));
    Series->selectAll(); QTest::keyClicks(Series, "Star"); QCOMPARE(Session.View(Key::Series).text_, "Star"); QCOMPARE(Form.InputFor(Key::Series)->Source()->text(), QStringLiteral("직접 입력"));
    // A date is checked while it is typed, and the text is left alone.
    auto* Date = qobject_cast<QLineEdit*>(Form.InputFor(Key::Date)->Editor()); QSignalSpy Checked(&Form, &ComicForm::validity); Date->setFocus(); QTRY_VERIFY(Date->hasFocus()); QTest::keyClicks(Date, "2024-19"); QCOMPARE(Date->text(), "2024-19"); QVERIFY(!Session.Valid({Path}));
    QVERIFY(!Checked.isEmpty() && !Checked.last().front().toString().isEmpty()); Date->clear(); QTest::keyClicks(Date, "2024-9-1"); QVERIFY(Session.Valid({Path})); QVERIFY(Checked.last().front().toString().isEmpty());
    auto* Topics = qobject_cast<fm::ui::TokenField*>(Form.InputFor(Key::Topics)->Editor()); QVERIFY(Topics); Topics->editor()->setFocus();
    for (const auto Letter : QStringLiteral("판타지,로맨스")) QTest::sendKeyEvent(QTest::Click, Topics->editor(), Qt::Key_unknown, QString(Letter), Qt::NoModifier); Form.Commit();
    QCOMPARE(Topics->tokens(), QStringList({QStringLiteral("판타지"), QStringLiteral("로맨스")})); QCOMPARE(Session.View(Key::Topics).text_, QStringLiteral("판타지, 로맨스"));
    auto* Age = qobject_cast<QComboBox*>(Form.InputFor(Key::AgeRating)->Editor()); QVERIFY(Age && Age->count() > 2); Age->setCurrentIndex(2); emit Age->activated(2); QCOMPARE(Session.View(Key::AgeRating).text_, Age->itemData(2).toString());
    Session.Revert({Path}); Form.Refresh(true); QCOMPARE(Series->text(), QStringLiteral("별빛")); QVERIFY(Topics->tokens().isEmpty());
}

void ComicUiTests::formSeveral()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); QStringList Books;
    for (int I = 1; I <= 3; ++I) Books << makePictures(Dir.path(), QStringLiteral("별빛 0%1권.cbz").arg(I), {60, 90}, 4);
    ComicForm Form(&Session); Form.resize(700, 300); Form.SetCells({{Key::Series, 0, 0, 2}, {Key::Volume, 0, 2, 1}, {Key::Count, 0, 3, 1}, {Key::Creators, 1, 0, 1}, {Key::Publisher, 1, 1, 1}});
    Session.Select(Books); QVERIFY(waitReady(Session)); Form.show(); auto* Volume = qobject_cast<QLineEdit*>(Form.InputFor(Key::Volume)->Editor());
    QVERIFY(Volume->text().isEmpty()); QCOMPARE(Volume->placeholderText(), QStringLiteral("1–3 (파일별)")); QCOMPARE(qobject_cast<QLineEdit*>(Form.InputFor(Key::Series)->Editor())->text(), QStringLiteral("별빛"));
    auto* Publisher = qobject_cast<QLineEdit*>(Form.InputFor(Key::Publisher)->Editor()); QTest::keyClicks(Publisher, "Wind"); for (const auto& Path : Books) QCOMPARE(Session.ViewOne(Path, Key::Publisher).text_, "Wind");
    // Two columns when it is narrow; nothing is typed again.
    const int Wide = Form.InputFor(Key::Publisher)->Editor()->mapTo(&Form, QPoint()).x(); QVERIFY(Wide > 100); Form.resize(400, 400); QCoreApplication::processEvents(); QCOMPARE(Publisher->text(), "Wind");
}

// The pages of a book go in only when the user wants them.
static ComicSettings withPages() { ComicSettings Out; Out.pages_ = true; return Out; }
void ComicUiTests::sessionPages()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); QVERIFY(!ComicSettings{}.pages_); ComicSession Session(&Jobs, withPages()); bool Ended = false; QStringList Failed;
    connect(&Session, &ComicSession::saved, this, [&](const QStringList&, const QStringList& B) { Ended = true; Failed = B; });
    // A save fills the pages, although nobody looked at them.
    const auto One = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); Session.Select({One}); QVERIFY(waitReady(Session)); QVERIFY(Session.UsesPages(One));
    auto Shown = Session.Pages(One); QCOMPARE(Shown.size(), 6); QCOMPARE(Shown.front().type_, "FrontCover"); QCOMPARE(Shown.front().width_, 0);
    QVERIFY(Session.EditOf(One)->fillPages_); QVERIFY(Session.Save({One})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000); QVERIFY(Failed.isEmpty());
    auto Info = ReadBook(One).Value().info_; QVERIFY(Info); QCOMPARE(Info->Pages().size(), 6); QCOMPARE(Info->Pages()[1].width_, 60); QCOMPARE(Info->Pages()[1].height_, 90); QVERIFY(Info->Pages()[1].imageSize_ > 0); QCOMPARE(Info->Value(Field::PageCount), "6");
    // Pages of the file are kept. A change of one page is one change.
    QVERIFY(waitReady(Session)); QVERIFY(Session.Pending().isEmpty()); auto Next = Session.Pages(One); QVERIFY(Next == Info->Pages()); Next[2].doublePage_ = true; Next[3].bookmark_ = QStringLiteral("2화"); Session.SetPages(One, Next);
    QCOMPARE(Session.Single()->ChangeCount(), 1); QCOMPARE(Session.Touched(), QStringList{One}); QVERIFY(!Session.EditOf(One)->fillPages_); Session.SetPages(One, Info->Pages()); QCOMPARE(Session.Single()->ChangeCount(), 0); Session.SetPages(One, Next);
    Ended = false; QVERIFY(Session.Save({One})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000); Info = ReadBook(One).Value().info_; QVERIFY(Info->Pages()[2].doublePage_); QCOMPARE(Info->Pages()[3].bookmark_, QStringLiteral("2화"));
    // Without pages, on request of the user and by the settings.
    QVERIFY(waitReady(Session)); Session.UsePages(One, false); QVERIFY(Session.Pages(One).isEmpty()); QCOMPARE(Session.Single()->ChangeCount(), 1); Ended = false; QVERIFY(Session.Save({One})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000);
    QVERIFY(ReadBook(One).Value().info_->Pages().isEmpty()); QCOMPARE(ReadBook(One).Value().info_->Value(Field::PageCount), "6");
    ComicSettings Off; Off.pages_ = false; ComicSession Plain(&Jobs, Off); const auto Two = makePictures(Dir.path(), QStringLiteral("별빛 02권.cbz"), {60, 90}); Plain.Select({Two}); QVERIFY(waitReady(Plain)); QVERIFY(!Plain.UsesPages(Two)); QVERIFY(!Plain.EditOf(Two)->after_->contains("<Pages>"));
    // The sizes are read once when the pages are looked at; two pages in one picture are found.
    const auto Wide = makePictures(Dir.path(), QStringLiteral("넓은 03권.cbz"), {60, 90}, 6, {}, 1); Session.Select({Wide}); QVERIFY(waitReady(Session)); Session.ScanPages(Wide); QVERIFY(Session.Single()->scanning_); QTRY_VERIFY_WITH_TIMEOUT(!Session.Single()->scanning_, 20000);
    Shown = Session.Pages(Wide); QCOMPARE(Shown[1].width_, 180); QVERIFY(Shown[1].doublePage_); QVERIFY(!Shown[2].doublePage_); QVERIFY(!Session.EditOf(Wide)->fillPages_); QVERIFY(Session.Touched().isEmpty());
    // A book drawn in landscape has no double pages.
    const auto Flat = makePictures(Dir.path(), QStringLiteral("가로 04권.cbz"), {180, 90}); Session.Select({Flat}); QVERIFY(waitReady(Session)); Session.ScanPages(Flat); QTRY_VERIFY_WITH_TIMEOUT(!Session.Single()->scanning_, 20000); QCOMPARE(Session.Pages(Flat)[1].width_, 180); QVERIFY(!Session.Pages(Flat)[1].doublePage_);
}

void ComicUiTests::sessionDocument()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {});
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}, 4, "<ComicInfo><Series>a</Series><Other>keep</Other></ComicInfo>"); Session.Select({Path}); QVERIFY(waitReady(Session)); Session.UsePages(Path, false);
    QCOMPARE(Session.Pending(), QStringList{}); auto Text = Session.Document(Path); QVERIFY(Text.contains("<Other>keep</Other>"));
    // The document of the editor: values, unknown elements, and nothing when it is broken.
    Text.replace("<Series>a<", "<Series>b<"); Text.replace(">keep<", ">more<"); ParseFailure Failure; QVERIFY(Session.SetDocument(Path, Text, &Failure)); QCOMPARE(Session.View(Key::Series).text_, "b"); QVERIFY(Session.Document(Path).contains("<Other>more</Other>")); QCOMPARE(Session.Pending(), QStringList{Path});
    Session.Edit(Key::Series, "c"); QVERIFY(Session.Document(Path).contains("<Series>c</Series>")); QVERIFY(Session.Document(Path).contains("more"));
    QVERIFY(!Session.SetDocument(Path, "<ComicInfo><Series>", &Failure)); QCOMPARE(Session.View(Key::Series).text_, "c"); Session.Revert({Path}); QVERIFY(Session.Document(Path).contains(">keep<")); QVERIFY(Session.Pending().isEmpty());
    // Only an element without an input here changed.
    Text = Session.Document(Path); Text.replace(">keep<", ">new<"); QVERIFY(Session.SetDocument(Path, Text)); QCOMPARE(Session.Single()->ChangeCount(), 1); QCOMPARE(Session.Pending(), QStringList{Path});
}

void ComicUiTests::noticeMessages()
{
    // A label which wraps goes on doing so when its place or the theme changes.
    { QWidget Place; fm::ui::Label Text(QStringLiteral("a b"), fm::ui::Label::Meta), Whole(QStringLiteral("a b"), fm::ui::Label::Heading); Text.setWordWrap(true); Whole.setWordWrap(false); for (auto* One : {&Text, &Whole}) One->setParent(&Place); auto Colours = Place.palette(); Colours.setColor(QPalette::WindowText, Qt::red); Place.setPalette(Colours); QVERIFY(Text.wordWrap()); QVERIFY(!Whole.wordWrap()); Text.setParent(nullptr); Whole.setParent(nullptr); }
    // In a narrow panel the buttons go to the next line, nothing is cut off.
    { ComicNotice Narrow; Narrow.Present(ComicNotice::Kind::Info, QStringLiteral("공식 API로 찾으려면 키가 필요합니다"), QStringLiteral("만화규장각이나 YES24에서 받은 키를 온라인 서비스 설정에 넣으세요."));
      auto *First = Narrow.AddButton(QStringLiteral("리디북스에서 고르기"), true, [] {}), *Second = Narrow.AddButton(QStringLiteral("온라인 서비스 설정"), false, [] {}); Narrow.resize(600, Narrow.heightForWidth(600)); Narrow.show(); QTRY_COMPARE(First->y(), Second->y()); QVERIFY(Second->x() > First->x());
      QVERIFY(Narrow.minimumSizeHint().width() <= 300); Narrow.resize(300, Narrow.heightForWidth(300)); QTRY_VERIFY(Second->y() > First->y()); QCOMPARE(Second->x(), First->x()); QVERIFY(Second->mapTo(&Narrow, QPoint(Second->width(), Second->height())).y() <= Narrow.height()); }
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); ComicNotice View; BookNotice Notice(&Session, &View); using Now = BookNotice::Now;
    const auto Good = makePictures(Dir.path(), "good 01.cbz", {60, 90}), Broken = makePictures(Dir.path(), "broken 02.cbz", {60, 90}, 4, "<ComicInfo>\n<Title>a</ComicInfo>"), Bad = Dir.filePath("bad 03.cbz"); QVERIFY(put(Bad, "PK\x03\x04 nothing"));
    const auto Nested = makeBook(Dir.path(), "nested 04.cbz", "zip", sample(), "1/ComicInfo.xml"); const auto Buttons = [&] { QStringList Out; for (auto* Button : View.findChildren<QAbstractButton*>()) if (!Button->isHidden()) Out << Button->text(); return Out; };
    Session.Select({Good}); QVERIFY(waitReady(Session)); QCOMPARE(Notice.Refresh(), Now::None); QVERIFY(View.isHidden());
    Session.Select({Broken}); QVERIFY(waitReady(Session)); QCOMPARE(Notice.Refresh(), Now::Damaged); QVERIFY(View.Title().contains(QStringLiteral("2번째 줄"))); QVERIFY(Buttons().contains(QStringLiteral("XML 고치기")));
    Session.Select({Bad}); QVERIFY(waitReady(Session)); QCOMPARE(Notice.Refresh(), Now::Failed); QVERIFY(Buttons().contains(QStringLiteral("다시 시도")));
    if (!Nested.isEmpty()) { Session.Select({Nested}); QVERIFY(waitReady(Session)); QCOMPARE(Notice.Refresh(), Now::Nested); QVERIFY(View.Title().contains("1/")); for (auto* Button : View.findChildren<QAbstractButton*>()) if (Button->text() == QStringLiteral("그대로 두기")) { Button->click(); break; } QCOMPARE(Notice.Refresh(), Now::None); }
    // One message for several files; saving leaves out what cannot be read.
    Session.Select({Good, Broken, Bad}); QVERIFY(waitReady(Session)); QCOMPARE(Notice.Refresh(), Now::Failed); QVERIFY(View.Title().startsWith(QStringLiteral("1개 파일을 읽지 못했습니다."))); QCOMPARE(Session.Pending(), QStringList{Good}); QCOMPARE(SaveCaption(Session), QStringLiteral("1개에 넣기"));
}

void ComicUiTests::barForSeveral()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); auto Session = std::make_shared<ComicSession>(&Jobs, ComicSettings{}); ComicBar Bar(Session); Bar.resize(700, 380); QStringList Books;
    for (int I = 1; I <= 4; ++I) Books << makePictures(Dir.path(), QStringLiteral("별빛 0%1권.cbz").arg(I), {60, 90}, 4); Books << makePictures(Dir.path(), QStringLiteral("별빛 05권.cbz"), {60, 90}, 4, sample(QStringLiteral("별빛")));
    Session->Select(Books); QVERIFY(waitReady(*Session)); Bar.show(); const auto Text = [&](const char* Name) { return Bar.findChild<QLabel*>(Name)->text(); }; auto* Save = Bar.findChild<QAbstractButton*>("comicSave");
    QCOMPARE(Text("comicDetail"), QStringLiteral("선택 5개 · 한 작품")); QCOMPARE(Save->text(), QStringLiteral("4개에 넣기")); QCOMPARE(Text("comicState"), QStringLiteral("바뀌는 파일 4개 · 바뀐 값 없음 1개")); QVERIFY(Bar.Status().isEmpty());
    auto* Publisher = qobject_cast<QLineEdit*>(Bar.Form()->InputFor(Key::Publisher)->Editor()); QVERIFY(Publisher); QTest::keyClicks(Publisher, "Wind"); QCOMPARE(Save->text(), QStringLiteral("5개에 넣기")); QCOMPARE(Bar.Status(), QStringLiteral("만화 정보 바뀜 5개")); QVERIFY(!Bar.Form()->InputFor(Key::Volume)->Editor()->isEnabled());
    // More inputs, and what is typed stays.
    Bar.ShowMore(true); QVERIFY(Bar.Form()->InputFor(Key::Web)); QCOMPARE(qobject_cast<QLineEdit*>(Bar.Form()->InputFor(Key::Publisher)->Editor())->text(), "Wind"); Bar.ShowMore(false); QVERIFY(!Bar.Form()->InputFor(Key::Web));
    // One wrong text stops all of them and says where it is.
    auto* Count = qobject_cast<QLineEdit*>(Bar.Form()->InputFor(Key::Count)->Editor()); QTest::keyClicks(Count, "x"); Bar.Save(); QVERIFY(!Session->Saving()); QVERIFY(Text("comicState").contains(Caption(Key::Count))); Count->clear(); QTest::keyClicks(Count, "12");
    QStringList Done; connect(Session.get(), &ComicSession::saved, this, [&](const QStringList& A) { Done = A; }); Bar.Save(); QVERIFY(Session->Saving()); QVERIFY(!Save->isEnabled()); QTRY_COMPARE_WITH_TIMEOUT(Done.size(), 5, 30000); QVERIFY(waitReady(*Session));
    for (int I = 0; I < 5; ++I) { const auto Info = ReadBook(Books[I]).Value().info_; QVERIFY(Info); QCOMPARE(Info->Value(Field::Publisher), "Wind"); QCOMPARE(Info->Value(Field::Count), "12"); if (I < 4) QCOMPARE(Info->Value(Field::Volume), QString::number(I + 1)); }
    QVERIFY(!Save->isEnabled()); QVERIFY(Bar.Status().isEmpty()); QCOMPARE(Jobs.labels_.size(), 1);
}

void ComicUiTests::volumeTable()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); VolumeTable Table(&Session); QStringList Books;
    for (int I = 1; I <= 3; ++I) Books << makePictures(Dir.path(), QStringLiteral("별빛 0%1권.cbz").arg(I), {60, 90}, 4, I == 3 ? sample() : QByteArray{});
    Session.Select(Books); QVERIFY(waitReady(Session)); Table.Refresh(); QCOMPARE(Table.rowCount(), 3); QCOMPARE(Table.item(1, VolumeTable::Volume)->text(), "2"); QCOMPARE(Table.item(0, VolumeTable::Effect)->text(), QStringLiteral("새로 넣기")); QCOMPARE(Table.item(2, VolumeTable::Effect)->text(), QStringLiteral("바뀐 값 없음"));
    QSignalSpy Refused(&Table, &VolumeTable::refused); Table.item(1, VolumeTable::Date)->setText("2024-13"); QTRY_VERIFY(!Refused.isEmpty() && !Refused.last().front().toString().isEmpty()); QVERIFY(!Session.Valid({Books[1]})); Table.Refresh(); QCOMPARE(Table.item(1, VolumeTable::Date)->text(), "2024-13");
    Table.item(1, VolumeTable::Date)->setText("2024-3-2"); QTRY_VERIFY(Session.Valid(Books)); QCOMPARE(Session.EditOf(Books[1])->after_->contains("<Month>3</Month>"), true); QVERIFY(Session.ViewOne(Books[0], Key::Date).text_.isEmpty());
    Table.item(2, VolumeTable::Volume)->setText("7"); QTRY_COMPARE(Table.item(2, VolumeTable::Effect)->text(), QStringLiteral("값 바꾸기")); QCOMPARE(Table.item(2, VolumeTable::Volume)->text(), "7"); QVERIFY(!(Table.item(0, VolumeTable::File)->flags() & Qt::ItemIsEditable));
}

void ComicUiTests::pageTable()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, withPages()); PageTab Tab(&Session); connect(&Session, &ComicSession::changed, &Tab, &PageTab::Refresh); Tab.resize(700, 400);
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}); Session.Select({Path}); QVERIFY(waitReady(Session)); Tab.show(); Tab.Shown(); QTRY_VERIFY_WITH_TIMEOUT(!Session.Single()->scanning_ && !Session.Single()->pageSizes_.isEmpty(), 20000); auto* Model = Tab.Model();
    const auto Cell = [&](int Row, int Column) { return Model->index(Row, Column).data().toString(); }; QCOMPARE(Model->rowCount(), 6); QCOMPARE(Cell(0, PageModel::Number), "1"); QCOMPARE(Cell(0, PageModel::File), "001.png"); QCOMPARE(Cell(0, PageModel::Type), PageTypeText("FrontCover")); QVERIFY(Cell(1, PageModel::Size).contains(QStringLiteral("60×90")));
    Model->Change({1, 2}, [](Page& One) { One.type_ = "Advertisement"; One.doublePage_ = true; }); QCOMPARE(Session.Pages(Path)[2].type_, "Advertisement"); QCOMPARE(Tab.Summary(), QStringLiteral("쪽 6개 · 두 쪽 그림 2개")); QCOMPARE(Session.Single()->ChangeCount() > 0, true);
    QVERIFY(Model->setData(Model->index(3, PageModel::Mark), QStringLiteral("2화"))); QCOMPARE(Session.Pages(Path)[3].bookmark_, QStringLiteral("2화")); auto* Use = Tab.findChild<QAbstractButton*>("comicPagesUse"); QVERIFY(Use && Use->isChecked()); Use->click(); QVERIFY(!Session.UsesPages(Path)); Use->click(); QVERIFY(Session.UsesPages(Path)); QCOMPARE(Session.Pages(Path)[2].type_, QString{});
    // The automatic values again keep the bookmark.
    QVERIFY(Model->setData(Model->index(3, PageModel::Mark), QStringLiteral("2화"))); Tab.findChild<QAbstractButton*>("comicPagesFill")->click(); QTRY_VERIFY_WITH_TIMEOUT(!Session.Single()->scanning_, 20000); QCOMPARE(Session.Pages(Path)[3].bookmark_, QStringLiteral("2화")); QCOMPARE(Session.Pages(Path)[2].width_, 60);
}

void ComicUiTests::xmlLines()
{
    using Kind = DiffLine::Kind; const auto Lines = CompareLines({"a", "b", "c", "d"}, {"a", "x", "c", "d", "e"}); QString Shape; for (const auto& Line : Lines) Shape += Line.kind_ == Kind::Same ? '=' : Line.kind_ == Kind::Added ? '+' : '-'; QCOMPARE(Shape, "=-+==+"); QVERIFY(CompareLines({}, {}).isEmpty());
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, {}); XmlTab Tab(&Session); connect(&Session, &ComicSession::changed, &Tab, &XmlTab::Refresh); Tab.resize(700, 400);
    const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}, 4, sample()); Session.Select({Path}); QVERIFY(waitReady(Session)); Tab.show(); Tab.Shown(); QVERIFY(Tab.Text()->toPlainText().contains("<Volume>1</Volume>")); QVERIFY2(Tab.Issue().isEmpty(), qPrintable(Tab.Issue()));
    Session.Edit(Key::Publisher, "Wind"); QVERIFY(Tab.Text()->toPlainText().contains("<Publisher>Wind</Publisher>"));
    // A damaged document is shown as it is in the file.
    const auto Broken = makePictures(Dir.path(), "broken 02.cbz", {60, 90}, 4, "<ComicInfo>\n<Title>a</ComicInfo>"); Session.Select({Broken}); QVERIFY(waitReady(Session)); Tab.Shown(); QVERIFY(Tab.Text()->toPlainText().contains("<Title>a</ComicInfo>")); QVERIFY(!Tab.Issue().isEmpty());
}

void ComicUiTests::coverIsNewPage()
{
    QTemporaryDir Dir, Store; Host Jobs(Store.path()); ComicSession Session(&Jobs, withPages()); const auto Path = makePictures(Dir.path(), QStringLiteral("별빛 01권.cbz"), {60, 90}, 4); const auto Pages = pagesOf(Path); Session.Select({Path}); QVERIFY(waitReady(Session));
    QImage Picture(30, 44, QImage::Format_RGB32); Picture.fill(Qt::darkGreen); const auto File = Dir.filePath("own.bmp"); QVERIFY(Picture.save(File)); QVERIFY(!MakeCover("nothing")); QVERIFY(put(Dir.filePath("bad.jpg"), "nothing"));
    // The dialog tells that the picture is smaller than the first page, which it reads for that.
    CoverDialog Ask(*Session.Single(), {}); Ask.show(); auto* Add = Ask.findChild<QAbstractButton*>("comicCoverAdd"); QVERIFY(!Add->isEnabled()); Ask.AddFile(File); QVERIFY(Add->isEnabled()); QVERIFY(Ask.Cover()); QCOMPARE(Ask.Cover()->suffix_, "png"); QCOMPARE(Ask.Cover()->width_, 30);
    QTRY_VERIFY(Ask.findChild<QLabel*>("comicCoverSmaller")->text().contains(QStringLiteral("60×90"))); Session.SetCover(Path, Ask.Cover()); QVERIFY(Session.Single()->ChangeCount() > 0);
    bool Ended = false; connect(&Session, &ComicSession::saved, this, [&] { Ended = true; }); QVERIFY(Session.Save({Path})); QTRY_VERIFY_WITH_TIMEOUT(Ended, 20000); QVERIFY(waitReady(Session));
    const auto Saved = ReadBook(Path).Value(); QCOMPARE(Saved.images_.size(), 5); QCOMPARE(Saved.images_.front().name_, "000_cover.png"); QVERIFY(Saved.info_); QCOMPARE(Saved.info_->Value(Field::PageCount), "5"); const auto Listed = Saved.info_->Pages(); QCOMPARE(Listed.size(), 5); QCOMPARE(Listed[0].type_, "FrontCover"); QCOMPARE(Listed[0].width_, 30); QCOMPARE(Listed[1].type_, "InnerCover"); QCOMPARE(Listed[1].width_, 60); QCOMPARE(Listed[1].image_, 1);
    auto After = pagesOf(Path); After.remove("000_cover.png"); QCOMPARE(After, Pages);
    // Undo takes the picture out as well.
    const auto [Run, Records] = ComicHistory(Store.path()).Latest({Path}); QCOMPARE(runJob(PrepareComicUndo({Store.path(), Run, {}})).snapshot_.state_, JobState::Completed); QCOMPARE(pagesOf(Path), Pages); QVERIFY(!ReadBook(Path).Value().HasInfo());
}

void ComicUiTests::initTestCase() { dress(); }

void ComicUiTests::settingsPage()
{
    ComicSettingsPage Page; QSignalSpy Edited(&Page, &ComicSettingsPage::edited), Services(&Page, &ComicSettingsPage::servicesRequested); QCOMPARE(Page.Store({}), ComicSettings{});
    const auto Combo = [&](const char* Name) { return Page.findChild<QComboBox*>(Name); }; const auto Switch = [&](const char* Name) { return Page.findChild<QCheckBox*>(Name); };
    // Every control is named for a screen reader and has its label.
    for (auto* Control : Page.findChildren<QWidget*>()) if (Control->objectName().startsWith("hc.comic.") && !qobject_cast<QAbstractButton*>(Control)) QVERIFY2(!Control->accessibleName().isEmpty(), qPrintable(Control->objectName()));
    ComicSettings Some; Some.menu_ = false; Some.single_ = OpenPlace::Below; Some.several_ = OpenPlace::Below; Some.closeOnEnter_ = false; Some.bottomHeight_ = 444; Some.finder_ = ComicSettings::Finder::Ridi; Some.ridiMode_ = ComicSettings::RidiMode::Direct; Some.ridiNotice_ = true;
    Some.certain_ = 77; Some.cover_ = Some.summary_ = Some.pages_ = Some.rating_ = Some.keepTime_ = true; Some.volume_ = ComicSettings::VolumeElement::Number; Some.count_ = ComicSettings::CountPolicy::Never; Some.direction_ = ComicSettings::Direction::None;
    Some.existing_ = ComicSettings::Existing::Skip; Some.rar_ = ComicSettings::RarPolicy::Sidecar; Some.keepDays_ = 12; Some.language_ = "ja"; Some.names_ = {{"scan"}, {QStringLiteral("받은 만화")}};
    // A value of the file which the lists do not offer is kept, and what the page does not show comes from the file.
    Page.Load(Some); QVERIFY(Edited.isEmpty()); QCOMPARE(Page.Store(Some), Some); QCOMPARE(ComicSettings::From(Some.To()), Some); QCOMPARE(Combo("hc.comic.certain")->currentData().toInt(), 77);
    Page.Load({}); Switch("hc.comic.cover")->click(); QCOMPARE(Edited.size(), 1); QVERIFY(Page.Store({}).cover_);
    // Without the shop there is only one place to look.
    auto* Ridi = Combo("hc.comic.ridi"); Page.Load(Some); Ridi->setCurrentIndex(Ridi->findData(-1)); QVERIFY(!Combo("hc.comic.finder")->isEnabled()); auto Off = Page.Store(Some); QVERIFY(!Off.ridi_); QCOMPARE(Off.finder_, ComicSettings::Finder::Services); QCOMPARE(Off.ridiMode_, ComicSettings::RidiMode::Direct);
    // The direct lookup asks once. No keeps the choice of a page.
    const auto Answer = [](bool Yes) { QTimer::singleShot(0, qApp, [Yes] { auto* Box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!Box) return; for (auto* Button : Box->buttons()) if ((Box->buttonRole(Button) == QMessageBox::AcceptRole) == Yes) { Button->click(); return; } }); };
    Page.Load({}); const int Direct = Ridi->findData(int(ComicSettings::RidiMode::Direct)); Ridi->setCurrentIndex(Direct); Answer(false); emit Ridi->activated(Direct); QCOMPARE(Page.Store({}).ridiMode_, ComicSettings::RidiMode::Pick); QVERIFY(!Page.Store({}).ridiNotice_);
    Ridi->setCurrentIndex(Direct); Answer(true); emit Ridi->activated(Direct); QCOMPARE(Page.Store({}).ridiMode_, ComicSettings::RidiMode::Direct); QVERIFY(Page.Store({}).ridiNotice_); emit Ridi->activated(Direct); QVERIFY(!QApplication::activeModalWidget());
    Page.findChild<QAbstractButton*>("hc.comic.services")->click(); QCOMPARE(Services.size(), 1);
    Page.Load({}); Page.resize(994, 640); Page.show(); shoot(Page, "settings-page");
}

void ComicUiTests::rulesDialog()
{
    const NameRules Mine{{QStringLiteral("스캔작업실")}, {QStringLiteral("받은 만화")}};
    // A word of the user goes in brackets and as a whole word outside of them, but never out of the middle of one.
    auto Name = ParseComicName(QStringLiteral("[스캔작업실] 별빛 서점의 고양이 01권"), {}, {}, false, Mine); QCOMPARE(Name.title_, QStringLiteral("별빛 서점의 고양이")); QVERIFY(Name.authors_.isEmpty()); QCOMPARE(Name.volume_, 1);
    QCOMPARE(ParseComicName(QStringLiteral("별빛 서점의 고양이 스캔작업실 02권"), {}, {}, false, Mine).title_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(ParseComicName(QStringLiteral("스캔작업실이야기 02권"), {}, {}, false, Mine).title_, QStringLiteral("스캔작업실이야기"));
    QCOMPARE(ParseComicName("01", {QStringLiteral("받은 만화"), QStringLiteral("별빛 서점의 고양이")}, {}, false, Mine).title_, QStringLiteral("별빛 서점의 고양이")); QCOMPARE(ParseComicName("01", {QStringLiteral("받은 만화"), QStringLiteral("별빛 서점의 고양이")}, {}, false, NameRules{}).title_, QStringLiteral("받은 만화"));
    // Names without a rule given use those of the program.
    UseNameRules(Mine); QVERIFY(ParseComicName(QStringLiteral("[스캔작업실] 별빛 01권")).authors_.isEmpty()); UseNameRules({}); QCOMPARE(ParseComicName(QStringLiteral("[스캔작업실] 별빛 01권")).authors_, QStringList{QStringLiteral("스캔작업실")});

    ComicRulesDialog Dialog(Mine); QCOMPARE(Dialog.Rules(), Mine); Dialog.Try(QStringLiteral("받은 만화/[스캔작업실] 별빛 서점의 고양이 01권.cbz")); QVERIFY(Dialog.Reading().contains(QStringLiteral("별빛 서점의 고양이"))); QVERIFY(!Dialog.Reading().contains(QStringLiteral("스캔작업실")));
    auto* Table = Dialog.findChild<QTableWidget*>("comicRulesTable"); QCOMPARE(Table->rowCount(), 10);
    // The examples say what the program really reads.
    const auto Cell = [&](int Row, int Column) { return Table->item(Row, Column)->text(); };
    QCOMPARE(Cell(0, 1), QStringLiteral("한여울")); QCOMPARE(Cell(0, 3), QStringLiteral("1–12권 · 완결")); QCOMPARE(Cell(1, 1), QStringLiteral("한여울 (폴더)")); QCOMPARE(Cell(1, 3), QStringLiteral("1권")); QCOMPARE(Cell(2, 1), QStringLiteral("서이안")); QCOMPARE(Cell(2, 3), QStringLiteral("3권"));
    QCOMPARE(Cell(3, 3), QStringLiteral("1권(상)")); QCOMPARE(Cell(4, 3), QStringLiteral("3권 · 15화")); QCOMPARE(Cell(5, 2), QStringLiteral("북쪽 등대지기 시즌2")); QCOMPARE(Cell(5, 3), QStringLiteral("시즌 2 · 15화")); QCOMPARE(Cell(6, 2), QStringLiteral("별빛 서점의 고양이 외전")); QCOMPARE(Cell(6, 3), QStringLiteral("2권"));
    QCOMPARE(Cell(7, 3), QStringLiteral("특별편 1")); QCOMPARE(Cell(8, 3), QStringLiteral("12.5화")); QCOMPARE(Cell(9, 2), QStringLiteral("별빛 서점의 고양이 (폴더)")); QCOMPARE(Cell(9, 3), QStringLiteral("없음"));
    Dialog.show(); QTest::qWait(30); shoot(Dialog, "rules");
    // Every row and column shows, in a small window too.
    for (const int Wide : {720, 1120}) for (const auto* Id : {"comicRulesTable", "comicRulesScore"}) { Dialog.resize(Wide, 700); QTest::qWait(30); auto* One = Dialog.findChild<QTableWidget*>(Id); QCOMPARE(One->verticalScrollBar()->maximum(), 0); QCOMPARE(One->horizontalScrollBar()->maximum(), 0); QVERIFY(One->columnWidth(One->columnCount() - 1) >= 140); }
    Dialog.findChild<QLineEdit*>("comicRulesDrop")->setText(" a, b ,, A "); QCOMPARE(Dialog.Rules().drop_, (QStringList{"a", "b"})); Dialog.findChild<QAbstractButton*>("comicRulesClear")->click(); QCOMPARE(Dialog.Rules(), NameRules{});
}

QTEST_MAIN(ComicUiTests)
