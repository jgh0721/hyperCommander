#include <QtTest>
#include <QProcess>
#include <QScopeGuard>
#include "UniqueLibs/batchRenameJournal.hpp"
#include "UniqueLibs/jobProgressText.hpp"
#include "UniqueLibs/renameMask.hpp"
#include "UniqueLibs/qtJobJournal.hpp"

using namespace hc::filetools;
using namespace hc::operations;
using namespace hc::storage;
namespace {
QList<RenameRow> Fixture(const QString& Folder, bool Swap = false) {
    QList<RenameRow> Rows;
    for (int I = 0; I < 3; ++I) {
        const auto Source = QDir(Folder).filePath(QString("original%1.txt").arg(I));
        QFile File(Source); if (!File.open(QIODevice::WriteOnly)) return {}; File.write(QByteArray::number(I)); File.close();
        Rows.append({Inspect(Source), QDir(Folder).filePath(Swap ? QString("original%1.txt").arg((I+1)%3) : QString("renamed%1.txt").arg(I)), {}});
    }
    return Rows;
}
QString IdOf(const PreparedJob& Job) { return QString::fromStdString(Job.request_.metadata_.options_).mid(QString("rename-record=").size()); }
JobResult Run(JobScheduler& Scheduler, PreparedJob Job) {
    auto Submitted = Scheduler.Submit(std::move(Job.request_), std::move(Job.task_));
    if (!Submitted.HasValue()) return {};
    if (Submitted.Value().completion_.wait_for(std::chrono::seconds(30)) != std::future_status::ready) return {};
    return Submitted.Value().completion_.get();
}
bool Contents(const QString& Path, int I) { QFile File(Path); return File.open(QIODevice::ReadOnly) && File.readAll() == QByteArray::number(I); }
class PacedTask final : public IJobTask {
public:
    explicit PacedTask(std::unique_ptr<IJobTask> Inner) : inner_(std::move(Inner)) {}
    JobStep Advance(JobStepContext Context) override { auto Step = inner_->Advance(std::move(Context)); if (Step.next_ == JobState::Running) Step.deferFor_ = std::chrono::milliseconds(30); return Step; }
    std::vector<Error> Finalize(JobState State) override { return inner_->Finalize(State); }
private:
    std::unique_ptr<IJobTask> inner_;
};
class LaneMarker final : public IJobTask {
public:
    explicit LaneMarker(std::atomic<bool>& Seen) : seen_(Seen) {}
    JobStep Advance(JobStepContext) override { seen_ = true; JobStep Step; Step.next_ = JobState::Completed; return Step; }
    std::vector<Error> Finalize(JobState) override { return {}; }
private:
    std::atomic<bool>& seen_;
};
}
class BatchRenameTests : public QObject {
    Q_OBJECT
private slots:
    void numberedDestinationRace()
    {
        QTemporaryDir Folder, Journal;
        auto Rows=Fixture(Folder.path());
        QCOMPARE(Rows.size(),3);
        Rows[0].target_=Folder.filePath("renamed (2).txt");
        auto Prepared=PrepareBatchRename(Journal.path(),Rows);
        QVERIFY(Prepared.HasValue());
        QFile External(Rows[0].target_);
        QVERIFY(External.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        External.write("other");
        External.close();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        QVERIFY(Run(Scheduler,std::move(Prepared.Value())).snapshot_.state_!=JobState::Completed);
        QVERIFY(External.open(QIODevice::ReadOnly));
        QCOMPARE(External.readAll(),QByteArray("other"));
        QVERIFY(Contents(Rows[0].source_.path_,0));
    }
    void inverseTagMasks()
    {
        const auto Values=ParseTagMask("[=tag.track] - [=tag.title]","03 - 제목 - 후반");
        QVERIFY(Values);
        QCOMPARE(Values->value("tag.track"),QString("03"));
        QCOMPARE(Values->value("tag.title"),QString("제목 - 후반"));
        QVERIFY(!ParseTagMask("[=tag.title][=tag.year]","x2024"));
        QVERIFY(!ParseTagMask("[=tag.track] - [=tag.title]","03 - "));
        QVERIFY(!ParseTagMask("[=tag.title] - [=tag.title]","x - y"));
        const auto Tracks=NumberTracks({"1","2","1","1","2"},4);
        QCOMPARE(Tracks[0],qMakePair(4,6));
        QCOMPARE(Tracks[4],qMakePair(5,5));
        QCOMPARE(Tracks[3],qMakePair(6,6));
        QVERIFY(NumberTracks({"1"},0).isEmpty());
    }
    // ---- Mask engine (renameMask.cpp) -------------------------------------------------------
    void tagMasks() {
        using namespace hc::columns;
        RenamePlanInput Input;
        Entry First; First.path_ = "C:/sample/one.jpg"; First.identity_ = "1"; First.cameraModel_ = "legacy";
        Entry Second = First; Second.path_ = "C:/sample/two.jpg"; Second.identity_ = "2";
        Input.sources_ = {First,Second};
        Rules R;
        R.name_ = "[=tag.photo.camera]";
        const auto Disabled = PlanRename(Input,R).first();
        QCOMPARE(Disabled.status_,RenameStatus::Error);
        QVERIFY(Disabled.error_.contains("실험실"));
        Input.column_ = [](const QString&,const Entry&) { return CellValue::Missing(ValueState::Error,"tag-read-timeout"); };
        QVERIFY(PlanRename(Input,R).first().error_.contains("제한 시간"));
        for (const auto State : {ValueState::Pending,ValueState::Error,ValueState::Denied,ValueState::Empty}) {
            Input.column_ = [State](const QString&,const Entry&) { return CellValue::Missing(State); };
            QCOMPARE(PlanRename(Input,R).first().status_,RenameStatus::Error);
        }
        Input.column_ = [](const QString&,const Entry&) { return CellValue::Ready(QString("CON")); };
        QCOMPARE(PlanRename(Input,R).first().status_,RenameStatus::Error);
        Input.column_ = [](const QString&,const Entry&) { return CellValue::Ready(QString("same")); };
        const auto Duplicates = PlanRename(Input,R);
        QCOMPARE(Duplicates[0].status_,RenameStatus::Error);
        QCOMPARE(Duplicates[1].status_,RenameStatus::Error);
        R.name_ = "[=exif.model]-[=tag.raw.exif.Photo.ISOSpeedRatings]-[=tag.photo.taken|yyyyMMdd]";
        Input.column_ = [](const QString& Id,const Entry& E) {
            if (Id=="tag.photo.taken") return CellValue::Ready(QDateTime(QDate(2024,1,2),QTime(3,4,5)));
            return CellValue::Ready(QString::fromLatin1(E.identity_));
        };
        std::swap(Input.sources_[0],Input.sources_[1]);
        QCOMPARE(QFileInfo(PlanRename(Input,R).first().target_).fileName(),"legacy-2-20240102.jpg");
        R.name_ = "[=tag.title]";
        Input.sources_.removeLast();
        Input.column_ = [](const QString&,const Entry&) { return CellValue::Ready(QString("a/b\\c:d")); };
        const auto Safe = PlanRename(Input,R).first();
        QCOMPARE(Safe.status_,RenameStatus::Ok);
        QVERIFY(!Safe.warnings_.isEmpty());
        QCOMPARE(QFileInfo(Safe.target_).path(),"C:/sample");
    }

    void maskDiagnostics() {
        const auto Errors = [](const QString& Mask) { return CompileMask(Mask).HasError(); };
        const auto FirstFix = [](const QString& Mask) {
            const auto Program = CompileMask(Mask); // Diagnostics() refers into the program
            for (const auto& D : Program.Diagnostics()) if (!D.fixes_.isEmpty()) return D.fixes_.first().text_;
            return QString();
        };
        for (const auto* Good : {"[N]_[C]", "[[x]]", "[N5-12]", "[N14-]", "[N-6-]", "[N5,8]", "[N-6--3]", "[N:5:8]", "[C10+5:3]", "[C:a]", "[C+1/5]",
                 "[C1+1%5:2]", "[C:3@date]", "[C:+5]", "[C:5]", "[Y][y][M][D][h][m][s][t]", "[date:yyyyMMdd]", "[U][N][L][E][F][n]",
                 "[=file.size|#8]", "[=file.modified|yyyy-MM-dd]", "[=exif.model]", "[ToUpper([E])]", "[Left([N], 8)]", "[IfEmpty([=exif.lens], \"x\")]",
                 "[Mid([N], -2)]", "[Replace([N], \"_\", \" \")]", "[Pad([C], 5, \"0\")]"})
            QVERIFY2(!Errors(QString::fromUtf8(Good)), Good);
        for (const auto* Bad : {"[N", "N]", "[]", "[foo]", "[n0]", "[N0-2]", "[C:99]", "[C:999999999999999]", "[ToUpper([E])", "[ToUpperr([E])]",
                 "[Left([N], \"a\")]", "[Left([N])]", "[date:yyyy/MM]", "[=file.nope]", "[=file.name|#8]", "a:b", "[ToUpper([U])]", "[RegexReplace([N], \"(\", \"\")]"})
            QVERIFY2(Errors(QString::fromUtf8(Bad)), Bad);
        QCOMPARE(FirstFix("[foo]"), QString("[[foo]]"));
        QCOMPARE(FirstFix("[ToUpperr([E])]"), QString("ToUpper"));
        QCOMPARE(FirstFix("[date:yyyy/MM]"), QString("[date:yyyy-MM]"));
        QCOMPARE(FirstFix("[n]"), QString("[N]"));
        QCOMPARE(FirstFix("[c]"), QString("[C]"));
        QCOMPARE(FirstFix("[C:5]"), QString("[C:+5]"));
        QCOMPARE(FirstFix("[N-6-3]"), QString("[N-6--3]"));
        QCOMPARE(FirstFix("ToUpper([E])"), QString("[ToUpper([E])]"));
        QVERIFY(!CompileMask("ToUpper([E])").HasError());   // a hint only: the text goes in literally
        QVERIFY(CompileMask("[U]", {false, true}).HasError()); // find: no case switches
        QVERIFY(!CompileMask("[ToUpper($1)]", {true, false}).HasError());
        QVERIFY(CompileMask("[ToUpper($1)]").HasError());
        const auto Program = CompileMask("[C:2@date]_[=exif.model]");
        QCOMPARE(Program.CounterKeys(), QStringList{"date"}); QVERIFY(Program.UsesExif());
    }
    void maskEvaluation() {
        Entry E; E.path_ = QString::fromUtf8("C:/sample/가😀나다.TXT"); E.identity_ = "stable";
        E.modified_ = QDateTime(QDate(2025, 12, 31), QTime(23, 59, 59)); E.cameraModel_ = "Cam/One:2";
        const auto Leaf = [&](const QString& Mask, Rules R = {}) { R.name_ = Mask; return QFileInfo(Plan({E}, R)[0].target_).fileName(); };
        QCOMPARE(Leaf("[N2-3]"), QString::fromUtf8("😀나.TXT"));
        QCOMPARE(Leaf("[N-2-]"), QString::fromUtf8("나다.TXT"));
        QCOMPARE(Leaf("[N2,2]"), QString::fromUtf8("😀나.TXT"));
        QCOMPARE(Leaf("[N-3--2]"), QString::fromUtf8("😀나.TXT"));
        QCOMPARE(Leaf("[N:-2:2]"), QString::fromUtf8("나다.TXT"));
        QCOMPARE(Leaf("[[[N1]]]"), QString::fromUtf8("[가].TXT"));
        QCOMPARE(Leaf("[U]ab[L]CD[n]Ef"), QString("ABcdEf.TXT"));
        QCOMPARE(Leaf("[N1]_[ToLower([E])]"), QString::fromUtf8("가_txt.TXT"));
        QCOMPARE(Leaf("[Mid(\"abcdef\", -2)][Left(\"abcdef\", 2)][Right(\"abcdef\", 1)][Mid(\"abcdef\", 2, 3)]"), QString("efabfbcd.TXT"));
        QCOMPARE(Leaf("[Replace(\"a_b\", \"_\", \" \")]x[Pad(\"7\", 3)][Title(\"hello wORLD\")]"), QString("a bx007Hello World.TXT"));
        QCOMPARE(Leaf("[Trim(\"__a__\", \"_\")][Capitalize(\"abc\")][RegexReplace(\"a1b22\", \"\\d+\", \"#\")]"), QString("aAbca#b#.TXT"));
        QCOMPARE(Leaf("[date:yyyyMMdd]_[Y][M][D]_[t]"), QString("20251231_20251231_235959.TXT"));
        QCOMPARE(Leaf("[=file.modified|yyyy]_[=file.extension]"), QString("2025_TXT.TXT"));
        auto Row = Plan({E}, [] { Rules R; R.name_ = "[=exif.model]"; return R; }())[0];
        QCOMPARE(QFileInfo(Row.target_).fileName(), QString("Cam-One-2.TXT")); QVERIFY(!Row.warnings_.isEmpty());
        Row = Plan({E}, [] { Rules R; R.name_ = "[IfEmpty([=exif.lens], \"lens\")]"; return R; }())[0];
        QCOMPARE(QFileInfo(Row.target_).fileName(), QString("lens.TXT")); QVERIFY(Row.warnings_.isEmpty());
        Row = Plan({E}, [] { Rules R; R.name_ = "[N]_[N9]"; return R; }())[0];
        QCOMPARE(QFileInfo(Row.target_).fileName(), QString::fromUtf8("가😀나다_.TXT")); QVERIFY(!Row.warnings_.isEmpty()); QVERIFY(Row.error_.isEmpty());
        Row = Plan({E}, [] { Rules R; R.name_ = "[N9]"; return R; }())[0];
        QCOMPARE(Row.status_, RenameStatus::Error);
        Row = Plan({E}, [] { Rules R; R.name_ = "[foo]"; return R; }())[0];
        QCOMPARE(Row.status_, RenameStatus::MaskError);
        Row = Plan({E}, Rules{})[0]; QCOMPARE(Row.status_, RenameStatus::Unchanged);
        // Capture date: fallback to modified with a warning, or an error when the fallback is off.
        Rules R; R.name_ = "[date]"; R.dateSource_ = 1; R.dateFormat_ = "yyyyMMdd";
        Row = Plan({E}, R)[0]; QVERIFY(Row.error_.isEmpty()); QVERIFY(!Row.warnings_.isEmpty()); QCOMPARE(QFileInfo(Row.target_).completeBaseName(), QString("20251231"));
        R.dateFallback_ = false; QVERIFY(!Plan({E}, R)[0].error_.isEmpty());
        // Find/replace with tokens, regex groups as function arguments.
        R = Rules{}; R.name_ = "[N]"; R.find_ = QString::fromUtf8("나"); R.replace_ = "[E]";
        QCOMPARE(QFileInfo(Plan({E}, R)[0].target_).fileName(), QString::fromUtf8("가😀TXT다.TXT"));
        E.path_ = "C:/sample/track7.mp3";
        R = Rules{}; R.regex_ = true; R.find_ = "(\\d+)"; R.replace_ = "[Pad($1, 3)]";
        QCOMPARE(QFileInfo(Plan({E}, R)[0].target_).fileName(), QString("track007.mp3"));
        R.replace_ = "\\1-$1-$$"; QCOMPARE(QFileInfo(Plan({E}, R)[0].target_).fileName(), QString("track7-7-$.mp3"));
        R = Rules{}; R.find_ = "k"; R.replace_ = "K"; R.caseSensitive_ = true; R.firstOnly_ = true; E.path_ = "C:/sample/kick.mp3";
        QCOMPARE(QFileInfo(Plan({E}, R)[0].target_).fileName(), QString("Kick.mp3"));
    }
    void maskCountersAndOrder() {
        const auto Make = [](const QStringList& Names) {
            QList<Entry> List; int Minute = 0;
            for (const auto& Name : Names) { Entry E; E.path_ = "C:/sample/" + Name; E.identity_ = "id"; E.size_ = quint64(100 - Minute); E.modified_ = QDateTime(QDate(2026, 1, 1 + Minute / 2), QTime(0, Minute)); ++Minute; List.append(E); }
            return List;
        };
        const auto Leaves = [](const QList<RenameRow>& Rows) { QStringList Out; for (const auto& Row : Rows) Out.append(QFileInfo(Row.target_).fileName()); return Out; };
        RenamePlanInput In; In.sources_ = Make({"c.txt", "a.txt", "b.txt"});
        Rules R; R.name_ = "[C]-[C10+5:3]-[C:a]";
        QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"001-010-1.txt", "002-015-2.txt", "003-020-3.txt"}));
        R.name_ = "[C+1/2:1][C1+1%2:1]"; QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"11.txt", "12.txt", "21.txt"}));
        R.name_ = "[N]_[C:+4]"; QCOMPARE(Leaves(PlanRename(In, R)).first(), QString("c_005.txt"));
        R.name_ = "[N]_[C:2@date]"; R.dateFormat_ = "dd";
        QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"c_01.txt", "a_02.txt", "b_01.txt"}));
        // Orders: rows come back in counter order.
        R = Rules{}; R.name_ = "[N][C:1]"; R.counterOrder_ = int(CounterOrder::Name);
        QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"a1.txt", "b2.txt", "c3.txt"}));
        R.counterOrder_ = int(CounterOrder::Size); QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"b1.txt", "a2.txt", "c3.txt"}));
        R.counterOrder_ = int(CounterOrder::Display); In.displayOrder_ = {2, 0, 1};
        QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"b1.txt", "c2.txt", "a3.txt"}));
        In.displayOrder_ = {2, 2, 1}; QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"c1.txt", "a2.txt", "b3.txt"})); // invalid → selection
        R.counterOrder_ = int(CounterOrder::Selection);
        // Excluded rows take no number and keep their name.
        In.excluded_ = {1}; auto Rows = PlanRename(In, R);
        QCOMPARE(Leaves(Rows), (QStringList{"c1.txt", "a.txt", "b2.txt"})); QCOMPARE(Rows[1].status_, RenameStatus::Excluded);
        In.excluded_.clear();
        // Pairs share a number; off, every file counts.
        In.sources_ = Make({"a.jpg", "a.raw", "b.jpg"}); R.name_ = "x[C:1]";
        QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"x1.jpg", "x1.raw", "x2.jpg"}));
        R.pairs_ = false; QCOMPARE(Leaves(PlanRename(In, R)), (QStringList{"x1.jpg", "x2.raw", "x3.jpg"}));
        // 12 rows → automatic width 2.
        QStringList Twelve; for (int I = 0; I < 12; ++I) Twelve.append(QString("f%1.txt").arg(I));
        In.sources_ = Make(Twelve); R = Rules{}; R.name_ = "[C]"; R.digits_ = 0; QCOMPARE(Leaves(PlanRename(In, R)).last(), QString("12.txt"));
        QCOMPARE(Leaves(PlanRename(In, R)).first(), QString("01.txt"));
        // Manual rows and affixes.
        In.sources_ = Make({"a.txt", "b.txt"}); R = Rules{}; In.manual_ = {{1, "hand.md"}}; In.affix_ = {{0, {"pre-", "-post"}}};
        Rows = PlanRename(In, R); QCOMPARE(Leaves(Rows), (QStringList{"pre-a-post.txt", "hand.md"})); QVERIFY(Rows[0].affixed_ && Rows[1].manual_);
    }
    void maskConflictPolicies() {
        const auto Make = [](const QStringList& Names) { QList<Entry> List; for (const auto& Name : Names) { Entry E; E.path_ = "C:/sample/" + Name; E.identity_ = "id"; List.append(E); } return List; };
        const auto Leaves = [](const QList<RenameRow>& Rows) { QStringList Out; for (const auto& Row : Rows) Out.append(QFileInfo(Row.target_).fileName()); return Out; };
        RenamePlanInput In; In.sources_ = Make({"a.txt", "b.txt"}); In.existing_ = {"a.txt", "b.txt", "x (2).txt", "keep.txt"};
        Rules R; R.name_ = "x";
        auto Rows = PlanRename(In, R);
        QCOMPARE(Rows[0].error_, QString("충돌 · 중복 대상 이름")); QCOMPARE(Rows[1].error_, QString("충돌 · 중복 대상 이름"));
        R.conflict_ = int(RenameConflict::Number); Rows = PlanRename(In, R);
        QCOMPARE(Leaves(Rows), (QStringList{"x.txt", "x (3).txt"})); QVERIFY(Rows[1].numbered_ && Rows[1].error_.isEmpty());
        R.conflict_ = int(RenameConflict::Skip); Rows = PlanRename(In, R);
        QCOMPARE(Rows[0].status_, RenameStatus::Skipped); QCOMPARE(Leaves(Rows), (QStringList{"a.txt", "b.txt"}));
        R.conflict_ = int(RenameConflict::Block); R.name_ = "keep"; In.sources_ = Make({"a.txt"});
        QCOMPARE(PlanRename(In, R)[0].error_, QString("충돌 · 이미 있음"));
        // Skip cascades: b cannot move, so a cannot take b's name.
        In.sources_ = Make({"a.txt", "b.txt"}); In.manual_ = {{0, "b.txt"}, {1, "keep.txt"}}; R.name_ = "[N]";
        Rows = PlanRename(In, R); QCOMPARE(Rows[0].status_, RenameStatus::Ok); QCOMPARE(Rows[1].error_, QString("충돌 · 이미 있음"));
        R.conflict_ = int(RenameConflict::Skip); Rows = PlanRename(In, R);
        QCOMPARE(Rows[0].status_, RenameStatus::Skipped); QCOMPARE(Rows[1].status_, RenameStatus::Skipped);
        // Swapping names is not a conflict.
        In.manual_ = {{0, "b.txt"}, {1, "a.txt"}}; R.conflict_ = int(RenameConflict::Block); Rows = PlanRename(In, R);
        QCOMPARE(Rows[0].status_, RenameStatus::Ok); QCOMPARE(Rows[1].status_, RenameStatus::Ok);
    }
    void maskExampleAndMigration() {
        RenameRow Row; Row.nameParts_ = {{"IMG_1234", MaskGroup::Name}}; Row.extParts_ = {{"jpg", MaskGroup::Name}};
        Rules R;
        auto X = DeriveExampleRule(R, Row, "IMG_1234_final.jpg", false); QVERIFY(X.ok_ && X.mask_); QCOMPARE(X.name_, QString("[N]_final"));
        X = DeriveExampleRule(R, Row, "trip_IMG_1234.jpg", false); QCOMPARE(X.name_, QString("trip_[N]"));
        X = DeriveExampleRule(R, Row, "IMG-1234.jpg", false); QCOMPARE(X.name_, QString("[N1-3]-[N5-]"));
        X = DeriveExampleRule(R, Row, "IMG-1234.jpg", true); QCOMPARE(X.name_, QString("[N1--6]-[N-4-]"));
        X = DeriveExampleRule(R, Row, "IMG_1234[1].jpg", false); QCOMPARE(X.name_, QString("[N][[1]]"));
        QVERIFY(!DeriveExampleRule(R, Row, "IMG_1234.png", false).ok_);
        QVERIFY(!DeriveExampleRule(R, Row, "IMG_1234.jpg", false).ok_);
        R.name_ = "[N]_[C]"; Row.nameParts_ = {{"IMG_001", MaskGroup::Name}};
        X = DeriveExampleRule(R, Row, "IMG_001x.jpg", false); QVERIFY(X.ok_ && !X.mask_); QCOMPARE(X.find_, QString("$")); QCOMPARE(X.replace_, QString("x"));
        X = DeriveExampleRule(R, Row, "IMG-001.jpg", false); QCOMPARE(X.find_, QString("^(.{3}).{1}")); QCOMPARE(X.replace_, QString("$1-"));
        // The derived regex reproduces the edit through the engine.
        Entry E; E.path_ = "C:/sample/IMG.jpg"; E.identity_ = "id"; Rules Apply = R; Apply.regex_ = true; Apply.find_ = X.find_; Apply.replace_ = X.replace_; Apply.name_ = "IMG_001";
        QCOMPARE(QFileInfo(Plan({E}, Apply)[0].target_).fileName(), QString("IMG-001.jpg"));
        R.find_ = "a"; QVERIFY(!DeriveExampleRule(R, Row, "IMG-001.jpg", false).ok_);
        auto P = MigrateRenamePreset({{"name", "[N]_[C:5]"}, {"find", "[a]"}, {"replace", "[b]$1"}, {"regex", false}});
        QCOMPARE(P["name"].toString(), QString("[N]_[C:+5]")); QCOMPARE(P["find"].toString(), QString("[[a]]")); QCOMPARE(P["replace"].toString(), QString("[[b]]$1"));
        QCOMPARE(P["grammar"].toInt(), 2); QCOMPARE(MigrateRenamePreset(P), P);
        P = MigrateRenamePreset({{"find", "(\\d)"}, {"replace", "\\1$x"}, {"regex", true}});
        QCOMPARE(P["find"].toString(), QString("(\\d)")); QCOMPARE(P["replace"].toString(), QString("\\1$$x"));
    }
    void planBenchmark() {
        // The dialog replans on every edit, so one plan of 100,000 rows is the latency of one keystroke.
        QList<Entry> Sources; Sources.reserve(100000);
        const QDateTime Base(QDate(2026, 1, 1), QTime(8, 0));
        for (int I = 0; I < 100000; ++I) {
            Entry E; E.path_ = QStringLiteral("C:/bench/IMG_%1.jpg").arg(I, 6, 10, QChar('0')); E.identity_ = "id"; E.size_ = quint64(I); E.modified_ = Base.addSecs(qint64(I) * 37);
            Sources.append(E);
        }
        bool Within = true;
        const auto Measure = [&](const char* Name, const Rules& Rule, int Count) -> QList<RenameRow> {
            RenamePlanInput Input; Input.sources_ = Sources.mid(0, Count);
            QElapsedTimer Timer; Timer.start(); const auto Rows = PlanRename(Input, Rule); const auto Elapsed = Timer.elapsed();
            qInfo("plan %-22s %6d rows %6lld ms", Name, Count, Elapsed);
            if (Rows.size() != Count || Elapsed >= 20000) { qWarning("plan %s: %d rows in %lld ms", Name, int(Rows.size()), Elapsed); Within = false; }
            return Rows;
        };
        Rules R; R.name_ = "[N]_[C]"; Measure("counter", R, 100000);
        R = Rules{}; R.name_ = "[N2-5]_[date]_[C:3@date]"; R.dateFormat_ = "yyyyMMdd"; Measure("range+date+key", R, 100000);
        R = Rules{}; R.name_ = "[ToUpper([N])]"; R.find_ = "IMG_"; R.replace_ = "[Y]-"; Measure("function+find", R, 100000);
        R = Rules{}; R.regex_ = true; R.find_ = "(\\d+)$"; R.replace_ = "[Pad($1, 8)]"; Measure("regex+groups", R, 100000);
        R = Rules{}; R.name_ = "[N]_[C]"; R.counterOrder_ = int(CounterOrder::Name); Measure("name order", R, 100000);
        R = Rules{}; R.name_ = "x"; R.conflict_ = int(RenameConflict::Number);
        const int NumberedRows = 100000; const auto Numbered = Measure("numbered conflicts", R, NumberedRows);
        QVERIFY(Within); QCOMPARE(QFileInfo(Numbered.last().target_).fileName(), QString("x (%1).jpg").arg(NumberedRows));
    }
    void exifCameraStrings() {
        // Minimal little-endian TIFF: IFD0 {Model, ExifIFD}, Exif IFD {LensModel}.
        QByteArray T("II*\0\x08\0\0\0", 8);
        const auto U16 = [&](quint16 V) { T.append(char(V & 0xff)); T.append(char(V >> 8)); };
        const auto U32 = [&](quint32 V) { U16(quint16(V & 0xffff)); U16(quint16(V >> 16)); };
        U16(2); U16(0x0110); U16(2); U32(6); U32(38); U16(0x8769); U16(4); U32(1); U32(44); U32(0);
        T.append("Cam 1\0", 6);
        U16(1); U16(0xa434); U16(2); U32(4); U32(0); U32(0);
        T.replace(T.size() - 8, 4, QByteArray("L35\0", 4));
        const auto Text = ExifStrings(T); QCOMPARE(Text.model_, QString("Cam 1")); QCOMPARE(Text.lens_, QString("L35"));
        QVERIFY(ExifStrings(QByteArray("II*\0\xff\xff\0\0", 8)).model_.isEmpty());
        QVERIFY(ExifStrings(QByteArray(3, 'x')).lens_.isEmpty());
    }
    void preservesVisibilityThroughRenameAndUndo() {
        const auto Remote = qEnvironmentVariable("HC_MUTATION_ROOT");
        QVERIFY(Remote.isEmpty() || Remote.compare("\\\\DEVTESTER-QTS\\Public", Qt::CaseInsensitive) == 0
            || Remote.compare("\\\\DEVTESTER-QTB4\\Pubs", Qt::CaseInsensitive) == 0);
        QTemporaryDir Data(Remote.isEmpty() ? QDir::temp().filePath("hc-rename-test-XXXXXX")
            : QDir(Remote).filePath("hc-rename-test-XXXXXX")), Journal;
        QVERIFY(Data.isValid() && Journal.isValid());
        const auto Rows = Fixture(Data.path(), true);
        QCOMPARE(Rows.size(), 3);
        QVERIFY(SetFileAttributesW(NativePath(Rows[0].source_.path_).toStdWString().c_str(),
            FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN));
        const auto Attribute = [](const QString& Path) {
            return GetFileAttributesW(NativePath(Path).toStdWString().c_str());
        };
        auto Prepared = PrepareBatchRename(Journal.path(), Rows);
        QVERIFY(Prepared.HasValue());
        const auto Id = IdOf(Prepared.Value());
        const auto Record = ReadRenameRecord(Journal.path(), Id);
        QVERIFY(Record.HasValue());
        for (const auto& Temp : Record.Value().temporary_) QVERIFY(!QFileInfo(Temp).fileName().startsWith('.'));
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        const auto Renamed = Run(Scheduler, std::move(Prepared.Value()));
        QVERIFY2(Renamed.snapshot_.state_ == JobState::Completed, Renamed.snapshot_.error_ ? Renamed.snapshot_.error_->code_.c_str() : "Rename failed");
        for (int I = 0; I < Rows.size(); ++I) {
            QVERIFY(Contents(Rows[I].target_, I));
            const auto Attributes = Attribute(Rows[I].target_);
            QVERIFY(Attributes != INVALID_FILE_ATTRIBUTES);
            QCOMPARE(bool(Attributes & FILE_ATTRIBUTE_HIDDEN), I == 0);
        }
        auto Undo = PrepareRenameUndo(Journal.path(), Id);
        QVERIFY(Undo.HasValue());
        QCOMPARE(Run(Scheduler, std::move(Undo.Value())).snapshot_.state_, JobState::Completed);
        for (int I = 0; I < Rows.size(); ++I) {
            const auto Attributes = Attribute(Rows[I].source_.path_);
            QVERIFY(Contents(Rows[I].source_.path_, I) && Attributes != INVALID_FILE_ATTRIBUTES);
            QCOMPARE(bool(Attributes & FILE_ATTRIBUTE_HIDDEN), I == 0);
        }
        QVERIFY(Data.remove());
    }
    void redirectedRenameCycle() {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE to opt in to an owned RDP rename fixture.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Data(QString("//tsclient/%1/hc-rdp-rename-XXXXXX").arg(Share)), Journal;
        QVERIFY(Data.isValid() && Journal.isValid());
        const auto Rows = Fixture(QDir::toNativeSeparators(Data.path()), true); QCOMPARE(Rows.size(), 3);
        auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        const auto Result = Run(Scheduler, std::move(Prepared.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "RDP batch rename failed");
        for (int I = 0; I < Rows.size(); ++I) QVERIFY(Contents(Rows[I].target_, I));
        QVERIFY(Data.remove());
    }
    void sharingViolationWaitsBeforeAnyRename() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); QCOMPARE(Rows.size(),3);
        const auto Path = NativePath(Rows[1].source_.path_);
        HANDLE Held = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        QVERIFY(Held!=INVALID_HANDLE_VALUE);
        const auto Close = qScopeGuard([&]{if(Held!=INVALID_HANDLE_VALUE)CloseHandle(Held);});
        auto Prepared=PrepareBatchRename(Journal.path(),Rows);QVERIFY(Prepared.HasValue());auto Job=std::move(Prepared.Value());
        const auto RecordId=IdOf(Job);JobStepContext Context;Context.jobId_="owned-rename-lock";Context.operation_.providerInteractions_=true;
        auto Cleanup=qScopeGuard([&]{Job.task_->Finalize(JobState::Cancelled);});
        JobStep Step;
        for(int I=0;I<200;++I){Step=Job.task_->Advance(Context);Context.committing_=Step.next_==JobState::Committing;if(Step.next_==JobState::WaitingForUser||IsTerminal(Step.next_))break;}
        QCOMPARE(Step.next_,JobState::WaitingForUser);QVERIFY(Step.interaction_);QVERIFY(Step.interaction_->reason_.starts_with("file-in-use:"));
        for(const auto& Row:Rows){QVERIFY(QFile::exists(Row.source_.path_));QVERIFY(!QFile::exists(Row.target_));}
        CloseHandle(Held);Held=INVALID_HANDLE_VALUE;Context.answer_=InteractionAnswer{"",InteractionChoice::Retry,{}};
        for(int I=0;I<300;++I){Step=Job.task_->Advance(Context);Context.answer_.reset();Context.committing_=Step.next_==JobState::Committing;if(IsTerminal(Step.next_))break;}
        QCOMPARE(Step.next_,JobState::Completed);Job.task_->Finalize(JobState::Completed);Cleanup.dismiss();
        for(int I=0;I<Rows.size();++I)QVERIFY(Contents(Rows[I].target_,I));
        const auto Record=ReadRenameRecord(Journal.path(),RecordId);QVERIFY(Record.HasValue());QCOMPARE(Record.Value().state_,RenameState::Completed);
    }
    void queueLaneAndDurableUndo() {
        QTemporaryDir Data, Journal, General; QVERIFY(Data.isValid()); const auto Rows = Fixture(Data.path(), true); QCOMPARE(Rows.size(), 3);
        auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Id = IdOf(Prepared.Value());
        const auto& Paths = Prepared.Value().request_.resourceLanes_;
        auto Plan = ReadRenameRecord(Journal.path(), Id); QVERIFY(Plan.HasValue());
        QCOMPARE(Paths.size(), std::size_t(Rows.size() * 3));
        const auto Reserved = [&](const QString& Path) {
            return std::ranges::find(Paths, FileOperationLane({LocatorKind::Local, Path.toStdString()})) != Paths.end();
        };
        for (const auto& Row : Rows) QVERIFY(Reserved(Row.source_.path_) && Reserved(Row.target_));
        for (const auto& Temporary : Plan.Value().temporary_) QVERIFY(Reserved(Temporary));
        Prepared.Value().request_.deferred_ = true;
        {
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 1024, MakeFileJobJournal(General.path()));
            auto Started = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue());
            QCOMPARE(Started.Value().completion_.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
            QVERIFY(Contents(Rows[0].source_.path_, 0)); QVERIFY(Scheduler.Control({Started.Value().id_}, JobControl::Start).HasValue());
            QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
            const auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Completed); QCOMPARE(Result.snapshot_.completedItems_, std::uint64_t(3));
        }
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].target_, I));
        auto Saved = ReadRenameRecord(Journal.path(), Id); QVERIFY(Saved.HasValue()); QCOMPARE(Saved.Value().state_, RenameState::Completed);
        auto History = ReadRenameHistory(Journal.path()); QVERIFY(History.HasValue()); QCOMPARE(History.Value().size(), 1); QCOMPARE(History.Value().first().count_, 3);
        JobScheduler Restart(std::make_shared<hc::commands::EventHub>());
        auto Undo = PrepareRenameUndo(Journal.path(), Id); QVERIFY(Undo.HasValue()); const auto UndoId = IdOf(Undo.Value());
        QCOMPARE(Run(Restart, std::move(Undo.Value())).snapshot_.state_, JobState::Completed);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].source_.path_, I));
        QVERIFY(!PrepareRenameUndo(Journal.path(), Id).HasValue());
        auto Redo = PrepareRenameUndo(Journal.path(), UndoId); QVERIFY(Redo.HasValue());
        QCOMPARE(Run(Restart, std::move(Redo.Value())).snapshot_.state_, JobState::Completed);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].target_, I));
    }
    void cancelDuringMutationRestores() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue());
        const auto Id = IdOf(Prepared.Value()); auto Record = ReadRenameRecord(Journal.path(), Id); QVERIFY(Record.HasValue());
        auto Task = std::move(Prepared.Value().task_); JobStepContext Context; Context.jobId_ = "hc-job-fixture"; std::uint64_t Work = 0;
        for (int I = 0; I < 30; ++I) {
            const auto Step = Task->Advance(Context); Context.committing_ = Step.next_ == JobState::Committing;
            if (Step.progress_ && Step.progress_->workTotal_) {
                QCOMPARE(*Step.progress_->workTotal_, std::uint64_t(3)); QVERIFY(*Step.progress_->workDone_ >= Work); Work = *Step.progress_->workDone_;
            }
            QVERIFY(!QFileInfo::exists(Record.Value().temporary_[0]));
            if (QFileInfo::exists(Rows[0].target_)) break;
        }
        std::vector<JobProgress> Back; Task->finalizeProgress_ = [&](const JobProgress& Progress) { Back.push_back(Progress); };
        QVERIFY(QFileInfo::exists(Rows[0].target_)); QVERIFY(Task->Finalize(JobState::Cancelled).empty()); Task.reset();
        QVERIFY(Back.size() >= 2);
        for (std::size_t I = 0; I < Back.size(); ++I) {
            QCOMPARE(Back[I].phase_, JobPhase::RestoringNames); QCOMPARE(*Back[I].phaseItemsDone_, std::uint64_t(I)); QCOMPARE(*Back[I].phaseItemsTotal_, std::uint64_t(Back.size() - 1));
        }
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].source_.path_, I));
        QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, RenameState::Restored);
        QVERIFY(QDir(Data.path()).entryList({"hc-rename-*", ".hc-rename-*"}, QDir::Files | QDir::Hidden).isEmpty());
    }
    void progressLines() {
        using namespace hc::jobs;
        const auto Line = [](JobKind Kind, JobState State, const std::function<void(JobSnapshot&)>& Change, const QString& Action = {}) {
            JobSnapshot Snapshot; Snapshot.metadata_.kind_ = Kind; Snapshot.state_ = State; Change(Snapshot); return DescribeJobProgress(Snapshot, Action);
        };
        const auto Names = [](JobSnapshot& Snapshot) {
            auto& Progress = Snapshot.progress_; Progress.phase_ = JobPhase::ApplyingNames; Progress.plannedItems_ = 188; Progress.itemsDone_ = 118;
            Progress.workDone_ = 118; Progress.workTotal_ = 188; Progress.currentItem_ = "이야기 118화";
        };
        auto Shown = Line(JobKind::BatchRename, JobState::Running, Names);
        QCOMPARE(Shown.Text(), QStringLiteral("이름 변경 중 · 118 / 188개 · 이야기 118화")); QCOMPARE(Shown.PercentText(), QStringLiteral("62%")); QVERIFY(Shown.cancellable_);
        Shown = Line(JobKind::BatchRename, JobState::Paused, Names);
        QCOMPARE(Shown.Text(), QStringLiteral("일시 정지 · 118 / 188개")); QCOMPARE(Shown.state_, JobProgressLine::State::Paused); QVERIFY(Shown.cancellable_);
        Shown = Line(JobKind::BatchRename, JobState::Committing, [&](JobSnapshot& Snapshot) {
            Names(Snapshot); Snapshot.cancelRequested_ = true; auto& Progress = Snapshot.progress_;
            Progress.phase_ = JobPhase::RestoringNames; Progress.itemsDone_ = 0; Progress.phaseItemsDone_ = 41; Progress.phaseItemsTotal_ = 118; });
        QCOMPARE(Shown.Text(), QStringLiteral("중지하는 중 · 원래 이름으로 되돌리는 중 · 41 / 118개")); QCOMPARE(Shown.PercentText(), QStringLiteral("34%")); QVERIFY(!Shown.cancellable_);
        const auto Archive = [](JobSnapshot& Snapshot) {
            Snapshot.metadata_.source_ = "//nas/comic/작품 모음.zip > 폴더"; auto& Progress = Snapshot.progress_; Progress.phase_ = JobPhase::RewritingArchive;
            Progress.bytesDone_ = 1697 * 1024 * 1024ull; Progress.bytesTotal_ = 3482 * 1024 * 1024ull; Progress.workDone_ = 48; Progress.workTotal_ = 100;
        };
        Shown = Line(JobKind::ArchiveRename, JobState::Running, Archive);
        QCOMPARE(Shown.Text(), QStringLiteral("압축 재작성 중 · 1.66 / 3.40 GiB")); QCOMPARE(Shown.PercentText(), QStringLiteral("48%"));
        QCOMPARE(Line(JobKind::ArchiveRename, JobState::Running, Archive, QStringLiteral("이름 변경 중")).Text(), QStringLiteral("이름 변경 중 · 압축 재작성 1.66 / 3.40 GiB"));
        Shown = Line(JobKind::ArchiveRename, JobState::Running, [&](JobSnapshot& Snapshot) { Archive(Snapshot); Snapshot.progress_ = {}; Snapshot.progress_.phase_ = JobPhase::Preparing; });
        QCOMPARE(Shown.Text(), QStringLiteral("압축 파일 확인 중 · 작품 모음.zip")); QVERIFY(!Shown.fraction_); QCOMPARE(Shown.PercentText(), QStringLiteral("—"));
        Shown = Line(JobKind::ArchiveDelete, JobState::Committing, [&](JobSnapshot& Snapshot) {
            Archive(Snapshot); Snapshot.progress_.phase_ = JobPhase::Committing; Snapshot.progress_.workDone_ = Snapshot.progress_.workTotal_ = 100; });
        QCOMPARE(Shown.Text(), QStringLiteral("변경 확정 중 · 원본을 새 압축 파일로 바꾸는 중")); QCOMPARE(Shown.PercentText(), QStringLiteral("99%")); QVERIFY(!Shown.cancellable_);
    }
    void crashRecovery_data() { QTest::addColumn<bool>("Restore"); QTest::addColumn<bool>("TargetPhase"); QTest::newRow("resume-temp") << false << false; QTest::newRow("restore-temp") << true << false; QTest::newRow("resume-target") << false << true; QTest::newRow("restore-target") << true << true; }
    void crashRecovery() {
        QFETCH(bool, Restore); QFETCH(bool, TargetPhase); QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path(), true);
        auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Id = IdOf(Prepared.Value()); Prepared.Value().task_.reset();
        QProcess Child; Child.start(QCoreApplication::applicationFilePath(), {"--crash", Journal.path(), Id, TargetPhase ? "target" : "temporary"});
        QVERIFY(Child.waitForFinished(30000)); QCOMPARE(Child.exitCode(), 17);
        auto Record = ReadRenameRecord(Journal.path(), Id); QVERIFY(Record.HasValue()); QCOMPARE(Record.Value().state_, RenameState::Running);
        // No implicit restart replay; inspection leaves the crash state intact.
        QVERIFY(ReadRenameHistory(Journal.path()).HasValue()); QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, RenameState::Running);
        auto Recovery = PrepareRenameRecovery(Journal.path(), Id, Restore); QVERIFY(Recovery.HasValue());
        JobScheduler Restart(std::make_shared<hc::commands::EventHub>()); const auto Result = Run(Restart, std::move(Recovery.Value()));
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "not completed");
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Restore ? Rows[I].source_.path_ : Rows[I].target_, I));
        QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, Restore ? RenameState::Restored : RenameState::Completed);
        QVERIFY(QDir(Data.path()).entryList({"hc-rename-*", ".hc-rename-*"}, QDir::Files | QDir::Hidden).isEmpty());
    }
    void replacementAndCollisionArePreserved() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Id = IdOf(Prepared.Value());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); QCOMPARE(Run(Scheduler, std::move(Prepared.Value())).snapshot_.state_, JobState::Completed);
        QFile Occupant(Rows[0].source_.path_); QVERIFY(Occupant.open(QIODevice::WriteOnly)); Occupant.write("foreign"); Occupant.close();
        auto Undo = PrepareRenameUndo(Journal.path(), Id); QVERIFY(Undo.HasValue()); const auto Failed = Run(Scheduler, std::move(Undo.Value()));
        QCOMPARE(Failed.snapshot_.state_, JobState::Failed);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].target_, I));
        QVERIFY(Occupant.open(QIODevice::ReadOnly)); QCOMPARE(Occupant.readAll(), QByteArray("foreign")); Occupant.close();
        QVERIFY(QFile::remove(Rows[1].target_)); QFile Replacement(Rows[1].target_); QVERIFY(Replacement.open(QIODevice::WriteOnly)); Replacement.write("replacement"); Replacement.close();
        Undo = PrepareRenameUndo(Journal.path(), Id); QVERIFY(Undo.HasValue()); QCOMPARE(Run(Scheduler, std::move(Undo.Value())).snapshot_.state_, JobState::Failed);
        QVERIFY(Replacement.open(QIODevice::ReadOnly)); QCOMPARE(Replacement.readAll(), QByteArray("replacement"));
    }
    void malformedOrUnavailableJournalDoesNotMutate() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); QFile Blocked(Journal.filePath("blocked")); QVERIFY(Blocked.open(QIODevice::WriteOnly)); Blocked.close();
        QVERIFY(!PrepareBatchRename(Blocked.fileName(), Rows).HasValue());
        auto Invalid = Rows; Invalid[0].target_ = QDir(Data.path()).filePath("../escape.txt"); QVERIFY(!PrepareBatchRename(Journal.path(), Invalid).HasValue());
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].source_.path_, I));
        QVERIFY(ReadRenameHistory(Journal.path()).HasValue()); QCOMPARE(ReadRenameHistory(Journal.path()).Value().size(), 0);
    }
    void cancelledQueueAndStaleRecovery() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Id = IdOf(Prepared.Value());
        Prepared.Value().request_.deferred_ = true; JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Submitted = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Submitted.HasValue());
        QVERIFY(Scheduler.Cancel(Submitted.Value().id_).HasValue()); QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Cancelled); QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, RenameState::Restored);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].source_.path_, I));
        Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Next = IdOf(Prepared.Value());
        auto Stale = PrepareRenameRecovery(Journal.path(), Next, true); QVERIFY(Stale.HasValue());
        QCOMPARE(Run(Scheduler, std::move(Prepared.Value())).snapshot_.state_, JobState::Completed);
        QCOMPARE(Run(Scheduler, std::move(Stale.Value())).snapshot_.state_, JobState::Failed);
        QCOMPARE(ReadRenameRecord(Journal.path(), Next).Value().state_, RenameState::Completed);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].target_, I));
    }
    void receiptGapAndPartialTail_data() {
        QTest::addColumn<bool>("Legacy");
        QTest::newRow("current") << false;
        QTest::newRow("legacy-dot-stage") << true;
    }
    void receiptGapAndPartialTail() {
        QFETCH(bool, Legacy);
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue()); const auto Id = IdOf(Prepared.Value()); Prepared.Value().task_.reset();
        if (Legacy) {
            QFile Plan(QDir(Journal.path()).filePath(Id + ".json"));
            QVERIFY(Plan.open(QIODevice::ReadOnly));
            auto Bytes = Plan.readAll(); Plan.close();
            Bytes.replace(("hc-rename-" + Id).toUtf8(), (".hc-rename-" + Id).toUtf8());
            QVERIFY(Plan.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(Plan.write(Bytes), Bytes.size()); Plan.close();
        }
        auto Record = ReadRenameRecord(Journal.path(), Id); QVERIFY(Record.HasValue());
        QFile Log(QDir(Journal.path()).filePath(Id + ".log")); QVERIFY(Log.open(QIODevice::WriteOnly));
        Log.write("{\"event\":\"state\",\"state\":1}\n{\"event\":\"intent\",\"index\":0,\"destination\":\"temporary\"}\n{\"event\":"); Log.close();
        const auto Native = NativePath(Rows[0].source_.path_); Handle File(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
        QVERIFY(File.value_ != INVALID_HANDLE_VALUE); QCOMPARE(RenameHandle(File.value_, Record.Value().temporary_[0]), DWORD(ERROR_SUCCESS)); CloseHandle(File.value_); File.value_ = INVALID_HANDLE_VALUE;
        auto Recovery = PrepareRenameRecovery(Journal.path(), Id, false); QVERIFY(Recovery.HasValue()); JobScheduler Restart(std::make_shared<hc::commands::EventHub>());
        QCOMPARE(Run(Restart, std::move(Recovery.Value())).snapshot_.state_, JobState::Completed);
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].target_, I));
        QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, RenameState::Completed);
    }
    void sharedLanePauseAndSchedulerCancellation() {
        QTemporaryDir Data, Journal; const auto Rows = Fixture(Data.path()); auto Prepared = PrepareBatchRename(Journal.path(), Rows); QVERIFY(Prepared.HasValue());
        const auto Id = IdOf(Prepared.Value()); const auto Lane = Prepared.Value().request_.resourceLanes_; auto Record = ReadRenameRecord(Journal.path(), Id); QVERIFY(Record.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2); Prepared.Value().task_ = std::make_unique<PacedTask>(std::move(Prepared.Value().task_));
        auto Rename = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Rename.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Rows[0].target_), 5000);
        QVERIFY(Scheduler.Pause(Rename.Value().id_, true).HasValue()); QTRY_COMPARE(Scheduler.Snapshot(Rename.Value().id_).Value().state_, JobState::Paused);
        JobRequest Sibling;
        Sibling.resourceLanes_ = {FileOperationLane({LocatorKind::Local, Data.filePath("unrelated.txt").toStdString()})};
        std::atomic<bool> SiblingSeen = false;
        auto Independent = Scheduler.Submit(std::move(Sibling), std::make_unique<LaneMarker>(SiblingSeen));
        QVERIFY(Independent.HasValue() && Independent.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QVERIFY(SiblingSeen.load());
        std::atomic<bool> Seen = false; JobRequest Other; Other.resourceLanes_ = Lane; auto Marker = Scheduler.Submit(std::move(Other), std::make_unique<LaneMarker>(Seen)); QVERIFY(Marker.HasValue());
        QTest::qWait(100); QVERIFY(!Seen.load()); QVERIFY(QFileInfo::exists(Rows[0].target_));
        QVERIFY(Scheduler.Cancel(Rename.Value().id_).HasValue()); QVERIFY(Rename.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        QCOMPARE(Rename.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        QVERIFY(Marker.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready); QVERIFY(Seen.load());
        for (int I = 0; I < 3; ++I) QVERIFY(Contents(Rows[I].source_.path_, I));
        QCOMPARE(ReadRenameRecord(Journal.path(), Id).Value().state_, RenameState::Restored);
    }
};
int main(int Argc, char** Argv) {
    QCoreApplication App(Argc, Argv);
    const auto Args = App.arguments();
    if (Args.size() == 5 && Args[1] == "--crash") {
        auto Record = ReadRenameRecord(Args[2], Args[3]); if (!Record.HasValue()) return 3;
        auto Prepared = PrepareRenameRecovery(Args[2], Args[3], false); if (!Prepared.HasValue()) return 4;
        auto Task = std::move(Prepared.Value().task_); JobStepContext Context; Context.jobId_ = "hc-job-crash-fixture";
        for (int I = 0; I < 100; ++I) {
            const auto Step = Task->Advance(Context); if (Step.next_ == JobState::Failed) return 5;
            Context.committing_ = Step.next_ == JobState::Committing;
            const auto Path = Args[4] == "target" ? Record.Value().rows_[0].target_ : Record.Value().temporary_[0];
            if (Inspect(Path).identity_ == Record.Value().rows_[0].source_.identity_) ExitProcess(17);
        }
        return 6;
    }
    BatchRenameTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstBatchRename.moc"
