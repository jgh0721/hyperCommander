#include "stdafx.h"
#include "tstFileJobService.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/jobs/fileJobService.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QWidget>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc::operations;
namespace {
    class TestJob final : public IJobTask
    {
    public:
        JobStep Advance(JobStepContext Context) override
        {
            if (Context.answer_) return JobStep{JobState::Completed};
            JobStep Step{JobState::WaitingForUser};
            Step.interaction_ = InteractionRequest{{}, InteractionKind::Overwrite, {}, {InteractionChoice::Replace}};
            return Step;
        }
        std::vector<Error> Finalize(JobState) override { return {}; }
    };
    PreparedJob job(const QString& Path)
    {
        JobRequest Request;
        Request.metadata_.source_ = Path.toStdString();
        Request.resourceLanes_ = {"path:" + Path.toStdString()};
        return {std::move(Request), std::make_unique<TestJob>()};
    }
}

void FileJobServiceTests::lifetime()
{
    QStandardPaths::setTestModeEnabled(true);
    auto Events = FileJobService::Events();
    auto Service = FileJobService::Acquire(Events, false, false, 2);
    Service->Attach();
    auto Job = Service->Submit(job(QDir::tempPath()));
    QVERIFY(Job.HasValue());
    int Callbacks = 0;
    {
        QWidget Window;
        QFutureWatcher<FileJobService::Recovery> Watcher;
        connect(&Watcher, &QFutureWatcher<FileJobService::Recovery>::finished, &Window, [&] { ++Callbacks; });
        Watcher.setFuture(Service->Recovered());
        Watcher.waitForFinished();
    }
    QCoreApplication::processEvents();
    QCOMPARE(Callbacks, 0);
    auto Recovery = Service->Recovered();
    Recovery.waitForFinished();
    Service->Detach();
    auto* Original = Service.get();
    Service.reset();
    auto Again = FileJobService::Acquire(Events, false, false, 2);
    Again->Attach();
    QCOMPARE(Again.get(), Original);
    QVERIFY(Again->Recovered().isFinished());
    QVERIFY(Again->Recovered().result().HasValue());
    QCOMPARE(Again->Scheduler().Handles().size(), 1u);
    QVERIFY(Again->Scheduler().Cancel(Job.Value().id_).HasValue());
    QCOMPARE(Job.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
    Again->Detach();
}

void FileJobServiceTests::headless()
{
    QTemporaryDir Dir;
    QFile File(Dir.filePath("test"));
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.close();
    FileJobService Service(FileJobService::Events(), Dir.path(), false, false, 2);
    Service.Recovered().waitForFinished();
    auto Job = Service.Submit(job(File.fileName()));
    QVERIFY(Job.HasValue());
    auto Id = Job.Value().id_;
    QTRY_COMPARE(Service.Scheduler().Snapshot(Id).Value().state_, JobState::WaitingForUser);
    QVERIFY(QFile::exists(Dir.filePath(QString::fromStdString(Id) + ".hold")));
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.write("other");
    File.close();
    Service.Attach();
    const auto Prompt = Service.Scheduler().Snapshot(Id).Value().interaction_;
    QVERIFY(Service.Reply(Id, {Prompt->id_, InteractionChoice::Replace}).HasValue());
    const auto Result = Job.Value().completion_.get();
    QVERIFY(Result.snapshot_.error_);
    QCOMPARE(Result.snapshot_.error_->code_, "question-stale");
    Service.Detach();
}

void FileJobServiceTests::playback()
{
    QTemporaryDir Dir;
    FileJobService Service(FileJobService::Events(), Dir.path(), false, false, 2);
    Service.Attach();
    auto& Scheduler = Service.Scheduler();
    auto Path = Dir.filePath("song.mp3");
    auto Reader = Scheduler.TryReadPath(Path.toStdString());
    QVERIFY(Reader);
    auto Move = Service.Submit(job(Dir.path())).Value();
    QTRY_VERIFY(Scheduler.Snapshot(Move.id_).Value().wait_.IsPathConflict());
    Reader.reset();
    QTRY_COMPARE(Scheduler.Snapshot(Move.id_).Value().state_, JobState::WaitingForUser);
    QVERIFY(!Scheduler.TryReadPath(Path.toStdString()));
    auto Write = Service.Submit(job(Path)).Value();
    QTRY_VERIFY(Scheduler.Snapshot(Write.id_).Value().wait_.IsPathConflict());
    Scheduler.Cancel(Move.id_);
    QTRY_COMPARE(Scheduler.Snapshot(Write.id_).Value().state_, JobState::WaitingForUser);
    Scheduler.Cancel(Write.id_);
    Write.completion_.wait();
    Service.Detach();
}

QTEST_MAIN(FileJobServiceTests)
