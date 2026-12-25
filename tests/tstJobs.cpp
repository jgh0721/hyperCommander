#include "commonLibs/operations/jobScheduler.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include <QtTest>
#include <semaphore>

using namespace hc::operations;
using namespace hc::storage;
using namespace std::chrono_literals;

namespace
{
    struct Probe
    {
        std::atomic<int> calls_{0};
        std::atomic<int> finalizations_{0};
        std::atomic<int> destructions_{0};
        std::atomic<JobState> finalizedAs_{JobState::Queued};
    };
    struct Gate
    {
        std::binary_semaphore entered_{0};
        std::binary_semaphore release_{0};
        void Enter()
        {
            entered_.release();
            if (!release_.try_acquire_for(3s)) throw std::runtime_error("test-gate-timeout");
        }
    };
    class ScriptTask final : public IJobTask
    {
    public:
        using Work = std::function<JobStep(JobStepContext)>;
        ScriptTask(std::shared_ptr<Probe> ProbeValue, Work Advance = {}, std::vector<Error> Cleanup = {})
            : probe_(std::move(ProbeValue)), advance_(std::move(Advance)), cleanup_(std::move(Cleanup)) {}
        ~ScriptTask() override { ++probe_->destructions_; }
        JobStep Advance(JobStepContext Context) override
        {
            ++probe_->calls_;
            return advance_ ? advance_(std::move(Context)) : JobStep{JobState::Completed};
        }
        std::vector<Error> Finalize(JobState State) override
        {
            probe_->finalizedAs_ = State;
            ++probe_->finalizations_;
            return cleanup_;
        }
    private:
        std::shared_ptr<Probe> probe_;
        Work advance_;
        std::vector<Error> cleanup_;
    };
    class InlineExecutor final : public hc::commands::IExecutor
    {
    public:
        bool Post(std::function<void()> Work) override { Work(); return true; }
    };
    JobRequest Lane(std::string Name)
    {
        JobRequest Request;
        Request.resourceLanes_ = {std::move(Name)};
        return Request;
    }
    JobStep Prompt()
    {
        JobStep Step{JobState::WaitingForUser};
        Step.interaction_ = InteractionRequest{"", InteractionKind::Overwrite, "destination-exists",
            {InteractionChoice::Replace, InteractionChoice::Skip, InteractionChoice::Cancel}};
        return Step;
    }
    bool Ready(const JobHandle& Handle) { return Handle.completion_.wait_for(3s) == std::future_status::ready; }
}

class JobTests : public QObject
{
    Q_OBJECT
private slots:
    void conflictPolicies()
    {
        QCOMPARE(int(ConflictPolicy::Ask),0);
        QCOMPARE(int(ConflictPolicy::Replace),1);
        QCOMPARE(int(ConflictPolicy::Skip),2);
        for (const auto Policy : {ConflictPolicy::Ask,ConflictPolicy::Replace,ConflictPolicy::Skip})
            QVERIFY(!RequiresGroupResolution(Policy));
        for (const auto Policy : {ConflictPolicy::Number,ConflictPolicy::RecycleIdentical})
            QVERIFY(RequiresGroupResolution(Policy));
    }
    void readonlyApprovalIsJobScoped()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        const auto ProbeValue = std::make_shared<Probe>();
        int Stage = 0; std::atomic<bool> Retained{false};
        const auto Job = Scheduler.Submit({}, std::make_unique<ScriptTask>(ProbeValue, [&](JobStepContext Context) {
            if (Stage++ == 0) {
                JobStep Step{JobState::WaitingForUser};
                Step.interaction_ = InteractionRequest{"", InteractionKind::ReadOnlyRemoval, "read-only-removal", {InteractionChoice::ConfirmAll}};
                return Step;
            }
            Retained = Context.operation_.allowReadOnlyRemoval_;
            return JobStep{JobState::Completed};
        }));
        QVERIFY(Job.HasValue()); QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().state_, JobState::WaitingForUser);
        const auto Prompt = Scheduler.Snapshot(Job.Value().id_).Value().interaction_;
        QVERIFY(Scheduler.Reply(Job.Value().id_, {Prompt->id_, InteractionChoice::ConfirmAll}).HasValue());
        QVERIFY(Ready(Job.Value())); QVERIFY(Retained.load());
        std::atomic<bool> Leaked{true};
        const auto Next = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [&](JobStepContext Context) {
            Leaked = Context.operation_.allowReadOnlyRemoval_; return JobStep{JobState::Completed};
        }));
        QVERIFY(Next.HasValue()); QVERIFY(Ready(Next.Value())); QVERIFY(!Leaked.load());
    }
    void reorderWhileDeferredReceiptIsBeingPersisted()
    {
        class Journal final : public IJobJournal {
        public:
            std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
            std::atomic<int> calls_{0}; std::atomic<uint64_t> savedOrder_{0};
            Result<Unit> Checkpoint(const JobResult& Value) override {
                if (++calls_ == 1) gate_->Enter(); savedOrder_ = Value.snapshot_.queueOrder_; return Unit{};
            }
            Result<std::vector<JobResult>> Recover() override { return std::vector<JobResult>{}; }
            Result<Unit> Forget(const std::string&) override { return Unit{}; }
        };
        auto Log = std::make_shared<Journal>(); JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16, Log);
        JobRequest Request; Request.deferred_ = true; auto ProbeValue = std::make_shared<Probe>();
        auto Handle = Scheduler.Submit(Request, std::make_unique<ScriptTask>(ProbeValue)); QVERIFY(Handle.HasValue()); QVERIFY(Log->gate_->entered_.try_acquire_for(3s));
        QVERIFY(Scheduler.ReorderQueued({Handle.Value().id_}).HasValue()); const auto Order = Scheduler.Snapshot(Handle.Value().id_).Value().queueOrder_;
        Log->gate_->release_.release(); QTRY_COMPARE(Log->savedOrder_.load(), Order); QVERIFY(Log->calls_.load() >= 2); QCOMPARE(ProbeValue->calls_.load(), 0);
        QVERIFY(Scheduler.Cancel(Handle.Value().id_).HasValue()); QVERIFY(Ready(Handle.Value()));
    }
    void deferredQueueOrderAndAtomicControls()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        QVERIFY(Scheduler.SetConcurrencyLimit(1).HasValue());
        std::mutex Mutex; std::vector<int> Executed;
        std::vector<JobHandle> Handles; std::vector<std::shared_ptr<Probe>> Probes;
        for (int Index = 0; Index < 3; ++Index) {
            JobRequest Request; Request.deferred_ = true;
            auto ProbeValue = std::make_shared<Probe>(); Probes.push_back(ProbeValue);
            auto Submitted = Scheduler.Submit(Request, std::make_unique<ScriptTask>(ProbeValue, [&, Index](auto) {
                std::lock_guard Lock(Mutex); Executed.push_back(Index); return JobStep{JobState::Completed};
            }));
            QVERIFY(Submitted.HasValue()); Handles.push_back(Submitted.Value());
        }
        QTest::qWait(60); for (auto& ProbeValue : Probes) QCOMPARE(ProbeValue->calls_.load(), 0);
        QVERIFY(!Scheduler.Control({Handles[0].id_, "missing"}, JobControl::Start).HasValue());
        QVERIFY(Scheduler.Snapshot(Handles[0].id_).Value().deferred_);
        QVERIFY(!Scheduler.ReorderQueued({Handles[0].id_, Handles[0].id_, Handles[2].id_}).HasValue());
        std::vector<std::string> Order{Handles[2].id_, Handles[0].id_, Handles[1].id_};
        QVERIFY(Scheduler.ReorderQueued(Order).HasValue());
        QVERIFY(Scheduler.Control(Order, JobControl::Pause).HasValue());
        QVERIFY(Scheduler.Control(Order, JobControl::Start).HasValue());
        QTest::qWait(60); for (auto& ProbeValue : Probes) QCOMPARE(ProbeValue->calls_.load(), 0);
        QVERIFY(Scheduler.Control(Order, JobControl::Resume).HasValue());
        for (auto& Handle : Handles) QVERIFY(Ready(Handle));
        QCOMPARE(Executed, (std::vector<int>{2, 0, 1}));
        auto Never = std::make_shared<Probe>(); JobRequest Deferred; Deferred.deferred_ = true;
        auto Cancelled = Scheduler.Submit(Deferred, std::make_unique<ScriptTask>(Never)); QVERIFY(Cancelled.HasValue());
        QVERIFY(Scheduler.Control({Cancelled.Value().id_}, JobControl::Cancel).HasValue()); QVERIFY(Ready(Cancelled.Value()));
        QCOMPARE(Never->calls_.load(), 0); QCOMPARE(Never->finalizations_.load(), 1);
    }
    void pathAdmission_data()
    {
        QTest::addColumn<QString>("First"); QTest::addColumn<QString>("Second"); QTest::addColumn<bool>("Overlap");
        QTest::newRow("same-volume-disjoint") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8("D:/Dev/iMonAGR/Tools") << false;
        QTest::newRow("same") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8("d:/qtsrc/ONE/") << true;
        QTest::newRow("parent") << QString::fromUtf8("D:/QtSrc") << QString::fromUtf8("D:/QtSrc/one") << true;
        QTest::newRow("child") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8("D:/QtSrc") << true;
        QTest::newRow("prefix-is-not-parent") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8("D:/QtSrc/one-more") << false;
        QTest::newRow("dot-components") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8("D:/QtSrc/other/../one/./child") << true;
        QTest::newRow("extended") << QString::fromUtf8("D:/QtSrc/one") << QString::fromUtf8(R"(\\?\D:\QtSrc\one\child)") << true;
        QTest::newRow("unc-extended") << QString::fromUtf8("//SERVER/SHARE/one") << QString::fromUtf8(R"(\\?\UNC\server\share\ONE\child)") << true;
        QTest::newRow("unc-disjoint") << QString::fromUtf8("//server/share/one") << QString::fromUtf8("//server/share/two") << false;
        QTest::newRow("volume-root") << QString::fromUtf8("D:/") << QString::fromUtf8("D:/QtSrc/one") << true;
        QTest::newRow("unicode-case") << QString::fromUtf8("D:/Ärea/자료") << QString::fromUtf8("d:/ärea/자료/child") << true;
        QTest::newRow("unicode-final-sigma-distinct") << QString::fromUtf8("D:/Σource") << QString::fromUtf8("d:/ςource/child") << false;
        QTest::newRow("unicode-sigma") << QString::fromUtf8("D:/Σource") << QString::fromUtf8("d:/σource/child") << true;
    }
    void pathAdmission()
    {
        QFETCH(QString, First); QFETCH(QString, Second); QFETCH(bool, Overlap);
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        auto A = std::make_shared<Probe>(); auto B = std::make_shared<Probe>();
        auto One = Scheduler.Submit(Lane("path:" + First.toStdString()), std::make_unique<ScriptTask>(A, [](auto) { return Prompt(); }));
        QVERIFY(One.HasValue()); QTRY_COMPARE(Scheduler.Snapshot(One.Value().id_).Value().state_, JobState::WaitingForUser);
        auto Two = Scheduler.Submit(Lane("path:" + Second.toStdString()), std::make_unique<ScriptTask>(B)); QVERIFY(Two.HasValue());
        if (Overlap) { QTest::qWait(60); QCOMPARE(B->calls_.load(), 0); }
        else QVERIFY(Ready(Two.Value()));
        QVERIFY(Scheduler.Cancel(One.Value().id_).HasValue()); QVERIFY(Ready(One.Value())); QVERIFY(Ready(Two.Value()));
        QCOMPARE(Two.Value().completion_.get().snapshot_.state_, JobState::Completed);
    }
    void forcePathWaitKeepsClaimsAndOtherResourceLimits()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 3);
        const auto WaitForAnswer = [](auto) { return Prompt(); };
        auto Original = Scheduler.Submit(Lane("path:D:/folder"), std::make_unique<ScriptTask>(std::make_shared<Probe>(),
            [](const JobStepContext& Context) {
                if (!Context.answer_) return Prompt();
                JobStep Step = Prompt();
                Step.narrowedWrites_ = std::vector<std::string>{"path:D:/folder/file.txt"};
                return Step;
            }));
        auto Opaque = Scheduler.Submit(Lane("zz:processor"), std::make_unique<ScriptTask>(std::make_shared<Probe>(), WaitForAnswer));
        QVERIFY(Original.HasValue() && Opaque.HasValue());
        const auto Snapshot = [&](const auto& Handle) { return Scheduler.Snapshot(Handle.Value().id_).Value(); };
        const auto Cancel = [&](const auto& Handle) { return Scheduler.Cancel(Handle.Value().id_).HasValue() && Ready(Handle.Value()); };
        QTRY_COMPARE(Snapshot(Original).state_, JobState::WaitingForUser);
        QTRY_COMPARE(Snapshot(Opaque).state_, JobState::WaitingForUser);

        auto Request = Lane("path:D:/folder/file.txt");
        Request.resourceLanes_.push_back("zz:processor");
        auto Forced = Scheduler.Submit(Request, std::make_unique<ScriptTask>(std::make_shared<Probe>(), WaitForAnswer));
        QVERIFY(Forced.HasValue());
        QTRY_VERIFY(CanForcePathWait(Snapshot(Forced)));
        QVERIFY(Scheduler.Control({Forced.Value().id_}, JobControl::ForcePathWait).HasValue());
        QTRY_COMPARE(Snapshot(Forced).wait_.jobId_, Opaque.Value().id_);
        QVERIFY(!Scheduler.Control({Forced.Value().id_}, JobControl::ForcePathWait).HasValue());
        QVERIFY(Cancel(Opaque));
        QTRY_COMPARE(Snapshot(Forced).state_, JobState::WaitingForUser);

        const auto FirstPrompt = Snapshot(Original).interaction_->id_;
        QVERIFY(Scheduler.Reply(Original.Value().id_, {FirstPrompt, InteractionChoice::Replace}).HasValue());
        QTRY_VERIFY(Snapshot(Original).interaction_ && Snapshot(Original).interaction_->id_ != FirstPrompt);
        QVERIFY(Cancel(Original));

        auto Ordinary = Scheduler.Submit(Lane("path:D:/folder/file.txt"), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
        QVERIFY(Ordinary.HasValue());
        QTRY_COMPARE(Snapshot(Ordinary).wait_.jobId_, Forced.Value().id_);
        QVERIFY(Cancel(Forced));
        QVERIFY(Ready(Ordinary.Value()));
        QCOMPARE(Snapshot(Ordinary).state_, JobState::Completed);
    }

    void foregroundBypassesBackgroundLimitAndDemotionIsBounded()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 3);
        QVERIFY(Scheduler.SetConcurrencyLimit(2).HasValue());
        const auto Keep = [](auto) { JobStep Step{JobState::Running}; Step.deferFor_ = 10ms; return Step; };
        std::vector<JobHandle> Background;
        for (int Index = 0; Index < 2; ++Index) {
            auto Value = Scheduler.Submit(Lane("background-" + std::to_string(Index)), std::make_unique<ScriptTask>(std::make_shared<Probe>(), Keep));
            QVERIFY(Value.HasValue()); Background.push_back(Value.Value());
            QTRY_COMPARE(Scheduler.Snapshot(Value.Value().id_).Value().state_, JobState::Running);
        }
        auto Request = Lane("foreground"); Request.foreground_ = true;
        auto Front = Scheduler.Submit(Request, std::make_unique<ScriptTask>(std::make_shared<Probe>(), Keep)); QVERIFY(Front.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Front.Value().id_).Value().state_, JobState::Running);
        auto Demotion = Scheduler.SetForeground(Front.Value().id_, false); QVERIFY(!Demotion.HasValue());
        QCOMPARE(Demotion.Failure().code_, std::string("background-concurrency-full"));
        QVERIFY(Scheduler.Snapshot(Front.Value().id_).Value().foreground_);
        QVERIFY(Scheduler.Cancel(Background.front().id_).HasValue()); QVERIFY(Ready(Background.front()));
        QVERIFY(Scheduler.SetForeground(Front.Value().id_, false).HasValue());
        auto ProbeValue = std::make_shared<Probe>();
        auto Third = Scheduler.Submit(Lane("third-background"), std::make_unique<ScriptTask>(ProbeValue)); QVERIFY(Third.HasValue());
        QTest::qWait(60); QCOMPARE(ProbeValue->calls_.load(), 0);
        QVERIFY(Scheduler.SetForeground(Front.Value().id_, true).HasValue()); QVERIFY(Ready(Third.Value()));
        QVERIFY(Scheduler.Cancel(Front.Value().id_).HasValue()); QVERIFY(Ready(Front.Value()));
        QVERIFY(Scheduler.Cancel(Background.back().id_).HasValue()); QVERIFY(Ready(Background.back()));
    }
    void sharedSourceAndFileOutputs()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 3);
        auto One = Lane("path:D:/out/one.txt"); One.readLanes_ = {"path:D:/source/file.txt"};
        auto Two = Lane("path:D:/out/two.txt"); Two.readLanes_ = One.readLanes_;
        auto A = Scheduler.Submit(One, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [](auto) { return Prompt(); }));
        auto B = Scheduler.Submit(Two, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [](auto) { return Prompt(); }));
        QVERIFY(A.HasValue() && B.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(A.Value().id_).Value().state_, JobState::WaitingForUser);
        QTRY_COMPARE(Scheduler.Snapshot(B.Value().id_).Value().state_, JobState::WaitingForUser);
        auto Parent = Scheduler.Submit(Lane("path:D:/out"), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
        auto Source = Scheduler.Submit(Lane("path:D:/source"), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
        QVERIFY(Parent.HasValue() && Source.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Parent.Value().id_).Value().wait_.reason_, JobWaitReason::Resource);
        QTRY_COMPARE(Scheduler.Snapshot(Source.Value().id_).Value().wait_.reason_, JobWaitReason::Resource);
        QVERIFY(Scheduler.Cancel(A.Value().id_).HasValue());
        QVERIFY(Ready(A.Value()));
        QTRY_COMPARE(Scheduler.Snapshot(Parent.Value().id_).Value().wait_.jobId_, B.Value().id_);
        QCOMPARE(Scheduler.Snapshot(Source.Value().id_).Value().wait_.jobId_, B.Value().id_);
        QVERIFY(Scheduler.Cancel(B.Value().id_).HasValue());
        QVERIFY(Ready(Parent.Value()) && Ready(Source.Value()));
    }
    void numberedArchiveMembersRespectReadClaimsInEitherOrder()
    {
        for (bool ReadFirst : {true, false}) {
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
            JobRequest Reader; Reader.readLanes_ = {"digits:D:/set/book.z"};
            auto Member = Lane("path:d:/SET/book.Z02");
            auto First = Scheduler.Submit(ReadFirst ? Reader : Member, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [](auto) { return Prompt(); }));
            QVERIFY(First.HasValue());
            QTRY_COMPARE(Scheduler.Snapshot(First.Value().id_).Value().state_, JobState::WaitingForUser);
            auto Second = Scheduler.Submit(ReadFirst ? Member : Reader, std::make_unique<ScriptTask>(std::make_shared<Probe>()));
            QVERIFY(Second.HasValue());
            QTRY_COMPARE(Scheduler.Snapshot(Second.Value().id_).Value().wait_.jobId_, First.Value().id_);
            for (const auto* Name : {"path:D:/set/book.zebra", "path:D:/set/other.z01"}) {
                auto Other = Scheduler.Submit(Lane(Name), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
                QVERIFY(Other.HasValue() && Ready(Other.Value()));
            }
            QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue());
            QVERIFY(Ready(Second.Value()));
        }
    }
    void plannedPathsWaitWithoutHoldingThePreviousPathsOrSlot()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        QVERIFY(Scheduler.SetConcurrencyLimit(1).HasValue());
        auto Blocking = Scheduler.Submit(Lane("path:C:/folder/blocked"), std::make_unique<ScriptTask>(std::make_shared<Probe>(),
            [](const JobStepContext& Context) { return Context.answer_ ? JobStep{JobState::Completed} : Prompt(); }));
        QVERIFY(Blocking.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Blocking.Value().id_).Value().state_, JobState::WaitingForUser);

        auto Changing = std::make_shared<Probe>();
        auto Pending = Scheduler.Submit(Lane("path:C:/folder/old"), std::make_unique<ScriptTask>(Changing,
            [Changing](const JobStepContext&) {
                if (Changing->calls_ != 1) return JobStep{JobState::Completed};
                JobStep Step{JobState::Preparing};
                Step.nextLanes_ = JobLanes{{"path:C:/folder/blocked", "path:C:/folder/other"}, {}};
                return Step;
            }));
        QVERIFY(Pending.HasValue());
        const auto Wait = [&] { return Scheduler.Snapshot(Pending.Value().id_).Value().wait_; };
        QTRY_COMPARE(Wait().reason_, JobWaitReason::Resource);
        QCOMPARE(Wait().jobId_, Blocking.Value().id_);
        QCOMPARE(Scheduler.BackgroundJobsInUse(), std::size_t{0});
        for (const auto* Path : {"path:C:/folder/old", "path:C:/folder/other"}) {
            auto Independent = Scheduler.Submit(Lane(Path), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
            QVERIFY(Independent.HasValue() && Ready(Independent.Value()));
            QCOMPARE(Independent.Value().completion_.get().snapshot_.state_, JobState::Completed);
        }
        QCOMPARE(Changing->calls_.load(), 1);
        const auto PromptId = Scheduler.Snapshot(Blocking.Value().id_).Value().interaction_->id_;
        QVERIFY(Scheduler.Reply(Blocking.Value().id_, {PromptId, InteractionChoice::Replace}).HasValue());
        QVERIFY(Ready(Pending.Value()));
        QCOMPARE(Pending.Value().completion_.get().snapshot_.state_, JobState::Completed);
    }

    void dynamicTargetNeverStealsAnotherClaim()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        auto Occupied = Scheduler.Submit(Lane("path:D:/out/busy.txt"),
            std::make_unique<ScriptTask>(std::make_shared<Probe>(), [](auto) { return Prompt(); }));
        QVERIFY(Occupied.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Occupied.Value().id_).Value().state_, JobState::WaitingForUser);
        std::atomic_bool Kept{};
        auto Changing = Scheduler.Submit(Lane("path:D:/out/old.txt"),
            std::make_unique<ScriptTask>(std::make_shared<Probe>(), [&](const JobStepContext& Context) {
                Kept = !Context.tryReserveWrite_("path:d:/out/BUSY.txt") && Context.tryReserveWrite_("path:D:/out/new.txt");
                return Prompt();
            }));
        QVERIFY(Changing.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Changing.Value().id_).Value().state_, JobState::WaitingForUser);
        QVERIFY(Kept.load());
        auto After = Scheduler.Submit(Lane("path:D:/out/new.txt"), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
        QVERIFY(After.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(After.Value().id_).Value().wait_.jobId_, Changing.Value().id_);
        QVERIFY(Scheduler.Cancel(Changing.Value().id_).HasValue());
        QVERIFY(Ready(After.Value()));
    }
    void concurrencyLimitRetainsJobsAcrossStepsAndFreesPrompt()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        QVERIFY(Scheduler.SetConcurrencyLimit(1).HasValue()); QVERIFY(!Scheduler.SetConcurrencyLimit(3).HasValue());
        auto A = std::make_shared<Probe>(); auto B = std::make_shared<Probe>(); auto Block = std::make_shared<Gate>();
        auto First = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [Block, A](auto) {
            if (A->calls_ == 1) { Block->Enter(); return JobStep{JobState::Running}; }
            return Prompt();
        })); QVERIFY(First.HasValue()); QVERIFY(Block->entered_.try_acquire_for(3s));
        auto Other = Scheduler.Submit({}, std::make_unique<ScriptTask>(B)); QVERIFY(Other.HasValue());
        QTest::qWait(50); QCOMPARE(B->calls_.load(), 0); Block->release_.release();
        QTRY_COMPARE(Scheduler.Snapshot(First.Value().id_).Value().state_, JobState::WaitingForUser);
        QVERIFY(Ready(Other.Value())); QCOMPARE(B->calls_.load(), 1);
        QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue()); QVERIFY(Ready(First.Value()));
    }
    void retryParentAllowsOnlyOneSubmission()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Original = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [](auto) { return JobStep{JobState::Failed}; }));
        QVERIFY(Original.HasValue()); QVERIFY(Ready(Original.Value()));
        JobRequest Retry; Retry.deferred_ = true; Retry.metadata_.retryOf_ = Original.Value().id_;
        auto First = Scheduler.Submit(Retry, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(First.HasValue());
        auto Duplicate = Scheduler.Submit(Retry, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(!Duplicate.HasValue());
        QCOMPARE(Scheduler.Snapshot(Original.Value().id_).Value().retriedAs_, First.Value().id_);
        QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue()); QVERIFY(Ready(First.Value()));
    }
    void selectionLanesBeyondOldLimit()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        for (const bool Distinct : {false, true}) {
            JobRequest Request;
            for (int Index = 0; Index < 257; ++Index) Request.resourceLanes_.push_back("archive:" + std::to_string(Distinct ? Index : 0));
            auto Job = Scheduler.Submit(std::move(Request), std::make_unique<ScriptTask>(std::make_shared<Probe>()));
            QVERIFY(Job.HasValue()); QVERIFY(Ready(Job.Value())); QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Completed);
        }
    }
    void providerPromptReleasesSchedulerWorker_data()
    { QTest::addColumn<bool>("Cancel"); QTest::newRow("reply") << false; QTest::newRow("cancel") << true; }
    void providerPromptReleasesSchedulerWorker()
    {
        QFETCH(bool, Cancel);
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16);
        JobRequest Request; Request.operation_.providerInteractions_ = true;
        auto A = std::make_shared<Probe>(); std::atomic<bool> Accepted = false;
        auto First = Scheduler.Submit(Request, std::make_unique<ScriptTask>(A, [&](JobStepContext Context) {
            auto Answer = Context.operation_.interactionStart_({ProviderInteractionKind::Password, "prompt", "archive", 1}, Context.operation_).get();
            if (Answer.HasValue() && Answer.Value().accepted_ && Answer.Value().value_.Value() == "secret") Accepted = true;
            return JobStep{Answer.HasValue() && Answer.Value().accepted_ ? JobState::Completed : JobState::Cancelled};
        }));
        QVERIFY(First.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(First.Value().id_).Value().state_, JobState::WaitingForUser);
        auto Other = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(Other.HasValue());
        QVERIFY(Ready(Other.Value())); QCOMPARE(Other.Value().completion_.get().snapshot_.state_, JobState::Completed);
        if (Cancel) QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue());
        else {
            auto Snapshot = Scheduler.Snapshot(First.Value().id_).Value();
            QVERIFY(Scheduler.Reply(First.Value().id_, {Snapshot.interaction_->id_, InteractionChoice::Confirm, "secret"}).HasValue());
        }
        QVERIFY(Ready(First.Value())); QCOMPARE(First.Value().completion_.get().snapshot_.state_, Cancel ? JobState::Cancelled : JobState::Completed);
        QCOMPARE(Accepted.load(), !Cancel); QCOMPARE(A->finalizations_.load(), 1);
    }
    void cancellationReportedInsideAdvance_data()
    { QTest::addColumn<bool>("Ui"); QTest::newRow("direct") << false; QTest::newRow("ui-wrapper") << true; }
    void cancellationReportedInsideAdvance()
    {
        QFETCH(bool, Ui);
        auto Probe = std::make_shared<struct Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        JobRequest Request; Request.operation_.providerInteractions_ = Ui;
        auto Job = Scheduler.Submit(Request, std::make_unique<ScriptTask>(Probe, [&](JobStepContext Context) {
            const auto Cancelled = Scheduler.Cancel(Context.jobId_);
            JobStep Step{JobState::Failed}; Step.error_ = Cancelled.HasValue() ? Error{ErrorCategory::Cancelled, "cancelled"} : Cancelled.Failure(); return Step;
        }));
        QVERIFY(Job.HasValue()); QVERIFY(Ready(Job.Value()));
        const auto Done = Job.Value().completion_.get(); QCOMPARE(Done.snapshot_.state_, JobState::Cancelled);
        QVERIFY(Done.snapshot_.error_); QCOMPARE(Done.snapshot_.error_->category_, ErrorCategory::Cancelled); QCOMPARE(Probe->finalizedAs_.load(), JobState::Cancelled);
    }
    void providerProgressArrivesBeforeAdvanceReturns()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        std::atomic<bool> Release = false;
        JobRequest Request; Request.operation_.providerInteractions_ = true;
        auto Job = Scheduler.Submit(Request, std::make_unique<ScriptTask>(std::make_shared<Probe>(), [&](JobStepContext Context) {
            JobProgress Progress{512, 1024, "input.bin"}; Progress.phase_ = JobPhase::BuildingArchive;
            Progress.phaseItemsDone_ = 1; Progress.phaseItemsTotal_ = 3;
            Context.publishProgress_(Progress);
            while (!Release && !Context.operation_.stopToken_.stop_requested()) std::this_thread::sleep_for(1ms);
            return JobStep{JobState::Completed};
        }));
        QVERIFY(Job.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().progress_.bytesDone_, uint64_t(512));
        const auto Progress = Scheduler.Snapshot(Job.Value().id_).Value().progress_;
        QCOMPARE(Progress.bytesTotal_, std::optional<uint64_t>(1024));
        QCOMPARE(Progress.phaseItemsTotal_, std::optional<uint64_t>(3));
        QVERIFY(Job.Value().completion_.wait_for(0ms) != std::future_status::ready);
        Release = true; QVERIFY(Ready(Job.Value()));
        QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Completed);
    }
    void providerContinuationKeepsWorkerState()
    {
        auto Events = std::make_shared<hc::commands::EventHub>(); JobScheduler Scheduler(Events, 1);
        auto Value = std::make_shared<Probe>(); std::optional<unsigned> First;
        auto Inner = std::make_unique<ScriptTask>(Value, [&](JobStepContext) {
            static std::atomic<unsigned> Next{0}; thread_local const unsigned Cookie = ++Next;
            if (!First) First = Cookie;
            if (*First != Cookie) { JobStep Failed{JobState::Failed}; Failed.error_ = Error{ErrorCategory::Internal, "continuation-worker-state-lost"}; return Failed; }
            return JobStep{Value->calls_ >= 4 ? JobState::Completed : JobState::Running};
        });
        JobRequest Request; Request.operation_.providerInteractions_ = true;
        auto Job = Scheduler.Submit(Request, std::move(Inner)); QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(3s) == std::future_status::ready);
        QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Completed); QCOMPARE(Value->calls_.load(), 4);
    }
    void backgroundProviderPromptSurvivesAdvance_data()
    {
        QTest::addColumn<bool>("Cancel"); QTest::addColumn<bool>("Overwrite");
        QTest::newRow("reply") << false << false; QTest::newRow("cancel") << true << false;
        QTest::newRow("password-posted-during-overwrite-question") << false << true;
    }
    void backgroundProviderPromptSurvivesAdvance()
    {
        QFETCH(bool, Cancel); QFETCH(bool, Overwrite);
        struct State { std::atomic<bool> allow_{false}, emergency_{false}, accepted_{false}, prompted_{false}, decision_{false}; bool overlap_ = false; };
        class Continuation final : public IJobTask {
        public:
            explicit Continuation(std::shared_ptr<State> State) : state_(std::move(State)) {}
            JobStep Advance(JobStepContext Context) override {
                if (!work_.valid()) {
                    work_ = std::async(std::launch::async, [State = state_, Context]() -> Result<ProviderInteractionReply> {
                        while (!State->allow_) {
                            if (const auto Error = Context.operation_.Check({})) return *Error;
                            if (State->emergency_) return Error{ErrorCategory::Cancelled, "fixture-emergency"};
                            std::this_thread::sleep_for(1ms);
                        }
                        auto Reply = Context.operation_.interactionStart_({ProviderInteractionKind::Password, "later", "archive", 1}, Context.operation_);
                        State->prompted_ = true;
                        while (Reply.wait_for(1ms) != std::future_status::ready) {
                            if (const auto Error = Context.operation_.Check({})) return *Error;
                            if (State->emergency_) return Error{ErrorCategory::Cancelled, "fixture-emergency"};
                        }
                        return Reply.get();
                    });
                    JobStep Step{state_->overlap_ ? JobState::WaitingForUser : JobState::Running};
                    if (state_->overlap_) Step.interaction_ = InteractionRequest{"", InteractionKind::Overwrite, "fixture-overwrite", {InteractionChoice::Replace, InteractionChoice::Cancel}};
                    Step.progress_ = JobProgress{}; Step.progress_->bytesDone_ = 1; return Step;
                }
                if (state_->overlap_ && !state_->decision_) {
                    if (!Context.answer_ || Context.answer_->choice_ != InteractionChoice::Replace) { JobStep Step{JobState::Failed}; Step.error_ = Error{ErrorCategory::InvalidRequest, "overwrite-answer-not-delivered"}; return Step; }
                    state_->decision_ = true;
                }
                if (work_.wait_for(0ms) != std::future_status::ready) { JobStep Step{JobState::Running}; Step.deferFor_ = 1ms; return Step; }
                auto Reply = work_.get(); state_->accepted_ = Reply.HasValue() && Reply.Value().accepted_ && Reply.Value().value_.Value() == "future-secret";
                return JobStep{state_->accepted_ ? JobState::Completed : JobState::Cancelled};
            }
            std::vector<Error> Finalize(JobState) override { state_->emergency_ = true; if (work_.valid()) work_.get(); return {}; }
        private:
            std::shared_ptr<State> state_; std::future<Result<ProviderInteractionReply>> work_;
        };
        auto State = std::make_shared<struct State>();
        State->overlap_ = Overwrite;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        JobRequest Request; Request.operation_.providerInteractions_ = true;
        auto Job = Scheduler.Submit(Request, std::make_unique<Continuation>(State)); QVERIFY(Job.HasValue());
        QTRY_VERIFY(Scheduler.Snapshot(Job.Value().id_).Value().progress_.bytesDone_ == 1);
        State->allow_ = true;
        if (Overwrite) {
            QTRY_VERIFY(State->prompted_.load());
            auto Snapshot = Scheduler.Snapshot(Job.Value().id_).Value(); QVERIFY(Snapshot.interaction_); QCOMPARE(Snapshot.interaction_->kind_, InteractionKind::Overwrite);
            QVERIFY(Scheduler.Reply(Job.Value().id_, {Snapshot.interaction_->id_, InteractionChoice::Replace, {}}).HasValue());
        }
        const auto Until = std::chrono::steady_clock::now() + 2s;
        const auto PromptReady = [&] { auto S = Scheduler.Snapshot(Job.Value().id_).Value(); return S.state_ == JobState::WaitingForUser && S.interaction_ && S.interaction_->kind_ == InteractionKind::Password; };
        while (!PromptReady() && std::chrono::steady_clock::now() < Until) QTest::qWait(5);
        const bool Prompted = PromptReady();
        if (!Prompted || Cancel) {
            if (!IsTerminal(Scheduler.Snapshot(Job.Value().id_).Value().state_)) QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue());
        }
        else { auto Snapshot = Scheduler.Snapshot(Job.Value().id_).Value(); QVERIFY(Scheduler.Reply(Job.Value().id_, {Snapshot.interaction_->id_, InteractionChoice::Confirm, "future-secret"}).HasValue()); }
        QVERIFY(Ready(Job.Value()));
        const auto Done = Job.Value().completion_.get();
        QVERIFY2(Prompted, "A background provider prompt was lost after the earlier Advance returned");
        QCOMPARE(Done.snapshot_.state_, Cancel ? JobState::Cancelled : JobState::Completed); QCOMPARE(State->accepted_.load(), !Cancel);
        if (Overwrite) QVERIFY(State->decision_.load());
    }
    void itemUpdatesPreserveEffectsAndCounts_data()
    {
        QTest::addColumn<int>("Kind");
        QTest::newRow("removal-updates-existing-item-at-result-limit") << 0;
        QTest::newRow("removal-failure-updates-counts") << 1;
        QTest::newRow("invalid-index-preserves-copy") << 2;
        QTest::newRow("effect-regression-preserves-copy") << 3;
    }
    void itemUpdatesPreserveEffectsAndCounts()
    {
        QFETCH(int, Kind);
        auto ProbeValue = std::make_shared<Probe>();
        JobRequest Request; Request.maxItemResults_ = 1;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Submitted = Scheduler.Submit(Request, std::make_unique<ScriptTask>(ProbeValue, [ProbeValue, Kind](auto) {
            JobStep Step{ProbeValue->calls_ == 1 ? JobState::Running : JobState::Completed};
            Step.item_ = ItemOutcome{"copied", ItemOutcome::Status::Completed, {}, true, false};
            if (ProbeValue->calls_ > 1)
            {
                Step.replaceItem_ = Kind == 2 ? 1 : 0;
                Step.item_->sourceRemoved_ = Kind == 0;
                if (Kind == 1) { Step.item_->status_ = ItemOutcome::Status::Failed; Step.item_->error_ = Error{ErrorCategory::Unavailable, "remove-failed"}; }
                if (Kind == 3) Step.item_->destinationCommitted_ = false;
            }
            return Step;
        }));
        QVERIFY(Submitted.HasValue()); QVERIFY(Ready(Submitted.Value())); const auto Result = Submitted.Value().completion_.get();
        QCOMPARE(Result.items_.size(), 1u); QVERIFY(Result.items_[0].destinationCommitted_);
        QCOMPARE(Result.snapshot_.state_, Kind == 0 ? JobState::Completed : JobState::Failed);
        QCOMPARE(Result.snapshot_.completedItems_, Kind == 1 ? 0u : 1u);
        QCOMPARE(Result.snapshot_.failedItems_, Kind == 1 ? 1u : 0u);
        QCOMPARE(Result.items_[0].sourceRemoved_, Kind == 0);
        if (Kind >= 2) QCOMPARE(Result.snapshot_.error_->code_, "invalid-item-result-update");
    }
    void interactionReleasesWorkerButRetainsResourceLane()
    {
        auto A = std::make_shared<Probe>();
        auto B = std::make_shared<Probe>();
        auto C = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto First = Scheduler.Submit(Lane("archive:one"), std::make_unique<ScriptTask>(A, [A](JobStepContext Context) {
            if (A->calls_ == 1) return Prompt();
            if (!Context.answer_ || Context.answer_->choice_ != InteractionChoice::Replace)
                throw std::runtime_error("missing-answer");
            return JobStep{JobState::Completed};
        }));
        QVERIFY(First.HasValue());
        const auto Handle = First.Value();
        QTRY_COMPARE(Scheduler.Snapshot(Handle.id_).Value().state_, JobState::WaitingForUser);
        auto Blocked = Scheduler.Submit(Lane("archive:one"), std::make_unique<ScriptTask>(B));
        auto Independent = Scheduler.Submit(Lane("volume:two"), std::make_unique<ScriptTask>(C));
        QVERIFY(Blocked.HasValue() && Independent.HasValue());
        QVERIFY(Ready(Independent.Value()));
        QCOMPARE(C->calls_.load(), 1);
        QCOMPARE(B->calls_.load(), 0);
        QCOMPARE(Scheduler.Snapshot(Blocked.Value().id_).Value().state_, JobState::Queued);
        const auto Request = *Scheduler.Snapshot(Handle.id_).Value().interaction_;
        QCOMPARE(Scheduler.Reply(Handle.id_, {"old", InteractionChoice::Replace}).Failure().code_, std::string("interaction-expired"));
        QVERIFY(!Scheduler.Reply(Handle.id_, {Request.id_, InteractionChoice::Elevate}).HasValue());
        QVERIFY(Scheduler.Reply(Handle.id_, {Request.id_, InteractionChoice::Replace}).HasValue());
        QVERIFY(Ready(Handle));
        QVERIFY(Ready(Blocked.Value()));
        QCOMPARE(Handle.completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(A->finalizations_.load(), 1);
        QCOMPARE(A->destructions_.load(), 1);
        QVERIFY(!Scheduler.Reply(Handle.id_, {Request.id_, InteractionChoice::Replace}).HasValue());
    }
    void cancelWaitingAndNeverStartedJobs()
    {
        auto A = std::make_shared<Probe>();
        auto B = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto First = Scheduler.Submit(Lane("volume"), std::make_unique<ScriptTask>(A, [](auto) { return Prompt(); }));
        QVERIFY(First.HasValue());
        const auto Handle = First.Value();
        QTRY_COMPARE(Scheduler.Snapshot(Handle.id_).Value().state_, JobState::WaitingForUser);
        auto Second = Scheduler.Submit(Lane("volume"), std::make_unique<ScriptTask>(B));
        QVERIFY(Second.HasValue());
        QVERIFY(Scheduler.Cancel(Second.Value().id_).HasValue());
        QVERIFY(Ready(Second.Value()));
        QCOMPARE(B->calls_.load(), 0);
        QCOMPARE(B->finalizations_.load(), 1);
        QCOMPARE(Second.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        const auto Request = *Scheduler.Snapshot(Handle.id_).Value().interaction_;
        QVERIFY(Scheduler.Reply(Handle.id_, {Request.id_, InteractionChoice::Cancel}).HasValue());
        QVERIFY(Ready(Handle));
        QCOMPARE(A->calls_.load(), 1);
        QCOMPARE(Handle.completion_.get().snapshot_.state_, JobState::Cancelled);
    }
    void pauseBeforeCommitAndCancelAtSafePoint()
    {
        for (const bool CancelInstead : {false, true})
        {
            auto A = std::make_shared<Probe>();
            auto G = std::make_shared<Gate>();
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
            auto Submitted = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [A, G](JobStepContext Context) {
                if (A->calls_ == 1) { G->Enter(); return JobStep{JobState::Committing}; }
                if (!Context.committing_) throw std::runtime_error("commit-phase-required");
                return JobStep{JobState::Completed};
            }));
            QVERIFY(Submitted.HasValue());
            const auto Handle = Submitted.Value();
            QVERIFY(G->entered_.try_acquire_for(2s));
            if (CancelInstead) QVERIFY(Scheduler.Cancel(Handle.id_).HasValue());
            else QVERIFY(Scheduler.Pause(Handle.id_, true).HasValue());
            G->release_.release();
            if (!CancelInstead)
            {
                QTRY_COMPARE(Scheduler.Snapshot(Handle.id_).Value().state_, JobState::Paused);
                QCOMPARE(A->calls_.load(), 1);
                QVERIFY(Scheduler.Pause(Handle.id_, false).HasValue());
            }
            QVERIFY(Ready(Handle));
            QCOMPARE(Handle.completion_.get().snapshot_.state_, CancelInstead ? JobState::Cancelled : JobState::Completed);
            QCOMPARE(A->calls_.load(), CancelInstead ? 1 : 2);
        }
    }
    void committedResultWinsOverLateCancellation()
    {
        auto A = std::make_shared<Probe>();
        auto G = std::make_shared<Gate>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Submitted = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [A, G](JobStepContext Context) {
            if (A->calls_ == 1) return JobStep{JobState::Committing};
            G->Enter();
            if (!Context.committing_ || Context.operation_.stopToken_.stop_possible()
                || Context.operation_.deadline_ != std::chrono::steady_clock::time_point::max())
                throw std::runtime_error("commit-inherited-cancellation");
            JobStep Step{JobState::Completed};
            Step.item_ = ItemOutcome{"file", ItemOutcome::Status::Completed, {}, true, false};
            return Step;
        }));
        QVERIFY(Submitted.HasValue());
        const auto Handle = Submitted.Value();
        QVERIFY(G->entered_.try_acquire_for(2s));
        QVERIFY(Scheduler.Cancel(Handle.id_).HasValue());
        G->release_.release();
        QVERIFY(Ready(Handle));
        const auto& Result = Handle.completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QVERIFY(Result.snapshot_.cancelRequested_);
        QVERIFY(Result.items_.at(0).destinationCommitted_);
        QCOMPARE(A->finalizations_.load(), 1);
    }
    void cancellingPausedCommitCannotBeUndoneByResume()
    {
        auto A = std::make_shared<Probe>();
        auto G = std::make_shared<Gate>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Submitted = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [A, G](auto) {
            if (A->calls_ == 1) { G->Enter(); return JobStep{JobState::Committing}; }
            return JobStep{JobState::Completed};
        }));
        QVERIFY(Submitted.HasValue());
        const auto Handle = Submitted.Value();
        QVERIFY(G->entered_.try_acquire_for(2s));
        QVERIFY(Scheduler.Pause(Handle.id_, true).HasValue());
        G->release_.release();
        QTRY_COMPARE(Scheduler.Snapshot(Handle.id_).Value().state_, JobState::Paused);
        QVERIFY(Scheduler.Cancel(Handle.id_).HasValue());
        Scheduler.Pause(Handle.id_, false); // May already be terminal; never revives commit.
        QVERIFY(Ready(Handle));
        QCOMPARE(Handle.completion_.get().snapshot_.state_, JobState::Cancelled);
        QCOMPARE(A->calls_.load(), 1);
    }
    void multipleLanesAreAcquiredAtomically()
    {
        auto A = std::make_shared<Probe>();
        auto B = std::make_shared<Probe>();
        auto C = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 3);
        auto First = Scheduler.Submit(Lane("destination"), std::make_unique<ScriptTask>(A, [](auto) { return Prompt(); }));
        QVERIFY(First.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(First.Value().id_).Value().state_, JobState::WaitingForUser);
        JobRequest Request;
        Request.resourceLanes_ = {"source", "destination", "source"};
        auto Both = Scheduler.Submit(Request, std::make_unique<ScriptTask>(B));
        auto SourceOnly = Scheduler.Submit(Lane("source"), std::make_unique<ScriptTask>(C));
        QVERIFY(Both.HasValue() && SourceOnly.HasValue());
        QVERIFY(Ready(SourceOnly.Value()));
        QCOMPARE(B->calls_.load(), 0); // No partial acquisition blocks the source-only job.
        QVERIFY(Scheduler.SetLaneLimit("destination", 2).HasValue());
        QVERIFY(Ready(Both.Value()));
        QCOMPARE(B->calls_.load(), 1);
        QVERIFY(!Scheduler.SetLaneLimit("destination", 0).HasValue());
        QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue());
        QVERIFY(Ready(First.Value()));
    }
    void retriesAreBoundedAndReleaseWorker()
    {
        auto A = std::make_shared<Probe>();
        auto B = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        JobRequest Request;
        Request.maxRetries_ = 2;
        Request.initialRetryDelay_ = 100ms;
        Request.maximumRetryDelay_ = 200ms;
        auto Submitted = Scheduler.Submit(Request, std::make_unique<ScriptTask>(A, [A](JobStepContext Context) {
            if (Context.retryAttempt_ != static_cast<unsigned>(A->calls_ - 1)) throw std::runtime_error("retry-count");
            JobStep Step{JobState::Failed};
            Step.error_ = Error{ErrorCategory::Unavailable, "temporary", {}, {}, true};
            Step.retry_ = true;
            return Step;
        }));
        QVERIFY(Submitted.HasValue());
        auto Independent = Scheduler.Submit({}, std::make_unique<ScriptTask>(B));
        QVERIFY(Independent.HasValue());
        QVERIFY(Ready(Independent.Value()));
        QVERIFY(Ready(Submitted.Value()));
        QCOMPARE(A->calls_.load(), 3);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Failed);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.error_->code_, std::string("temporary"));
        auto C = std::make_shared<Probe>();
        auto Permanent = Scheduler.Submit(Request, std::make_unique<ScriptTask>(C, [](auto) {
            JobStep Step{JobState::Failed};
            Step.error_ = Error{ErrorCategory::AccessDenied, "denied"};
            Step.retry_ = true;
            return Step;
        }));
        QVERIFY(Permanent.HasValue() && Ready(Permanent.Value()));
        QCOMPARE(C->calls_.load(), 1);
    }
    void deadlineAndExternalStopWakeInteraction()
    {
        for (const bool ExternalStop : {false, true})
        {
            auto A = std::make_shared<Probe>();
            std::stop_source Stop;
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
            JobRequest Request;
            Request.operation_.stopToken_ = Stop.get_token();
            if (!ExternalStop) Request.operation_.deadline_ = std::chrono::steady_clock::now() + 200ms;
            auto Submitted = Scheduler.Submit(Request, std::make_unique<ScriptTask>(A, [](auto) { return Prompt(); }));
            QVERIFY(Submitted.HasValue());
            QTRY_COMPARE(Scheduler.Snapshot(Submitted.Value().id_).Value().state_, JobState::WaitingForUser);
            if (ExternalStop) Stop.request_stop();
            QVERIFY(Ready(Submitted.Value()));
            QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, ExternalStop ? JobState::Cancelled : JobState::Failed);
            QCOMPARE(A->calls_.load(), 1);
            QCOMPARE(A->finalizations_.load(), 1);
        }
    }
    void cleanupPreservesTheOriginalFailure()
    {
        auto State = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Started = Scheduler.Submit({}, std::make_unique<ScriptTask>(State, [](auto) {
            JobStep Step{JobState::Failed}; Step.error_ = Error{ErrorCategory::StaleRevision, "revision-changed"}; return Step;
        }, std::vector<Error>{{ErrorCategory::NotFound, "win32:2"}}));
        QVERIFY(Started.HasValue() && Ready(Started.Value()));
        const auto& Result = Started.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Failed);
        QCOMPARE(Result.snapshot_.error_->code_, std::string("revision-changed"));
        QCOMPARE(Result.cleanupErrors_.at(0).code_, std::string("win32:2"));
    }
    void partialOutcomesAndCleanupFailureRemainVisible()
    {
        auto A = std::make_shared<Probe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Submitted = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [A](auto) {
            JobStep Step{A->calls_ == 1 ? JobState::Running : JobState::Completed};
            Step.progress_ = JobProgress{100, 200, "file-two"};
            Step.item_ = A->calls_ == 1 ? ItemOutcome{"file-one", ItemOutcome::Status::Completed, {}, true, false}
                : ItemOutcome{"file-two", ItemOutcome::Status::Failed, Error{ErrorCategory::AccessDenied, "delete-source"}, true, false};
            return Step;
        }, std::vector<Error>{{ErrorCategory::AccessDenied, "stage-cleanup"}}));
        QVERIFY(Submitted.HasValue() && Ready(Submitted.Value()));
        const auto& Result = Submitted.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Failed);
        QCOMPARE(Result.snapshot_.completedItems_, 1u);
        QCOMPARE(Result.snapshot_.failedItems_, 1u);
        QCOMPARE(Result.snapshot_.progress_.bytesDone_, 100u);
        QCOMPARE(Result.items_.size(), 2u);
        QVERIFY(Result.items_[1].destinationCommitted_);
        QVERIFY(!Result.items_[1].sourceRemoved_);
        QCOMPARE(Result.items_[1].error_->code_, std::string("delete-source"));
        QCOMPARE(Result.cleanupErrors_.at(0).code_, std::string("stage-cleanup"));
        QCOMPARE(A->finalizedAs_.load(), JobState::Failed);
    }
    void invalidStepsExceptionsAndBudgets()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 1);
        for (const int Mode : {0, 1, 2, 3, 4, 5})
        {
            auto A = std::make_shared<Probe>();
            JobRequest Request;
            Request.maxItemResults_ = 1;
            auto Submitted = Scheduler.Submit(Request, std::make_unique<ScriptTask>(A, [Mode, A](auto) -> JobStep {
                if (Mode == 0) throw std::runtime_error("provider-threw");
                if (Mode == 1) return JobStep{static_cast<JobState>(255)};
                if (Mode == 2) return JobStep{JobState::WaitingForUser};
                if (Mode == 5) return A->calls_ == 1 ? JobStep{JobState::Committing} : Prompt();
                JobStep Step{JobState::Running};
                Step.item_ = ItemOutcome{"file"};
                if (Mode == 4)
                {
                    Step.retry_ = true;
                    Step.error_ = Error{ErrorCategory::Unavailable, "transient", {}, {}, true};
                }
                return Step;
            }));
            QVERIFY(Submitted.HasValue() && Ready(Submitted.Value()));
            QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Failed);
            QCOMPARE(A->finalizations_.load(), 1);
            auto Full = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>()));
            QCOMPARE(Full.Failure().category_, ErrorCategory::BudgetExceeded);
            QVERIFY(Scheduler.Forget(Submitted.Value().id_).HasValue());
            QVERIFY(!Scheduler.Snapshot(Submitted.Value().id_).HasValue());
        }
    }
    void reentrantObserversAndShutdown()
    {
        auto Hub = std::make_shared<hc::commands::EventHub>();
        auto Executor = std::make_shared<InlineExecutor>();
        auto A = std::make_shared<Probe>();
        std::atomic<int> Observations{0};
        std::atomic<bool> ReentrantSnapshot{true};
        JobScheduler Scheduler(Hub, 2);
        auto Subscription = Hub->Subscribe("", Executor, [&](const auto& Event) {
            ReentrantSnapshot = ReentrantSnapshot && Scheduler.Snapshot(Event.causationId_).HasValue();
            ++Observations;
        });
        QVERIFY(Subscription.HasValue());
        auto Submitted = Scheduler.Submit({}, std::make_unique<ScriptTask>(A, [](auto) { return Prompt(); }));
        QVERIFY(Submitted.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Submitted.Value().id_).Value().state_, JobState::WaitingForUser);
        Scheduler.Shutdown();
        QVERIFY(Ready(Submitted.Value()));
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        QVERIFY(ReentrantSnapshot.load());
        QVERIFY(Observations >= 3);
        QCOMPARE(A->finalizations_.load(), 1);
        QVERIFY(!Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>())).HasValue());
        Scheduler.Shutdown();
    }
    void externalJobsFollowTheirOwner()
    {
        struct Owner final : IExternalJob
        {
            std::vector<JobControl> controls_;
            std::vector<InteractionAnswer> answers_;
            void Control(JobControl Action) override { controls_.push_back(Action); }
            void Reply(InteractionAnswer Answer) override { answers_.push_back(std::move(Answer)); }
        };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16);
        const auto Remote = std::make_shared<Owner>();
        QVERIFY(!Scheduler.Attach(Lane("claimed"), Remote).HasValue());
        QVERIFY(!Scheduler.Attach({}, nullptr).HasValue());
        const auto Handle = Scheduler.Attach({}, Remote);
        QVERIFY(Handle.HasValue());
        const auto Id = Handle.Value().id_;
        const auto Now = [&] { return Scheduler.Snapshot(Id).Value(); };
        QVERIFY(Now().external_);
        QVERIFY(Scheduler.Report(Id, [](JobSnapshot& S) { S.state_ = JobState::Running; S.progress_.bytesDone_ = 5; S.bytesPerSecond_ = 7; }).HasValue());
        QCOMPARE(Now().state_, JobState::Running);
        QCOMPARE(Now().bytesPerSecond_, 7.0);
        // It holds no worker or background slot.
        auto Local = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>()));
        QVERIFY(Local.HasValue() && Ready(Local.Value()));
        QCOMPARE(Local.Value().completion_.get().snapshot_.state_, JobState::Completed);
        // A request changes nothing until the owner reports.
        QVERIFY(Scheduler.Control({Id}, JobControl::Pause).HasValue());
        QCOMPARE(Now().state_, JobState::Running);
        QCOMPARE(Remote->controls_, std::vector{JobControl::Pause});
        QVERIFY(Scheduler.Report(Id, [](JobSnapshot& S) {
            S.state_ = JobState::WaitingForUser;
            S.interaction_ = InteractionRequest{"question", InteractionKind::Overwrite, {}, {InteractionChoice::Replace, InteractionChoice::Cancel}};
        }).HasValue());
        QVERIFY(!Scheduler.Reply(Id, {"question", InteractionChoice::Skip}).HasValue());
        QVERIFY(Scheduler.Reply(Id, {"question", InteractionChoice::Replace}).HasValue());
        QCOMPARE(Remote->answers_.size(), size_t(1));
        QVERIFY(!Now().interaction_);
        // Only Complete ends it, once.
        QVERIFY(Scheduler.Report(Id, [](JobSnapshot& S) { S.state_ = JobState::Completed; }).HasValue());
        QVERIFY(!IsTerminal(Now().state_));
        QVERIFY(!Scheduler.Complete(Id, JobState::Running).HasValue());
        QVERIFY(Scheduler.Complete(Id, JobState::Completed, {{"a", ItemOutcome::Status{}}}).HasValue());
        QVERIFY(!Scheduler.Complete(Id, JobState::Failed).HasValue());
        QVERIFY(!Scheduler.Report(Id, [](JobSnapshot&) {}).HasValue());
        QVERIFY(Ready(Handle.Value()));
        QCOMPARE(Handle.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(Handle.Value().completion_.get().items_.size(), size_t(1));
        // Closing this process leaves the work of the other side alone.
        const auto Left = Scheduler.Attach({}, Remote);
        QVERIFY(Left.HasValue());
        const auto Controls = Remote->controls_.size();
        Scheduler.Shutdown();
        QCOMPARE(Remote->controls_.size(), Controls);
        QVERIFY(!IsTerminal(Scheduler.Snapshot(Left.Value().id_).Value().state_));
    }
    void completedHistoryKeepsLiveSchedulingResponsive()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2, 256);
        std::vector<std::string> History;
        for (int Index = 0; Index < 128; ++Index) {
            auto Done = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(Done.HasValue());
            QVERIFY(Ready(Done.Value())); QCOMPARE(Done.Value().completion_.get().snapshot_.state_, JobState::Completed);
            History.push_back(Done.Value().id_);
        }
        auto Running = std::make_shared<Probe>();
        auto Live = Scheduler.Submit({}, std::make_unique<ScriptTask>(Running, [](JobStepContext) {
            JobStep Step{JobState::Running}; Step.deferFor_ = 1ms; return Step;
        })); QVERIFY(Live.HasValue());
        auto Fast = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(Fast.HasValue());
        QVERIFY(Ready(Fast.Value())); QCOMPARE(Fast.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(Scheduler.Cancel(Live.Value().id_).HasValue()); QVERIFY(Ready(Live.Value()));
        QCOMPARE(Live.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        for (const auto& Id : History) { QVERIFY(Scheduler.Snapshot(Id).HasValue()); QVERIFY(Scheduler.Forget(Id).HasValue()); }
        auto Final = Scheduler.Submit({}, std::make_unique<ScriptTask>(std::make_shared<Probe>())); QVERIFY(Final.HasValue()); QVERIFY(Ready(Final.Value()));
    }
};

QTEST_GUILESS_MAIN(JobTests)
#include "tstJobs.moc"
