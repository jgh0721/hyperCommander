#include "stdafx.h"
#include "tstComicBatch.hpp"
#include "comicLookupFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicBatchView.hpp"
#include "UniqueLibs/comic/comicMatch.hpp"
#include "UniqueLibs/comic/comicPanes.hpp"
#include "UniqueLibs/comic/comicProbe.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QTableWidget>
#include <QtTest>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicBatchTests, "hc.tests.comicBatch")

using namespace comicFixture;

namespace
{
    const QString Other = QStringLiteral("오후 네 시의 탐정"), Nobody = QStringLiteral("북쪽 등대지기");
    QByteArray digest(const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256) : QByteArray{}; }
    // Three works in three folders: a certain one, one with two similar candidates and one nobody knows.
    struct Library
    {
        QTemporaryDir store_, dir_; Host host_{store_.path()}; Port port_; QStringList cats_, detectives_, lights_;
        explicit Library(int Cats = 3)
        {
            host_.port_ = &port_;
            cats_ = add(QStringLiteral("[한여울] %1 1-12 (완)").arg(Name), Name, Cats); detectives_ = add(Other, Other, 2); lights_ = add(Nobody, Nobody, 1);
            port_.answer_ = [](LookupPort::Service Id, const QString& Path) {
                const auto Text = QUrl::fromPercentEncoding(Path.toLatin1());
                if (Text.contains(Name)) return Id == LookupPort::Service::Kmas ? kmasList({kmasItem(Name + " 1")}) : yes24List(12);
                if (Text.contains(Other)) {
                    if (Id == LookupPort::Service::Yes24) return yes24List(0);
                    // Two people wrote a comic with this name, and the files name nobody.
                    auto First = kmasItem(Other + " 1", false, QStringLiteral("가람")), Second = kmasItem(Other + " 1", false, QStringLiteral("노을")); First["prdctNm"] = Other; Second["prdctNm"] = Other;
                    return kmasList({First, Second});
                }
                return Id == LookupPort::Service::Kmas ? kmasList({}) : yes24List(0);
            };
        }
        QStringList add(const QString& Folder, const QString& Title, int Count)
        {
            QStringList Out; QDir(dir_.path()).mkpath(Folder);
            for (int I = 1; I <= Count; ++I) {
                const auto File = QStringLiteral("%1 %2권.cbz").arg(Title).arg(I, 2, 10, QChar('0'));
                if (I == 1) { Out << makePictures(dir_.filePath(Folder), File, {60, 90}, 4); continue; }
                Out << QDir(dir_.filePath(Folder)).filePath(File); QFile::copy(Out.first(), Out.last());
            }
            return Out;
        }
        bool Settled(const ComicBatch& Batch) const
        {
            return QTest::qWaitFor([&] { if (Batch.Scanning() || !Batch.Count()) return false; for (int I = 0; I < Batch.Count(); ++I) if (Batch.Of(I) == ComicBatch::Verdict::Waiting) return false; return true; }, 30000);
        }
        int IndexOf(const ComicBatch& Batch, const QString& Title) const { for (int I = 0; I < Batch.Count(); ++I) if (Batch.At(I).files_.title_ == Title) return I; return -1; }
    };
    // A RAR 5 archive with stored files: nothing here can write one, and the samples of the library hold no pictures.
    bool makeRar(const QString& Path, const QList<std::pair<QByteArray, QByteArray>>& Entries)
    {
        const auto Sum = [](const QByteArray& Data) { quint32 Out = ~0u; for (const char One : Data) { Out ^= quint8(One); for (int I = 0; I < 8; ++I) Out = (Out >> 1) ^ (0xEDB88320u & (0u - (Out & 1u))); } return ~Out; };
        const auto Number = [](quint64 Value) { QByteArray Out; do { auto Part = quint8(Value & 0x7F); Value >>= 7; if (Value) Part |= 0x80; Out += char(Part); } while (Value); return Out; };
        const auto Fixed = [](quint32 Value) { QByteArray Out; for (int I = 0; I < 4; ++I) Out += char(Value >> (8 * I)); return Out; };
        const auto Block = [&](const QByteArray& Header) { const auto Sized = Number(quint64(Header.size())) + Header; return Fixed(Sum(Sized)) + Sized; };
        auto Out = QByteArray("Rar!\x1a\x07\x01\x00", 8) + Block(Number(1) + Number(0) + Number(0));
        for (const auto& [Name, Data] : Entries)
            Out += Block(Number(2) + Number(2) + Number(quint64(Data.size())) + Number(4) + Number(quint64(Data.size())) + Number(0x20) + Fixed(Sum(Data)) + Number(0) + Number(0) + Number(quint64(Name.size())) + Name) + Data;
        Out += Block(Number(5) + Number(0) + Number(0)); QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Out) == Out.size();
    }
    QString valueIn(const QString& Path, Field Element) { const auto Read = ReadBook(Path); return Read.HasValue() && Read.Value().info_ ? Read.Value().info_->Value(Element) : QString{}; }
}

void ComicBatchTests::namesMakeWorks()
{
    const auto Found = GroupBooks({"C:/b/[한여울] 별빛 서점의 고양이 1-12 (완)/별빛 서점의 고양이 10권.cbz", "C:/b/[한여울] 별빛 서점의 고양이 1-12 (완)/별빛 서점의 고양이 02권.cbz", "C:/b/new/[한여울] 별빛 서점의 고양이 13권.cbz",
        "C:/b/오후 네 시의 탐정 1권.cbr", "C:/b/[가람] 같은 이름 1권.cbz", "C:/b/[노을] 같은 이름 1권.cbz", "C:/b/북쪽 등대지기/01.cbz", "C:/b/북쪽 등대지기/02.cbz"});
    QStringList Titles; for (const auto& Work : Found) Titles << Work.title_ + '|' + Work.author_ + '|' + QString::number(Work.files_.size()); Titles.sort();
    QStringList Wanted{QStringLiteral("별빛 서점의 고양이|한여울|3"), QStringLiteral("오후 네 시의 탐정||1"), QStringLiteral("같은 이름|가람|1"), QStringLiteral("같은 이름|노을|1"), QStringLiteral("북쪽 등대지기||2")}; Wanted.sort(); QCOMPARE(Titles, Wanted);
    // In the order of the volumes, also across folders.
    const auto Cats = std::ranges::find(Found, Name, &WorkFiles::title_); QVERIFY(Cats != Found.end()); QVERIFY(Cats->files_[0].endsWith("02권.cbz") && Cats->files_[1].endsWith("10권.cbz") && Cats->files_[2].endsWith("13권.cbz"));
    QVERIFY(GroupBooks({}).isEmpty()); QCOMPARE(FormatCounts({"a.cbz", "b.cbz", "c.cbr"}), QStringLiteral("CBR 1개, CBZ 2개"));
}

void ComicBatchTests::foldersAreRead()
{
    Library Now; QDir Root(Now.dir_.path()); QVERIFY(Root.mkpath("deep/er")); QVERIFY(QFile::copy(Now.cats_[0], Root.filePath("deep/er/pages.zip"))); put(Root.filePath("deep/notes.txt"), "text");
    // A ZIP without pages is no book.
    QTemporaryDir Input; put(Input.filePath("a.txt"), "a"); put(Input.filePath("b.txt"), "b"); ArchiveUpdate Create; Create.add_ = {"a.txt", "b.txt"}; Create.archive_ = Root.filePath("deep/plain.zip").toStdString(); Create.inputDirectory_ = Input.path().toStdString(); Create.creation_ = hc::plugins::ArchiveCreationOptions{5, false}; QVERIFY(MakeBookBackend()->Update(Create, {}).HasValue());
    // A link back to the folder above ends nothing in a circle.
    QProcess Link; Link.start("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(Root.filePath("deep/loop")), QDir::toNativeSeparators(Root.path())}); QVERIFY(Link.waitForFinished() && !Link.exitCode());
    int Told = 0; auto Found = FindBooks({Root.path()}, {}, [&](int Count) { Told = Count; }); QCOMPARE(Found.size(), 7); QCOMPARE(Told, 7); QVERIFY(Found.contains(QDir::cleanPath(Root.filePath("deep/er/pages.zip")))); QVERIFY(std::ranges::none_of(Found, [](const QString& Path) { return Path.contains("loop") || Path.endsWith("plain.zip"); }));
    // The same file twice, and one the user named himself.
    QCOMPARE(FindBooks({Now.cats_[0], QFileInfo(Now.cats_[0]).absolutePath()}).size(), 3); std::stop_source Stop; Stop.request_stop(); QVERIFY(FindBooks({Root.path()}, Stop.get_token()).isEmpty());
    QVERIFY(QDir().rmdir(Root.filePath("deep/loop")));
}

void ComicBatchTests::menuCountsBooks()
{
    Library Now; const auto Whole = ProbeBook(Now.dir_.path()); QCOMPARE(Whole.pages_, 0); QCOMPARE(Whole.books_, 6); QCOMPARE(Whole.infos_, 0); QVERIFY(!Whole.failed_);
    QVERIFY(!makePictures(Now.dir_.path(), "with.cbz", {60, 90}, 4, "<?xml version=\"1.0\"?><ComicInfo><Series>S</Series></ComicInfo>").isEmpty()); const auto More = ProbeBook(Now.dir_.path()); QCOMPARE(More.books_, 7); QCOMPARE(More.infos_, 1);
    QTemporaryDir Empty; QCOMPARE(ProbeBook(Empty.path()).books_, 0);
}

void ComicBatchTests::certainWorksArePicked()
{
    Library Now; ComicBatch Batch(&Now.host_, {}); Batch.Open({Now.dir_.path()}); QVERIFY(Batch.Scanning()); QVERIFY(Now.Settled(Batch)); QCOMPARE(Batch.Count(), 3); QCOMPARE(Batch.Files(), 6);
    const int Cat = Now.IndexOf(Batch, Name), Detective = Now.IndexOf(Batch, Other), Light = Now.IndexOf(Batch, Nobody); QVERIFY(Cat >= 0 && Detective >= 0 && Light >= 0);
    QCOMPARE(Batch.Of(Cat), ComicBatch::Verdict::Certain); QVERIFY2(Batch.State(Cat).startsWith(QStringLiteral("확실")), qPrintable(Batch.State(Cat))); QCOMPARE(Batch.Detail(Cat), QStringLiteral("한여울 · 1–3권 · CBZ 3개"));
    QCOMPARE(Batch.Of(Detective), ComicBatch::Verdict::Check); QCOMPARE(Batch.State(Detective), QStringLiteral("후보 2개가 비슷함")); QCOMPARE(Batch.Of(Light), ComicBatch::Verdict::Check); QCOMPARE(Batch.State(Light), QStringLiteral("결과 없음"));
    QCOMPARE(Batch.Picked(), QList<int>{Cat}); Batch.Pick(Light, true); QCOMPARE(Batch.Picked(), QList<int>{Cat});
    // The user decides: his candidate counts.
    Batch.At(Detective).finder_->Choose(1); QVERIFY(Batch.Confirm(Detective)); QCOMPARE(Batch.Picked().size(), 2); QCOMPARE(Batch.Unsaved(), 1); QCOMPARE(Batch.At(Detective).session_->ViewOne(Now.detectives_[0], Key::Writer).text_, Batch.At(Detective).finder_->Work()->Detail(false).section(QStringLiteral(" · "), 0, 0)); QVERIFY(!Batch.Confirm(Light));
    // A better name is looked up again.
    const auto Before = Now.port_.calls_.size(); Batch.Rename(Light, Name, QStringLiteral("한여울")); QVERIFY(QTest::qWaitFor([&] { return Batch.Of(Light) == ComicBatch::Verdict::Certain; }, 5000)); QVERIFY(Now.port_.calls_.size() > Before); QVERIFY(Batch.Picked().contains(Light)); QCOMPARE(Batch.At(Light).session_->ViewOne(Now.lights_[0], Key::Series).text_, Name);
    // Reading the folder again keeps what was accepted.
    const auto* Kept = Batch.At(Detective).session_.get(); Batch.Regroup(); QVERIFY(Now.Settled(Batch)); QCOMPARE(Batch.At(Now.IndexOf(Batch, Other)).session_.get(), Kept); QVERIFY(Batch.At(Now.IndexOf(Batch, Other)).confirmed_);
}

void ComicBatchTests::planTellsEveryFile()
{
    Library Now; QTemporaryDir Room; const auto Xml = QByteArray("<?xml version=\"1.0\"?><ComicInfo><Series>") + Name.toUtf8() + "</Series><Publisher>Mine</Publisher></ComicInfo>";
    // The second volume has a document already.
    QVERIFY(QFile::remove(Now.cats_[1])); QVERIFY(!makePictures(QFileInfo(Now.cats_[1]).absolutePath(), QFileInfo(Now.cats_[1]).fileName(), {60, 90}, 4, Xml).isEmpty());
    ComicBatch Batch(&Now.host_, {}); Batch.Open({QFileInfo(Now.cats_[0]).absolutePath()}); QVERIFY(Now.Settled(Batch)); QCOMPARE(Batch.Count(), 1); if (!Batch.Picked().size()) QVERIFY(Batch.Confirm(0));
    auto Rows = PlanRows(Batch); QCOMPARE(Rows.size(), 3); QCOMPARE(Rows[0].what_, SaveRow::What::New); QCOMPARE(Rows[1].what_, SaveRow::What::Fill); QVERIFY(Rows[0].count_ > Rows[1].count_); QVERIFY(Rows[1].count_ > 0); QCOMPARE(Rows[0].size_, QFileInfo(Now.cats_[0]).size()); QCOMPARE(NeededSpace(Rows), std::ranges::max(Rows, {}, &SaveRow::size_).size_);
    // The value of the user stays unless he asks for new ones.
    QCOMPARE(Batch.At(0).session_->ViewOne(Now.cats_[1], Key::Publisher).text_, "Mine"); Batch.Adjust([](ComicSettings& Set) { Set.existing_ = ComicSettings::Existing::Overwrite; }); Rows = PlanRows(Batch); QCOMPARE(Rows[1].what_, SaveRow::What::Replace); QCOMPARE(Batch.At(0).session_->ViewOne(Now.cats_[1], Key::Publisher).text_, QStringLiteral("예시출판"));
    Batch.Adjust([](ComicSettings& Set) { Set.existing_ = ComicSettings::Existing::Skip; }); Rows = PlanRows(Batch); QCOMPARE(Rows[1].what_, SaveRow::What::Skip); QVERIFY(!Rows[1].reason_.isEmpty()); QVERIFY(!Rows[1].Wanted()); QCOMPARE(Rows[0].what_, SaveRow::What::New);
    Batch.Adjust([](ComicSettings& Set) { Set.existing_ = ComicSettings::Existing::FillEmpty; }); Rows = PlanRows(Batch); QCOMPARE(Rows[1].what_, SaveRow::What::Fill); QCOMPARE(Batch.At(0).session_->ViewOne(Now.cats_[1], Key::Publisher).text_, "Mine");
    // Covers make the files larger, and the save waits for them.
    Now.port_.picture_ = picture({200, 300}); const auto Plain = Rows[0].size_; Batch.Adjust([](ComicSettings& Set) { Set.cover_ = true; }); QVERIFY(Batch.Loading() > 0); QTRY_COMPARE(Batch.Loading(), 0); Rows = PlanRows(Batch); QVERIFY(Rows[0].size_ > Plain);
    Batch.Adjust([](ComicSettings& Set) { Set.cover_ = false; }); QCOMPARE(PlanRows(Batch)[0].size_, Plain);
}

void ComicBatchTests::onlyWantedFilesAreSaved()
{
    Library Now; ComicBatch Batch(&Now.host_, {}); Batch.Open({Now.dir_.path()}); QVERIFY(Now.Settled(Batch)); const int Cat = Now.IndexOf(Batch, Name), Detective = Now.IndexOf(Batch, Other); QVERIFY(Batch.Confirm(Detective));
    QHash<QString, QByteArray> Before; for (const auto& Path : Now.cats_ + Now.detectives_ + Now.lights_) Before[Path] = digest(Path);
    auto Rows = PlanRows(Batch); QCOMPARE(Rows.size(), 5); for (auto& Row : Rows) if (Row.path_ == Now.cats_[1]) Row.picked_ = false;
    ComicSaveRun Run(&Now.host_, Rows, 30); QCOMPARE(Run.Rows().size(), 4); QSignalSpy Ended(&Run, &ComicSaveRun::finished); QVERIFY(Run.Start()); QVERIFY(Run.Running()); QVERIFY(Batch.At(Cat).session_->Saving()); QVERIFY(Ended.wait(30000)); Batch.Saved(Run.Rows());
    // One job for the files of both works.
    QCOMPARE(Now.host_.labels_.size(), 1); QCOMPARE(Run.Done(), 4); QCOMPARE(Run.Failed(), 0); QVERIFY(!Batch.At(Cat).session_->Saving()); for (int I = 0; I < Batch.Count(); ++I) QVERIFY(waitReady(*Batch.At(I).session_));
    QCOMPARE(valueIn(Now.cats_[0], Field::Series), Name); QCOMPARE(valueIn(Now.cats_[2], Field::Volume), "3"); QCOMPARE(valueIn(Now.detectives_[1], Field::Series), Other); QCOMPARE(digest(Now.cats_[1]), Before[Now.cats_[1]]); QCOMPARE(digest(Now.lights_[0]), Before[Now.lights_[0]]);
    QCOMPARE(Batch.State(Cat), QStringLiteral("저장됨")); QVERIFY(Batch.Picked().isEmpty()); QCOMPARE(Batch.Unsaved(), 0);
    // And everything back.
    QVERIFY(Run.CanUndo()); QVERIFY(Run.Undo()); QVERIFY(Run.Undoing()); QVERIFY(Ended.wait(30000)); QCOMPARE(Run.Done(), 0); QVERIFY(!Run.CanUndo()); for (const auto& Path : Now.cats_ + Now.detectives_) QVERIFY2(!ReadBook(Path).Value().HasInfo(), qPrintable(Path)); QCOMPARE(StateText(Run.Rows()[0]), QStringLiteral("되돌림"));
}

void ComicBatchTests::stopAndGoOn()
{
    Library Now(100); ComicBatch Batch(&Now.host_, {}); Batch.Open({QFileInfo(Now.cats_[0]).absolutePath()}); QVERIFY(Now.Settled(Batch)); QCOMPARE(Batch.Files(), 100); if (Batch.Picked().isEmpty()) QVERIFY(Batch.Confirm(0));
    ComicSaveRun Run(&Now.host_, PlanRows(Batch), 30); QCOMPARE(Run.Rows().size(), 100); QHash<QString, QByteArray> Before; for (const auto& Path : Now.cats_) Before[Path] = digest(Path);
    QSignalSpy Ended(&Run, &ComicSaveRun::finished); QVERIFY(Run.Start()); QVERIFY(QTest::qWaitFor([&] { return Run.Position() >= 3 || !Run.Running(); }, 30000)); QVERIFY2(Run.Running(), "The save was over before it could be stopped"); QVERIFY(Run.BytesTotal() > 0); Run.Stop(); QVERIFY(Ended.count() || Ended.wait(30000));
    const int First = Run.Done(); QVERIFY(First > 0 && First < 100); QCOMPARE(Run.Failed(), 0); QCOMPARE(Run.Left(), 100 - First);
    // Whole files only: with the document, or as they were.
    int With = 0; for (const auto& Row : Run.Rows()) { if (Row.state_ == SaveRow::State::Done) { ++With; QCOMPARE(valueIn(Row.path_, Field::Series), Name); } else QCOMPARE(digest(Row.path_), Before[Row.path_]); } QCOMPARE(With, First);
    for (const auto& Entry : QDir(QFileInfo(Now.cats_[0]).absolutePath()).entryList(QDir::Files | QDir::Hidden)) QVERIFY2(Entry.endsWith(".cbz"), qPrintable(Entry));
    QVERIFY(waitReady(*Batch.At(0).session_)); QVERIFY(Run.Start()); QCOMPARE(Run.Total(), 100 - First); QVERIFY(Ended.wait(60000)); QCOMPARE(Run.Done(), 100); QCOMPARE(Run.Left(), 0); for (int I = 0; I < 100; I += 11) QCOMPARE(valueIn(Now.cats_[I], Field::Volume), QString::number(I + 1));
    // Both saves are taken back.
    QVERIFY(waitReady(*Batch.At(0).session_)); Ended.clear(); QVERIFY(Run.Undo()); QVERIFY(QTest::qWaitFor([&] { return Ended.count() > 0; }, 60000)); QCOMPARE(Run.Done(), 0); for (int I = 0; I < 100; I += 9) QVERIFY(!ReadBook(Now.cats_[I]).Value().HasInfo());
}

void ComicBatchTests::failuresCanBeTriedAgain()
{
    Library Now; ComicBatch Batch(&Now.host_, {}); Batch.Open({QFileInfo(Now.cats_[0]).absolutePath()}); QVERIFY(Now.Settled(Batch)); if (Batch.Picked().isEmpty()) QVERIFY(Batch.Confirm(0));
    const auto Before = digest(Now.cats_[1]); ComicSaveRun Run(&Now.host_, PlanRows(Batch), 30); QSignalSpy Ended(&Run, &ComicSaveRun::finished);
    {
        // Another program has the second volume open.
        const auto Held = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Now.cats_[1]).utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); QVERIFY(Held != INVALID_HANDLE_VALUE); const auto Close = qScopeGuard([&] { CloseHandle(Held); });
        // Not for a moment the window says that this file was saved.
        bool Wrong = false; const auto Watch = connect(&Run, &ComicSaveRun::changed, this, [&] { Wrong |= Run.Rows()[1].state_ == SaveRow::State::Done; });
        QVERIFY(Run.Start()); QVERIFY(Ended.wait(60000)); disconnect(Watch); QVERIFY(!Wrong); QCOMPARE(Run.Done(), 2); QCOMPARE(Run.Failed(), 1); QCOMPARE(Run.Rows()[1].state_, SaveRow::State::Failed); QVERIFY(Run.Rows()[1].error_); QVERIFY(!StateText(Run.Rows()[1]).isEmpty()); QCOMPARE(digest(Now.cats_[1]), Before);
    }
    Batch.Saved(Run.Rows()); QVERIFY(Batch.State(0) != QStringLiteral("저장됨")); QVERIFY(waitReady(*Batch.At(0).session_)); QVERIFY(Run.Start()); QCOMPARE(Run.Total(), 1); QVERIFY(Ended.wait(30000)); QCOMPARE(Run.Done(), 3); QCOMPARE(valueIn(Now.cats_[1], Field::Series), Name);
}

void ComicBatchTests::rarBecomesCbz()
{
    Library Now; const auto Folder = QFileInfo(Now.cats_[0]).absolutePath(); const auto Rar = QDir(Folder).filePath(Name + QStringLiteral(" 04권.cbr")); QVERIFY(makeRar(Rar, {{"001.jpg", picture({60, 90})}, {"002.jpg", picture({61, 90})}, {"003.jpg", picture({62, 90})}, {QByteArray("읽을 것.txt"), "a"}})); const auto Before = digest(Rar); const auto Count = [](const Book& Of) { return Of.images_.size() + Of.others_; }; const auto Files = Count(ReadBook(Rar).Value());
    // One file on its own: the question comes once, and the answer is kept only when the user wants that.
    for (const bool Always : {false, true}) {
        ComicSession Session(&Now.host_, {}); Session.Select({Rar}); QVERIFY(waitReady(Session)); Session.Edit(Key::Series, "a"); QVERIFY(Session.AsksRar({Rar})); bool Asked = false; Now.host_.rar_.reset();
        QTimer::singleShot(0, this, [&] { auto* Ask = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!Ask) { for (auto* Top : QApplication::topLevelWidgets()) if (Top->objectName() == "comicRar") Ask = qobject_cast<QMessageBox*>(Top); } if (!Ask) return; Asked = true; Ask->checkBox()->setChecked(Always); Ask->defaultButton()->click(); });
        QVERIFY(AskRar(nullptr, Session)); QVERIFY(Asked); QVERIFY(!Session.AsksRar({Rar})); QCOMPARE(Now.host_.rar_.has_value(), Always); QVERIFY(!Always || *Now.host_.rar_ == ComicSettings::RarPolicy::Convert); QVERIFY(AskRar(nullptr, Session)); QCOMPARE(digest(Rar), Before);
    }
    ComicBatch Batch(&Now.host_, [] { ComicSettings Set; Set.rar_ = ComicSettings::RarPolicy::Convert; return Set; }()); Batch.Open({Folder}); QVERIFY(Now.Settled(Batch)); QCOMPARE(Batch.Files(), 4); if (Batch.Picked().isEmpty()) QVERIFY(Batch.Confirm(0));
    auto Rows = PlanRows(Batch); const auto Row = std::ranges::find(Rows, SaveRow::What::Convert, &SaveRow::what_); QVERIFY(Row != Rows.end()); QCOMPARE(Row->path_, Rar); QVERIFY(NeededSpace(Rows) >= 2 * Row->size_);
    ComicSaveRun Run(&Now.host_, Rows, 30); QSignalSpy Ended(&Run, &ComicSaveRun::finished); QVERIFY(Run.Start()); QVERIFY(Ended.wait(60000)); QCOMPARE(Run.Failed(), 0); QCOMPARE(Run.Done(), 4);
    const auto Made = ConvertedPath(Rar); QVERIFY(Made.endsWith("04권.cbz")); QVERIFY(QFileInfo::exists(Made)); QCOMPARE(digest(Rar), Before); QCOMPARE(valueIn(Made, Field::Volume), "4"); QCOMPARE(Count(ReadBook(Made).Value()), Files);
    // Taking it back puts the new file into the recycle bin. The original was never touched.
    for (int I = 0; I < Batch.Count(); ++I) QVERIFY(waitReady(*Batch.At(I).session_)); QVERIFY(Run.Undo()); QVERIFY(Ended.wait(60000)); QVERIFY(!QFileInfo::exists(Made)); QCOMPARE(digest(Rar), Before);
}

void ComicBatchTests::windowAndDialogs()
{
    Library Now; QTemporaryDir Bin; QVERIFY(QFile::copy(Now.cats_[0], QDir(QFileInfo(Now.cats_[0]).absolutePath()).filePath(Name + QStringLiteral(" 05권.cbz")))); Now.port_.picture_ = picture({160, 230});
    ComicBatchWindow Window(&Now.host_, {}, {Now.dir_.path()}); Window.resize(1440, 868); Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window)); auto* Batch = Window.Batch(); QVERIFY(Now.Settled(*Batch)); auto* Works = Window.Works(); QCOMPARE(Works->CountOf(WorkList::Filter::All), 3); QCOMPARE(Works->CountOf(WorkList::Filter::Certain), 1); QCOMPARE(Works->CountOf(WorkList::Filter::Check), 2);
    const int Cat = Now.IndexOf(*Batch, Name), Detective = Now.IndexOf(*Batch, Other), Light = Now.IndexOf(*Batch, Nobody); Works->Select(Cat); QTRY_VERIFY(Window.Pane()); QTRY_VERIFY(Window.Pane()->Links()->isVisible());
    // Four files, and at its place the volume between them which has none.
    QTRY_COMPARE(Window.Pane()->Links()->rowCount(), 5); QCOMPARE(Window.Pane()->Links()->item(3, 0)->text(), QStringLiteral("파일 없음")); QCOMPARE(Window.Pane()->Links()->item(3, 1)->text(), Name + QStringLiteral(" 4권")); QCOMPARE(Window.Pane()->Links()->item(3, 3)->text(), QStringLiteral("건너뜀")); QVERIFY(Window.Pane()->Links()->item(4, 0)->text().contains("05")); QVERIFY(Window.SaveButton()->isEnabled()); QVERIFY(!Window.ConfirmButton()->text().isEmpty()); shoot(Window, "batch-certain");
    Works->Select(Detective); QTRY_VERIFY(Window.Pane()->isVisible()); QVERIFY(!Window.ConfirmButton()->isEnabled() || Batch->At(Detective).finder_->Work()); shoot(Window, "batch-check"); Batch->At(Detective).finder_->Choose(0); QTRY_VERIFY(Window.ConfirmButton()->isEnabled());
    // Accepting goes on to the next work which needs a look.
    Window.ConfirmButton()->click(); QCOMPARE(Works->Current(), Light); QCOMPARE(Batch->Picked().size(), 2); QCOMPARE(Works->CountOf(WorkList::Filter::Check), 1); QVERIFY(Window.findChild<QLabel*>("comicSummary")->text().contains(QStringLiteral("작품 2개"))); shoot(Window, "batch-nothing");
    // The button for the site tells which work it is for.
    { QSignalSpy Site(&Window, &ComicBatchWindow::browserRequested); auto* Go = Window.Pane()->findChild<QAbstractButton*>("comicBrowser"); QVERIFY(Go && Go->isVisible()); Go->click(); QCOMPARE(Site.size(), 1); QCOMPARE(Site[0][0].toInt(), Light); }
    // The name takes the first line, beside the button which corrects it.
    { auto* Parts = Window.Pane()->findChild<QWidget*>("comicNameParts"); auto* Go = Window.Pane()->findChild<QAbstractButton*>("comicFix"); QVERIFY(Parts && Go); QCOMPARE(Parts->geometry().top(), Go->geometry().top()); QVERIFY(Parts->geometry().right() < Go->geometry().left()); }
    // The name can be corrected.
    auto* Fix = Window.Pane()->findChild<QAbstractButton*>("comicFix"); QVERIFY(Fix && Fix->isVisible()); Fix->click(); auto* Title = Window.Pane()->findChild<QLineEdit*>("comicFixTitle"); QVERIFY(Title->isVisible()); QCOMPARE(Title->text(), Nobody); Title->setText(Name); QTest::keyClick(Title, Qt::Key_Return); QTRY_COMPARE(Batch->At(Light).files_.title_, Name); QTRY_VERIFY(Batch->At(Light).finder_->Work());
    // The keyboard picks and leaves out.
    Works->Select(Cat); Works->setFocus(); QTest::keyClick(Works, Qt::Key_Space); QVERIFY(!Batch->At(Cat).picked_); QTest::keyClick(Works, Qt::Key_Space); QVERIFY(Batch->At(Cat).picked_);

    ComicPlanDialog Plan(Batch); Plan.show(); QVERIFY(QTest::qWaitForWindowExposed(&Plan)); const int Files = int(Plan.Rows().size()); QCOMPARE(Plan.Table()->rowCount(), Files); QVERIFY(Plan.SaveButton()->text().contains(QString::number(Files))); shoot(Plan, "plan");
    Plan.Table()->item(1, 0)->setCheckState(Qt::Unchecked); QVERIFY(Plan.SaveButton()->text().contains(QString::number(Files - 1))); QVERIFY(!Plan.Rows()[1].Wanted()); auto* Values = Plan.findChild<QAbstractButton*>("comicPlanValues"); Values->click(); auto* Detail = Plan.findChild<QTableWidget*>("comicPlanDetail"); QTRY_VERIFY(Detail->isVisible() && Detail->rowCount() > 5); shoot(Plan, "plan-values");
    // The choice of the user survives other settings.
    auto* Existing = Plan.findChild<QComboBox*>("comicPlanExisting"); Existing->setCurrentIndex(1); emit Existing->activated(1); QVERIFY(!Plan.Rows()[1].Wanted()); QCOMPARE(Batch->Settings().existing_, ComicSettings::Existing::Overwrite); Plan.findChild<fm::ui::SegmentedControl*>("comicPlanFilter")->setCurrentIndex(4); QCOMPARE(Plan.Table()->rowCount(), 0); Plan.findChild<fm::ui::SegmentedControl*>("comicPlanFilter")->setCurrentIndex(0);

    auto* Run = new ComicSaveRun(&Now.host_, Plan.Rows(), 30); const auto Held = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Now.cats_[0]).utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); const auto Close = qScopeGuard([&] { if (Held != INVALID_HANDLE_VALUE) CloseHandle(Held); });
    ComicRunDialog Dialog(Run); Dialog.show(); QVERIFY(QTest::qWaitForWindowExposed(&Dialog)); QSignalSpy Ended(Run, &ComicSaveRun::finished); QVERIFY(Run->Start()); QVERIFY(Dialog.findChild<QAbstractButton*>("comicRunStop")->isVisible()); if (const auto To = qEnvironmentVariable("HC_COMIC_SHOTS"); !To.isEmpty()) { QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest); QVERIFY(Dialog.grab().save(QDir(To).filePath("run-start.png"))); } QTRY_VERIFY_WITH_TIMEOUT(Run->Position() > 0 || !Run->Running(), 30000); shoot(Dialog, "run"); QVERIFY(Ended.count() || Ended.wait(60000));
    // What failed comes first, and can be tried again.
    QCOMPARE(Run->Failed(), 1); QVERIFY(Dialog.Headline().contains(QStringLiteral("1개 저장하지 못함"))); QCOMPARE(Dialog.Table()->item(0, 0)->text(), QFileInfo(Now.cats_[0]).fileName()); QVERIFY(Dialog.findChild<QAbstractButton*>("comicRunAgain")->isVisible()); QVERIFY(!Dialog.findChild<QAbstractButton*>("comicRunStop")->isVisible()); QVERIFY(Dialog.findChild<QAbstractButton*>("comicRunUndo")->isVisible()); shoot(Dialog, "run-done");
    // No text is cut off below its last line.
    for (auto* Text : Dialog.findChildren<fm::ui::Label*>() + Plan.findChildren<fm::ui::Label*>()) if (Text->isVisible() && Text->wordWrap()) QVERIFY2(Text->height() >= Text->heightForWidth(Text->width()), qPrintable(Text->text()));
    // Every column fits.
    for (auto* Table : {Dialog.Table(), Plan.Table()}) { int Wide = 0; for (int I = 0; I < Table->columnCount(); ++I) Wide += Table->columnWidth(I); QVERIFY(Wide <= Table->viewport()->width() + 1); }
}

void ComicBatchTests::initTestCase() { dress(); }

QTEST_MAIN(ComicBatchTests)
