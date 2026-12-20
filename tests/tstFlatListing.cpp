#include "UniqueLibs/flatListingSession.hpp"
#include "UniqueLibs/inputGate.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include <QKeyEvent>
#include <QtTest>

using namespace hc;

// 평면 보기 열거 세션: 고정 트리에서 항목 수 · 상대 경로 · 깊이 · 깊이 제한 · 표시 대상 · 취소.
class FlatListingTests : public QObject
{
    Q_OBJECT
    struct Run { std::vector<storage::EntrySnapshot> entries_; flat::Status status_; int batches_ = 0; };
    static Run list(flat::ListingOptions Options, int Interval = 10)
    {
        Run Result;
        flat::ListingSession Session(nullptr, storage::MakeNativeReadProvider(storage::LocatorKind::Local), std::move(Options));
        Session.append_ = [&](auto Entries) { ++Result.batches_; for (auto& Entry : Entries) Result.entries_.push_back(std::move(Entry)); };
        Session.status_ = [&](const flat::Status& Status) { Result.status_ = Status; };
        Session.Start(Interval);
        // 값을 돌려주는 함수라 QTRY_* 대신 직접 기다린다. 끝나지 않으면 호출부의 비교가 실패한다.
        QDeadlineTimer Deadline(15000);
        while (Session.Running() && !Deadline.hasExpired()) QTest::qWait(10);
        Result.status_ = Session.CurrentStatus();
        return Result;
    }
    QTemporaryDir dir_;
    QString base_;
private slots:
    void initTestCase()
    {
        QVERIFY(dir_.isValid()); QDir Root(dir_.path());
        for (const auto* Folder : {"d1/d2", "empty"}) QVERIFY(Root.mkpath(Folder));
        for (const auto* File : {"a.txt", "d1/b.txt", "d1/d2/c.txt"}) { QFile Out(Root.filePath(File)); QVERIFY(Out.open(QIODevice::WriteOnly)); Out.write(File); }
        base_ = flat::NormalizedBase(dir_.path());
    }
    void pathHelpers()
    {
        QCOMPARE(flat::NormalizedBase("C:/Work/"), QString("C:\\Work"));
        QCOMPARE(flat::NormalizedBase("C:"), QString("C:\\"));
        QCOMPARE(flat::NormalizedBase("C:\\"), QString("C:\\"));
        QCOMPARE(flat::RelativeParent("C:\\Work", "C:\\Work\\a\\b.txt"), QString("a"));
        QCOMPARE(flat::RelativeParent("C:\\Work", "C:\\Work\\b.txt"), QString());
        QCOMPARE(flat::RelativeParent("C:\\", "C:\\a\\b\\c.txt"), QString("a\\b"));
        QCOMPARE(flat::RelativeParent("c:\\work", "C:\\Work\\x\\y.txt"), QString("x"));
        QCOMPARE(flat::RelativeDepth(std::string("C:\\Work").size(), "C:\\Work\\file.txt"), 0);
        QCOMPARE(flat::RelativeDepth(std::string("C:\\Work").size(), "C:\\Work\\a\\b\\file.txt"), 2);
        QCOMPARE(flat::RelativeDepth(std::string("C:\\").size(), "C:\\a\\file.txt"), 1);
    }
    void filesWithDepth()
    {
        flat::ListingOptions Options; Options.base_ = base_; Options.roots_ = {{storage::LocatorKind::Local, base_.toStdString()}};
        const auto Result = list(Options);
        QVERIFY(Result.status_.completed_); QVERIFY(Result.status_.failure_.isEmpty());
        QCOMPARE(Result.entries_.size(), std::size_t(3)); QCOMPARE(Result.status_.published_, quint64(3));
        QCOMPARE(Result.status_.folders_, quint64(4)); // 기준 · d1 · d2 · empty
        QStringList Relative;
        for (const auto& Entry : Result.entries_) {
            QVERIFY(!Entry.directory_);
            // 경로는 위치 자체다. 행마다 "filesystemPath" 힌트로 복사하지 않고, 0인 reparseTag와 형식 설명도 담지 않는다.
            QVERIFY(Entry.locatorIsPath_); QVERIFY(!Entry.hints_.contains("filesystemPath"));
            QVERIFY(!Entry.hints_.contains("reparseTag")); QVERIFY(!Entry.hints_.contains("typeDescription"));
            QVERIFY(storage::FilesystemPath(Entry)); QCOMPARE(*storage::FilesystemPath(Entry), Entry.locator_.root_);
            Relative.append(flat::RelativeParent(base_, QString::fromStdString(Entry.locator_.root_)) + "|"
                + QString::number(flat::RelativeDepth(base_.toStdString().size(), Entry.locator_.root_)));
        }
        Relative.sort();
        QCOMPARE(Relative, (QStringList{"d1\\d2|2", "d1|1", "|0"}));
    }
    void depthAndItems()
    {
        flat::ListingOptions Options; Options.base_ = base_; Options.roots_ = {{storage::LocatorKind::Local, base_.toStdString()}};
        Options.maxDepth_ = 1;
        QCOMPARE(list(Options).entries_.size(), std::size_t(2));
        Options.maxDepth_ = 0;
        QCOMPARE(list(Options).entries_.size(), std::size_t(1));
        Options.maxDepth_ = std::numeric_limits<int>::max(); Options.items_ = flat::Items::FilesAndFolders;
        QCOMPARE(list(Options).entries_.size(), std::size_t(6));
        Options.items_ = flat::Items::Folders;
        const auto Folders = list(Options);
        QCOMPARE(Folders.entries_.size(), std::size_t(3));
        for (const auto& Entry : Folders.entries_) QVERIFY(Entry.directory_);
    }
    void selectedRoots()
    {
        // 선택한 폴더만: 상대 경로는 여전히 기준 폴더 기준이다.
        flat::ListingOptions Options; Options.base_ = base_;
        Options.roots_ = {{storage::LocatorKind::Local, (base_ + "\\d1").toStdString()}};
        const auto Result = list(Options);
        QCOMPARE(Result.entries_.size(), std::size_t(2));
        for (const auto& Entry : Result.entries_) QVERIFY(flat::RelativeParent(base_, QString::fromStdString(Entry.locator_.root_)).startsWith("d1"));
    }
    void missingRootFails()
    {
        flat::ListingOptions Options; Options.base_ = base_ + "\\none";
        Options.roots_ = {{storage::LocatorKind::Local, (base_ + "\\none").toStdString()}};
        const auto Result = list(Options);
        QVERIFY(!Result.status_.failure_.isEmpty()); QVERIFY(!Result.status_.completed_); QCOMPARE(Result.entries_.size(), std::size_t(0));
    }
    void snapshotsMoveWithHints()
    {
        // 벡터 재할당이 항목을 복사하지 않고 옮긴다(EntryHints의 noexcept 이동). 힌트 대입 문법은 std::map 그대로다.
        static_assert(std::is_nothrow_move_constructible_v<storage::EntrySnapshot>);
        storage::EntrySnapshot Entry; Entry.name_ = "a.txt"; Entry.hints_ = {{"filesystemPath", "C:\\a.txt"}};
        std::map<std::string, std::string> Plain{{"one", "1"}}; storage::EntryHints Copied = Plain; Copied = Plain;
        QCOMPARE(Copied.at("one"), std::string("1"));
        std::vector<storage::EntrySnapshot> Entries; Entries.push_back(Entry);
        for (int Index = 0; Index < 100; ++Index) Entries.push_back(Entry);
        QCOMPARE(Entries.front().hints_.at("filesystemPath"), std::string("C:\\a.txt"));
        auto Moved = std::move(Entries.back());
        QVERIFY(Moved.hints_ == Entry.hints_); QVERIFY(!(Moved.hints_ != Entry.hints_));
    }
    void publishIsChunkedByUiCost()
    {
        // 느린 UI(행당 20 µs)라면 한 번에 넘기는 양이 최소 조각(4096)으로 줄고, 모든 항목이 순서대로 한 번씩 도착한다.
        QTemporaryDir Dir; QVERIFY(Dir.isValid());
        constexpr int Count = 9000;
        for (int Index = 0; Index < Count; ++Index) { QFile Out(Dir.filePath(QString("f%1.txt").arg(Index, 5, 10, QChar('0')))); QVERIFY(Out.open(QIODevice::WriteOnly)); }
        const auto Base = flat::NormalizedBase(Dir.path());
        flat::ListingOptions Options; Options.base_ = Base; Options.roots_ = {{storage::LocatorKind::Local, Base.toStdString()}};
        flat::ListingSession Session(nullptr, storage::MakeNativeReadProvider(storage::LocatorKind::Local), Options);
        std::size_t Largest = 0, Total = 0; int Batches = 0; QSet<QString> Seen;
        Session.append_ = [&](auto Entries) {
            ++Batches; Largest = std::max(Largest, Entries.size()); Total += Entries.size();
            for (const auto& Entry : Entries) Seen.insert(QString::fromStdString(Entry.name_));
            QThread::usleep(qulonglong(Entries.size()) * 20);
        };
        Session.Start(10);
        QTRY_VERIFY_WITH_TIMEOUT(!Session.Running(), 30000);
        QVERIFY(Session.CurrentStatus().completed_);
        QCOMPARE(Total, std::size_t(Count)); QCOMPARE(Seen.size(), Count); QCOMPARE(Session.CurrentStatus().published_, quint64(Count));
        QVERIFY2(Largest <= 4096, QByteArray::number(qulonglong(Largest)));
        QVERIFY(Batches >= 3);
    }
    void publishWaitsForNavigationInput()
    {
        // 방향키가 이어지는 동안은 행을 넘기지 않는다(4,096행 묶음 하나가 0.1초를 넘겨 키 반복을 놓쳤다).
        // 입력이 계속되어도 1초마다 키 반복 간격 안에 끝나는 작은 묶음은 넘기고, 입력이 멈추면 나머지가 모두 도착한다.
        (void)hc::ui::InputGate::SinceInput();
        QTemporaryDir Dir; QVERIFY(Dir.isValid());
        constexpr int Count = 9000;
        for (int Index = 0; Index < Count; ++Index) { QFile Out(Dir.filePath(QString("k%1.txt").arg(Index, 5, 10, QChar('0')))); QVERIFY(Out.open(QIODevice::WriteOnly)); }
        const auto Base = flat::NormalizedBase(Dir.path());
        flat::ListingOptions Options; Options.base_ = Base; Options.roots_ = {{storage::LocatorKind::Local, Base.toStdString()}};
        flat::ListingSession Session(nullptr, storage::MakeNativeReadProvider(storage::LocatorKind::Local), Options);
        QObject Target; QElapsedTimer Clock; bool Typing = false; qint64 TypingFrom = -1; std::size_t Total = 0;
        QList<QPair<qint64, std::size_t>> DuringInput;
        const auto Press = [&] { QKeyEvent Key(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier); QCoreApplication::sendEvent(&Target, &Key); };
        Session.append_ = [&](auto Entries) {
            Total += Entries.size();
            if (Typing) DuringInput.append({Clock.elapsed() - TypingFrom, Entries.size()});
            QThread::usleep(qulonglong(Entries.size()) * 20);
            // 첫 묶음이 보인 직후부터 키를 30 ms 간격(자동 반복)으로 누른다.
            if (TypingFrom < 0) { Typing = true; TypingFrom = Clock.elapsed(); Press(); }
        };
        QTimer Repeat; Repeat.setInterval(30); connect(&Repeat, &QTimer::timeout, &Target, [&] { if (Typing) Press(); });
        Clock.start(); Repeat.start(); Session.Start(10);
        QTRY_VERIFY_WITH_TIMEOUT(TypingFrom >= 0, 15000);
        while (Clock.elapsed() - TypingFrom < 1800) QTest::qWait(10);
        Typing = false; Repeat.stop();
        QVERIFY(Total < std::size_t(Count));
        QTRY_VERIFY_WITH_TIMEOUT(!Session.Running(), 30000);
        QCOMPARE(Total, std::size_t(Count)); QCOMPARE(Session.CurrentStatus().published_, quint64(Count));
        // 입력 첫 0.8초에는 넘기지 않는다. 1초 상한에서는 작은 묶음(행당 20 µs → 12 ms 예산이면 약 600행)만 넘긴다.
        QVERIFY(!DuringInput.isEmpty());
        for (const auto& [At, Size] : DuringInput) {
            QVERIFY2(At >= 800, QByteArray::number(At));
            QVERIFY2(Size <= 1024, QByteArray::number(qulonglong(Size)));
        }
    }
    void stopPublishesFoundInChunks()
    {
        // 중지는 열거만 멈춘다: 그때까지 찾은 항목은 모두, 같은 크기 조각으로 계속 도착하고 상태는 바로 "중지됨"이다.
        QTemporaryDir Dir; QVERIFY(Dir.isValid());
        for (int Index = 0; Index < 9000; ++Index) { QFile Out(Dir.filePath(QString("s%1.txt").arg(Index, 5, 10, QChar('0')))); QVERIFY(Out.open(QIODevice::WriteOnly)); }
        const auto Base = flat::NormalizedBase(Dir.path());
        flat::ListingOptions Options; Options.base_ = Base; Options.roots_ = {{storage::LocatorKind::Local, Base.toStdString()}};
        flat::ListingSession Session(nullptr, storage::MakeNativeReadProvider(storage::LocatorKind::Local), Options);
        std::size_t Largest = 0, Total = 0; int Batches = 0;
        Session.append_ = [&](auto Entries) { ++Batches; Largest = std::max(Largest, Entries.size()); Total += Entries.size(); QThread::usleep(qulonglong(Entries.size()) * 20); };
        Session.Start(10);
        QTRY_VERIFY_WITH_TIMEOUT(Batches > 0, 15000);
        Session.Stop();
        QVERIFY(!Session.Running()); QVERIFY(Session.CurrentStatus().cancelled_); QVERIFY(!Session.CurrentStatus().completed_);
        QTRY_VERIFY_WITH_TIMEOUT(Total > 0 && Total == std::size_t(Session.CurrentStatus().found_) && Session.CurrentStatus().published_ == Session.CurrentStatus().found_, 15000);
        // 작업 스레드의 마지막 묶음까지 받은 뒤에도 같아야 한다.
        QTest::qWait(500);
        QCOMPARE(Total, std::size_t(Session.CurrentStatus().found_));
        QVERIFY2(Largest <= 4096, QByteArray::number(qulonglong(Largest)));
    }
    void stopKeepsPartial()
    {
        flat::ListingOptions Options; Options.base_ = base_; Options.roots_ = {{storage::LocatorKind::Local, base_.toStdString()}};
        flat::ListingSession Session(nullptr, storage::MakeNativeReadProvider(storage::LocatorKind::Local), Options);
        int Appended = 0; Session.append_ = [&](auto Entries) { Appended += int(Entries.size()); };
        Session.Start(10); Session.Stop();
        QVERIFY(!Session.Running()); QVERIFY(Session.CurrentStatus().cancelled_);
        QTest::qWait(100);
        QVERIFY(Appended <= 3);
    }
};

QTEST_GUILESS_MAIN(FlatListingTests)
#include "tstFlatListing.moc"
