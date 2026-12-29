#pragma once

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/fileJobInteraction.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/recycle/recycleUi.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"
#include "HyperCommander/UIs/dlgMain.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include <QPushButton>
#include "HyperCommander/UIs/workspaceManager.hpp"
#include "HyperCommander/UIs/workspacePage.hpp"
#include <QTemporaryDir>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAction>
#include <QWidget>
#include <QtTest>

// 등록과 명령 수명만 시험한다. 두 번째 창은 화면에 표시하지 않는다.
struct CommandWindowTests
{
    static void SharedSession(QMainUI* Main)
    {
        auto& App = Main->Windows();
        auto* Bridge = &App.Commands();
        auto* Host = Bridge->Viewers();
        auto* Jobs = Bridge->FileJobs();
        auto* Writer = App.Writer();
        auto* Shell = App.Shell();
        auto* Current = Main->Workspaces()->Current();
        auto Second = std::make_unique<QMainUI>();
        QCOMPARE(App.All().size(), 1);
        QVERIFY(QMetaObject::invokeMethod(Second.get(), "initialize", Qt::DirectConnection));
        QCOMPARE(App.All().size(), 2);
        QCOMPARE(Main->Workspaces()->List(), Second->Workspaces()->List());
        QCOMPARE(Main->Drafts(), Second->Drafts());
        QCOMPARE(App.Writer(), Writer);
        QCOMPARE(App.Shell(), Shell);
        QCOMPARE(App.Commands().FileJobs(), Jobs);
        QCOMPARE(App.Commands().Viewers(), Host);
        QVERIFY(Bridge->For(Second.get()) && Bridge->For(Main) != Bridge->For(Second.get()));
        QCOMPARE(Second->findChildren<QPushButton*>("hc.jobs.indicator").size(), 1);
        auto* Page = Second->Workspaces()->Current();
        QVERIFY(Current != Page);
        const auto Id = Page->Id();
        QPointer<QObject> Tree = Page->Panels();
        QVERIFY(Tree);
        // 실제 운영체제에 종료를 요청하지 않고, 앱에 온 세션 종료와 취소를 재현한다.
        MSG Native{reinterpret_cast<HWND>(Main->winId()), WM_QUERYENDSESSION, 0};
        qintptr Result = 0;
        (void)App.nativeEventFilter("windows_generic_MSG", &Native, &Result);
        const bool Both = Main->SessionEnding() && Second->SessionEnding();
        Native.message = WM_ENDSESSION;
        (void)App.nativeEventFilter("windows_generic_MSG", &Native, &Result);
        QVERIFY(Both && !Main->SessionEnding() && !Second->SessionEnding());
        QVERIFY(Second->close());
        Second.reset();
        QCOMPARE(App.All().size(), 1);
        QCOMPARE(App.Recent(), Main);
        QCOMPARE(Main->Workspaces()->Current(), Current);
        // 분리 창을 닫으면 목록에서 빠지고, 되돌릴 동안 트리는 이 창에 남는다.
        QVERIFY(!Main->Workspaces()->Find(Id));
        QCOMPARE(Page->Attached(), Main);
        QVERIFY(Tree && Tree == Page->Panels());
        QCOMPARE(App.Commands().FileJobs(), Jobs);
        QCOMPARE(App.Commands().Viewers(), Host);
        QCOMPARE(App.Writer(), Writer);
        QCOMPARE(Main->findChildren<QPushButton*>("hc.jobs.indicator").size(), 1);
    }

    static void AbsolutePath(QWidget*)
    {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        const auto Origin = Bridge->CaptureOrigin();
        QVERIFY(Origin.model_);
        QTemporaryDir Directory;
        QVERIFY(Directory.isValid());
        for (const bool Path : {true, false}) {
            auto Future = Path ? Bridge->Dispatch("hc.navigate.path", {{"path", Directory.path()}}, "test")
                               : Bridge->Dispatch("hc.navigate.refresh", {}, "test");
            // 이 탭의 직전 목록 읽기가 버스보다 먼저 끝났다.
            Origin.model_->setProperty("hc.snapshotLocation", "previous-read");
            QTRY_VERIFY(Future.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
            const auto Answer = Future.get();
            if (Origin.model_ && Origin.model_->property("hc.snapshotLocation") == "previous-read")
                Origin.model_->setProperty("hc.snapshotLocation", Origin.location_);
            QVERIFY(Answer.HasValue());
            QTRY_VERIFY(Origin.model_ && !Origin.model_->IsLoading());
        }
    }

    static void BatchSelection(QWidget* Main)
    {
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Window = Bridge->For(Main);
        const auto Origin = Bridge->CaptureOrigin();
        QVERIFY(Origin.model_ && Origin.panel_);
        hc::commands::CommandInvocation Request;
        Request.id_ = "hc.file.batchRename";
        Request.context_ = Bridge->Capture();
        Request.parameters_["preset"] = std::string("multi-window");
        CommandScope Scope(*Bridge, Origin);
        Window->activePanel_.clear();
        const auto Answer = Bridge->execute(Request);
        Window->activePanel_ = Origin.panel_;
        QVERIFY(!Answer.HasValue());
    }

    static void RecycleLifetime(QWidget*)
    {
        int Delivered = 0;
        auto Ui = std::make_unique<hc::recycle::RecycleUi>(nullptr, nullptr);
        auto Done = Ui->WhileOpen([&](const hc::operations::JobResult&) { ++Delivered; });
        Done({});
        QCOMPARE(Delivered, 1);
        Ui.reset();
        Done({});
        QCOMPARE(Delivered, 1);
    }

    static void Interaction(QWidget*)
    {
        using namespace hc::operations;
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Jobs = Bridge->FileJobs();
        QWidget Second;
        auto* Other = Bridge->Attach(&Second);
        JobSnapshot Snapshot;
        Snapshot.id_ = "owner-test";
        Snapshot.state_ = JobState::WaitingForUser;
        Snapshot.metadata_.kind_ = JobKind::Copy;
        InteractionRequest Ask;
        Ask.id_ = "response";
        Ask.kind_ = InteractionKind::RetryFailure;
        Ask.reason_ = "win32:5";
        Ask.choices_ = {InteractionChoice::Skip, InteractionChoice::Cancel};
        Snapshot.interaction_ = Ask;
        Bridge->jobOrigins_[Snapshot.id_] = {Other};
        Jobs->showInteraction(Snapshot);
        QVERIFY(Jobs->interaction_);
        const bool RightWindow = Jobs->interaction_->parentWidget() == &Second;
        Jobs->interaction_->Dismiss();
        Jobs->interaction_.clear();
        Bridge->jobOrigins_.erase(Snapshot.id_);
        QVERIFY(RightWindow);
    }

    static void JobWorkspace(QWidget*)
    {
        using namespace hc::operations;
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Ui = Bridge->Workspaces();
        auto* Jobs = Bridge->FileJobs();
        auto* Page = Ui->manager_->Current();
        // 다른 창에서 마지막에 방문한 위치는 이 작업의 출처가 아니다.
        const auto Old = Ui->visits_;
        Ui->visits_.append({std::chrono::steady_clock::now(), "unrelated-page", "other"});
        struct Waiting final : IJobTask {
            JobStep Advance(JobStepContext) override { return JobStep{JobState::Completed}; }
            std::vector<hc::storage::Error> Finalize(JobState) override { return {}; }
        };
        PreparedJob Job;
        Job.request_.deferred_ = true;
        Job.request_.resourceLanes_ = {"multi-window-origin"};
        Job.request_.metadata_.kind_ = JobKind::Copy;
        Job.task_ = std::make_unique<Waiting>();
        auto Started = Jobs->Submit(std::move(Job), "owner", {}, {}, true, false);
        QVERIFY(Started.HasValue());
        const auto Id = Started.Value().id_;
        const auto Mark = Ui->mark(Page);
        Ui->visits_ = Old;
        (void)Jobs->Scheduler().Cancel(Id);
        QTRY_VERIFY(!Jobs->IsUiPending(Id));
        QCOMPARE(Mark.job_, Id);
    }

    static void Scope(QWidget* Main)
    {
        auto* Commands = TyStCommandMgr::GetInstance();
        auto* Bridge = Commands->Bridge();
        QVERIFY(Bridge);
        auto* First = Bridge->For(Main);
        QVERIFY(First);
        QCOMPARE(First, Commands->Ensure(Main));
        const auto Count = Bridge->windows_.size();
        auto Second = std::make_unique<QWidget>();
        auto* Other = Bridge->Attach(Second.get());
        QVERIFY(Other && Other != First);
        QCOMPARE(Bridge->Attach(Second.get()), Other);
        QCOMPARE(Bridge->windows_.size(), Count + 1);
        auto* Child = new QWidget(Second.get());
        QCOMPARE(Bridge->For(Child), Other);
        QObject Unrelated;
        QVERIFY(!Bridge->For(&Unrelated));
        QVERIFY(!Bridge->ExecuteFrom(&Unrelated, "hc.file.copy"));
        auto* Original = First->Action("hc.file.copy");
        QVERIFY(Original);
        const auto Enabled = Original->isEnabled();
        auto* Local = new QAction(Other);
        Other->actions_.insert("hc.file.copy", Local);
        Local->setCheckable(true);
        Local->setChecked(!Original->isChecked());
        Local->setEnabled(!Enabled);
        QVERIFY(Local != Original && Local->isChecked() != Original->isChecked());
        QVERIFY(Local->isEnabled() != Original->isEnabled());
        CommandScope Outer(*Bridge, {First});
        bool Called = false;
        CommandOrigin Weak;
        QVERIFY(Bridge->RunFrom(Child, [&](CommandWindow*) {
            QCOMPARE(Commands->GetMainUI(), Second.get());
            QCOMPARE(Bridge->Action("hc.file.copy"), Local);
            Weak = Bridge->CaptureOrigin();
            QObject::connect(Local, &QAction::triggered, Other, Bridge->onWindow([&] {
                Called = Bridge->Current() == Other;
                Bridge->RunFrom(Main, [&](CommandWindow*) { QCOMPARE(Bridge->Current(), First); });
                QCOMPARE(Bridge->Current(), Other);
            }));
        }));
        QCOMPARE(Bridge->Current(), First);
        Local->setEnabled(true);
        Local->trigger();
        QVERIFY(Called);
        QCOMPARE(Bridge->Action("hc.file.copy"), Original);
        QCOMPARE(Original->isEnabled(), Enabled);
        {
            CommandScope Nested(*Bridge, Weak);
            Second.reset();
            QVERIFY(!Weak.window_);
            QVERIFY(!Bridge->Current());
            QVERIFY(!Bridge->Action("hc.file.copy"));
            QCOMPARE(Bridge->NotifyAt(Weak), First);
        }
        QCOMPARE(Bridge->windows_.size(), Count);
        QCOMPARE(Bridge->Current(), First);
        QCOMPARE(Commands->Bridge(), Bridge);
    }

    static void JobOrigin(QWidget* Main)
    {
        using namespace hc::operations;
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        QVERIFY(Bridge);
        auto* First = Bridge->For(Main);
        QVERIFY(First);
        auto* Jobs = Bridge->FileJobs();
        QVERIFY(Jobs && Jobs->notificationWindow_);
        auto Second = std::make_unique<QWidget>();
        auto* Other = Bridge->Attach(Second.get());
        auto* Action = First->Action("hc.navigate.refresh");
        QVERIFY(Action);
        const auto Before = Bridge->origins_.size();
        const auto Pending = Bridge->jobOrigins_.size();
        const auto Correlation = QUuid::createUuid().toString(QUuid::Id128).toStdString();
        hc::commands::CommandInvocation Invocation;
        Invocation.id_ = "hc.navigate.refresh";
        Invocation.permissions_.insert("navigation");
        Invocation.context_ = Bridge->Capture();
        Invocation.correlationId_ = Correlation;
        QVERIFY(!Invocation.context_.tabId_.empty());
        struct Instant final : IJobTask {
            JobStep Advance(JobStepContext) override { return JobStep{JobState::Completed}; }
            std::vector<hc::storage::Error> Finalize(JobState) override { return {}; }
        };
        hc::storage::Task<hc::commands::CommandOutcome> Future;
        std::string Id;
        {
            CommandScope Scope(*Bridge, {Other});
            Future = Bridge->DispatchInvocation(std::move(Invocation));
            QVERIFY(Bridge->origins_.contains(Correlation));
            PreparedJob Job;
            Job.request_.resourceLanes_ = {"multi-window-test"};
            Job.request_.metadata_.kind_ = JobKind::Copy;
            Job.task_ = std::make_unique<Instant>();
            auto Submitted = Jobs->Submit(std::move(Job), QStringLiteral("multi-window-test"), {}, {}, true, false);
            QVERIFY(Submitted.HasValue());
            Id = Submitted.Value().id_;
            QCOMPARE(Jobs->notificationWindow_(Id), Second.get());
            QVERIFY(Bridge->jobOrigins_.contains(Id));
        }
        QCOMPARE(Bridge->Current(), First);
        QCOMPARE(Jobs->notificationWindow_(Id), Second.get());
        Second.reset();
        QCOMPARE(Jobs->notificationWindow_(Id), Main);
        QTRY_VERIFY(Future.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
        const auto Result = Future.get();
        QVERIFY(!Result.HasValue());
        QCOMPARE(Result.Failure().code_, std::string("tab-closed"));
        QTRY_VERIFY(!Bridge->origins_.contains(Correlation));
        QTRY_VERIFY(!Jobs->IsUiPending(Id));
        QTRY_VERIFY(!Bridge->jobOrigins_.contains(Id));
        QCOMPARE(Bridge->origins_.size(), Before);
        QCOMPARE(Bridge->jobOrigins_.size(), Pending);
        QCOMPARE(Bridge->Current(), First);
    }
};
