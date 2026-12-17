#include "stdafx.h"
#include "tstCompanion.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/meta/companionJob.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc::meta;
using namespace hc::operations;
using namespace hc::storage;

namespace
{
    bool put(const QString& Path,QByteArray Bytes="data")
    {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes)==Bytes.size();
    }
    JobResult runJob(PreparedJob Job)
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Started=Scheduler.Submit(std::move(Job.request_),std::move(Job.task_));
        if (!Started.HasValue()) { qWarning()<<Started.Failure().code_.c_str(); return {}; }
        if (Started.Value().completion_.wait_for(std::chrono::seconds(10))!=std::future_status::ready) return {};
        auto Result=Started.Value().completion_.get();
        if (Result.snapshot_.error_) qWarning()<<Result.snapshot_.error_->code_.c_str();
        for (const auto& Item:Result.items_) if (Item.error_) qWarning()<<Item.error_->code_.c_str();
        return Result;
    }
    class Manifest final : public ISelectionManifest
    {
    public:
        std::vector<EntrySnapshot> entries_;
        std::shared_ptr<IStorageProvider> reader_=MakeNativeReadProvider(LocatorKind::Local);
        std::shared_ptr<IStorageProvider> Provider() const override { return reader_; }
        std::uint64_t Count() const override { return entries_.size(); }
        Result<EntryPage> Read(std::uint64_t Offset,std::size_t Limit,const OperationContext&) const override
        {
            if (Limit>64) return Error{ErrorCategory::InvalidRequest,"page-limit"};
            const auto End=std::min(Offset+Limit,Count());
            return EntryPage{{entries_.begin()+Offset,entries_.begin()+End},{},End==Count()};
        }
    };
}

void CompanionTests::matching()
{
    QTemporaryDir Dir;
    for (auto Name:{"a.cr3","a.JPG","a.xmp","a.cr3.xmp","a.cue","a.txt","b.mkv","b.ko.srt","b.en.forced.srt","b.idx","b.sub"})
        QVERIFY(put(Dir.filePath(Name)));
    const auto Raw=Dir.filePath("a.cr3"),Xmp=Dir.filePath("a.xmp"),Jpg=Dir.filePath("a.JPG"),Movie=Dir.filePath("b.mkv");
    QVERIFY(SetFileAttributesW(QDir::toNativeSeparators(Xmp).toStdWString().c_str(),FILE_ATTRIBUTE_HIDDEN));
    QCOMPARE(CompanionPlanner::Plan({{Raw}},hc::operations::FileOperation::Copy).count_,2);
    for (auto Op:{hc::operations::FileOperation::Move,hc::operations::FileOperation::Delete,hc::operations::FileOperation::Rename}) {
        const auto Plan=CompanionPlanner::Plan({{Raw}},Op);
        QCOMPARE(Plan.count_,1);
        QCOMPARE(Plan.warnings_.size(),1);
        QCOMPARE(Plan.groups_[0].members_[0].path_,Raw+".xmp");
    }
    QCOMPARE(CompanionPlanner::Plan({{Raw},{Jpg}},hc::operations::FileOperation::Delete).count_,2);
    QCOMPARE(CompanionPlanner::Plan({{Xmp}},hc::operations::FileOperation::Delete).count_,0);
    QCOMPARE(CompanionPlanner::Plan({{Dir.path(),{},true},{Movie}},hc::operations::FileOperation::Delete).groups_.size(),1);
    QCOMPARE(CompanionPlanner::Plan({{Movie}},hc::operations::FileOperation::Copy,{{"copy",false}}).count_,0);
    QCOMPARE(CompanionPlanner::Plan({{Raw}},hc::operations::FileOperation::Copy,{{"groups",QJsonArray{"cue","rawJpeg"}}}).count_,2);
    auto Plan=CompanionPlanner::Plan({{Movie,Dir.filePath("new.mkv")}},hc::operations::FileOperation::Rename);
    QCOMPARE(Plan.count_,4);
    QVERIFY(put(Dir.filePath("new.ko.srt")));
    QVERIFY(CompanionPlanner::Reserve(Plan,CompanionConflict::Number,true));
    QCOMPARE(Plan.groups_[0].primary_.target_,Dir.filePath("new (2).mkv"));
    for (const auto& Item:Plan.groups_[0].members_) QCOMPARE(Item.target_,Dir.filePath("new (2)")+Item.suffix_);
    auto Unknown=CompanionPlanner::Plan({{Dir.filePath("none/missing.jpg")}},hc::operations::FileOperation::Delete);
    QVERIFY(Unknown.warnings_.size()==1 && !Unknown.count_);
}

void CompanionTests::manifest()
{
    QTemporaryDir Dir;
    auto Selection=std::make_shared<Manifest>();
    for (int I=0;I<65;++I) {
        const auto Name=I==64 ? QString("63.xmp") : QString::number(I)+".png";
        QVERIFY(put(Dir.filePath(Name)));
        auto Item=Selection->reader_->Resolve({LocatorKind::Local,Dir.filePath(Name).toStdString()},{}).get();
        QVERIFY(Item.HasValue());
        Selection->entries_.push_back(Item.Value());
    }
    FileOperationRequest Request;
    Request.selection_=Selection;
    auto Sources=CompanionPlanner::Sources(Request,{});
    QVERIFY(Sources.HasValue());
    const auto Plan=CompanionPlanner::Plan(CompanionPlanner::Inputs(Request,Sources.Value()),hc::operations::FileOperation::Copy);
    QCOMPARE(Plan.folders_,1);
    QCOMPARE(Plan.groups_.size(),64);
    QCOMPARE(Plan.count_,1);
    QCOMPARE(Plan.groups_.last().members_.first().selected_,64);
    Request.sources_=Sources.Value();
    QVERIFY(!CompanionPlanner::Sources(Request,{}).HasValue());
}

void CompanionTests::rename()
{
    using namespace hc::filetools;
    QTemporaryDir Dir,Journal;
    for (auto Base:{"a","b","c"}) for (auto Suffix:{".png",".xmp"}) QVERIFY(put(Dir.filePath(QString(Base)+Suffix),Base));
    QList<RenameRow> Rows;
    QList<CompanionInput> Inputs;
    for (const auto& Names:QStringList{"ab","ba","cC"}) {
        const auto From=Dir.filePath(Names.left(1)+".png"),To=Dir.filePath(Names.right(1)+".png");
        Inputs.append({From,To,false,int(Rows.size())});
        Rows.append(RenameRow{Inspect(From),To,{}});
    }
    auto Plan=CompanionPlanner::Plan(Inputs,hc::operations::FileOperation::Rename);
    QCOMPARE(Plan.conflicts_,0);
    QVERIFY(CompanionPlanner::Reserve(Plan,CompanionConflict::Number,true));
    auto All=companionRows(Plan,Rows);
    QVERIFY(All.HasValue());
    QCOMPARE(All.Value().size(),6);
    auto Job=PrepareBatchRename(Journal.path(),All.Value());
    QVERIFY(Job.HasValue());
    QCOMPARE(runJob(std::move(Job.Value())).snapshot_.state_,JobState::Completed);
    auto History=ReadRenameHistory(Journal.path());
    QVERIFY(History.HasValue());
    QCOMPARE(History.Value().size(),1);
    QCOMPARE(History.Value().first().count_,6);
    QVERIFY(QDir(Dir.path()).entryList().contains("C.xmp"));
    auto Undo=PrepareRenameUndo(Journal.path(),History.Value().first().id_);
    QVERIFY(Undo.HasValue());
    QCOMPARE(runJob(std::move(Undo.Value())).snapshot_.state_,JobState::Completed);
    QVERIFY(QDir(Dir.path()).entryList().contains("c.xmp"));
    // A single rename reuses the same journal. Changing just the extension
    // renames the appended form and leaves the stem form in place.
    const auto Primary=Dir.filePath("a.png");
    QVERIFY(put(Primary+".xmp"));
    auto Reader=MakeNativeReadProvider(LocatorKind::Local);
    auto Writer=MakeNativeWritableStorage(LocatorKind::Local,Reader);
    auto Selected=Reader->Resolve({LocatorKind::Local,Primary.toStdString()},{}).get();
    QVERIFY(Selected.HasValue());
    FileOperationRequest Request;
    Request.operation_=hc::operations::FileOperation::Rename;
    Request.correlationId_="inline-rename";
    Request.sources_={{Selected.Value(),Reader,Writer}};
    Request.destination_={LocatorKind::Local,Dir.filePath("a.jpg").toStdString()};
    Request.destinationWriter_=Writer;
    auto Single=CompanionPlanner::Plan(CompanionPlanner::Inputs(Request,Request.sources_),Request.operation_);
    QVERIFY(CompanionPlanner::Reserve(Single,CompanionConflict::Number,true));
    auto Edit=prepareCompanions(Request,Request.sources_,Single,CompanionConflict::Number,{},Journal.path());
    QVERIFY(Edit.HasValue());
    QCOMPARE(Edit.Value().request_.correlationId_,Request.correlationId_);
    QCOMPARE(runJob(std::move(Edit.Value())).snapshot_.state_,JobState::Completed);
    QVERIFY(QFileInfo::exists(Dir.filePath("a.jpg.xmp")) && QFileInfo::exists(Dir.filePath("a.xmp")));
}

void CompanionTests::execute_data()
{
    QTest::addColumn<int>("Mode");
    int I=0;
    for (auto Name:{"copy","move","delete","skip","number","partial","cancel"}) QTest::newRow(Name)<<I++;
}

void CompanionTests::execute()
{
    QFETCH(int,Mode);
    QTemporaryDir From,To;
    const auto Main=From.filePath("a.mp3"),Side=From.filePath("a.lrc");
    QVERIFY(put(Main) && put(Side));
    FileOperationRequest Request;
    Request.operation_=Mode==1 ? hc::operations::FileOperation::Move : Mode==2 ? hc::operations::FileOperation::Delete : hc::operations::FileOperation::Copy;
    auto Reader=MakeNativeReadProvider(LocatorKind::Local);
    auto Writer=MakeNativeWritableStorage(LocatorKind::Local,Reader);
    auto Entry=Reader->Resolve({LocatorKind::Local,Main.toStdString()},{}).get();
    QVERIFY(Entry.HasValue());
    Request.sources_={{Entry.Value(),Reader,Writer}};
    if (Mode!=2) { Request.destination_={LocatorKind::Local,To.path().toStdString()}; Request.destinationWriter_=Writer; }
    if (Mode==3 || Mode==4) QVERIFY(put(To.filePath("a.lrc")));
    auto Plan=CompanionPlanner::Plan(CompanionPlanner::Inputs(Request,Request.sources_),Request.operation_);
    QCOMPARE(Plan.count_,1);
    auto Policy=Mode==3 ? CompanionConflict::Skip : CompanionConflict::Number;
    QVERIFY(CompanionPlanner::Reserve(Plan,Policy,false));
    if (Mode==0) {
        auto Filtered=Request;
        Filtered.includePattern_="*.wav";
        QVERIFY(CompanionPlanner::Inputs(Filtered,Filtered.sources_).isEmpty());
        QVERIFY(QFile::rename(Side,From.filePath("original.lrc")));
        QVERIFY(put(Side,"another"));
        QVERIFY(!prepareCompanions(Request,Request.sources_,Plan,Policy,{}).HasValue());
        QVERIFY(QFile::remove(Side));
        QVERIFY(QFile::rename(From.filePath("original.lrc"),Side));
    }
    auto Job=prepareCompanions(Request,Request.sources_,Plan,Policy,{});
    QVERIFY(Job.HasValue());
    if (Mode==5) QVERIFY(QFile::remove(Side));
    if (Mode==6) {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        Job.Value().request_.deferred_=true;
        auto Started=Scheduler.Submit(std::move(Job.Value().request_),std::move(Job.Value().task_));
        QVERIFY(Started.HasValue());
        Scheduler.Cancel(Started.Value().id_);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_,JobState::Cancelled);
        QVERIFY(QFileInfo::exists(Main) && QFileInfo::exists(Side) && !QFileInfo::exists(To.filePath("a.mp3")));
        return;
    }
    const auto Result=runJob(std::move(Job.Value()));
    QCOMPARE(Result.items_.size(),2);
    QVERIFY(Result.items_[1].source_ && Result.items_[1].source_->hints_.contains("companionOf"));
    if (Mode==5) {
        QCOMPARE(Result.items_[1].status_,ItemOutcome::Status::Failed);
        QVERIFY(QFileInfo::exists(To.filePath("a.mp3")));
        return;
    }
    QCOMPARE(Result.snapshot_.state_,JobState::Completed);
    if (Mode==3) { QCOMPARE(Result.snapshot_.skippedItems_,2); QVERIFY(!QFileInfo::exists(To.filePath("a.mp3"))); return; }
    QCOMPARE(Result.snapshot_.completedItems_,2);
    QCOMPARE(Result.snapshot_.progress_.plannedItems_.value_or(0),2);
    if (Mode==2) QCOMPARE(Result.snapshot_.progress_.deletedFiles_.value_or(0),2);
    QCOMPARE(QFileInfo::exists(Main),Mode!=1 && Mode!=2);
    QCOMPARE(QFileInfo::exists(Side),Mode!=1 && Mode!=2);
    const auto Base=Mode==4 ? QString("a (2)") : QString("a");
    QCOMPARE(QFileInfo::exists(To.filePath(Base+".mp3")),Mode!=2);
    QCOMPARE(QFileInfo::exists(To.filePath(Base+".lrc")),Mode!=2);
}

QTEST_GUILESS_MAIN(CompanionTests)
