#include "stdafx.h"
#include "tstRule.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/automation/ruleRunner.hpp"
#include "UniqueLibs/automation/ruleDocument.hpp"
#include "UniqueLibs/automation/planExecutor.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/meta/metaService.hpp"
/// 공통 라이브러리
#include "commonLibs/scripting/luaRuntime.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <Windows.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTstRule,"hc.tstRule")

using namespace hc;
using namespace hc::script;
using namespace hc::rules;

namespace
{
    bool writeFile(const QString& Name, const QByteArray& Data="data")
    {
        QFile Out(Name);
        return Out.open(QIODevice::WriteOnly) && Out.write(Data)==Data.size();
    }
    auto approve(Rule& Spec)
    {
        return Approve(Spec,QDateTime::currentSecsSinceEpoch()+300);
    }
    const QByteArray CopyAll = R"lua(
        assert(hc.call==nil and hc.invoke==nil and hc.request==nil and hc.fs.move==nil)
        local plan=hc.plan.new()
        for f in hc.fs.walk(hc.args.source,{recurse=true}) do plan:copy(f,f.relative) end
        return plan:commit()
    )lua";
}

void RuleTests::documents()
{
    auto D=Document::Example();
    QVERIFY(D.Generated());
    QVERIFY(CheckLuaSyntax(D.lua_.toUtf8().toStdString()).HasValue());
    const auto Json=QJsonDocument(D.Json()).toJson();
    const auto Loaded=Document::Read(Json);
    QVERIFY(Loaded && Loaded->Generated());
    QCOMPARE(Loaded->Generate(),D.lua_);
    D.lua_.replace("\n","\r\n");
    D.lua_+="\r\n";
    QVERIFY(D.Generated());
    D.lua_=D.Generate().trimmed();
    QVERIFY(D.Generated());
    D.lua_+=" ";
    QVERIFY(!D.Generated());
    D.lua_=D.Generate().section('\n',1);
    QVERIFY(!D.Generated());
    D.lua_+="-- edit\n";
    D.lua_="-- hc-generated sha256="+QString::fromLatin1(QCryptographicHash::hash(D.lua_.toUtf8(),QCryptographicHash::Sha256).toHex())+"\n"+D.lua_;
    QVERIFY(!D.Generated());
    const auto Edited=Document::Read(QJsonDocument(D.Json()).toJson());
    QVERIFY(Edited && !Edited->Generated());
    QCOMPARE(Edited->lua_,D.lua_);
    QTemporaryDir Source, Target;
    QVERIFY(writeFile(Source.filePath("a.txt")));
    D.scope_["source"]=Source.path();
    D.scope_["destination"]=Target.path();
    auto R=D.rows_.last().toObject();
    R["enabled"]=true;
    R["action"]="move";
    D.rows_=QJsonArray{R};
    D.lua_=D.Generate();
    auto S=D.Spec();
    auto A=approve(S);
    QVERIFY(A.HasValue());
    auto P=Simulate(S,A.Value());
    if (!P.HasValue()) QFAIL(P.Failure().code_.c_str());
    QCOMPARE(P.Value().Items().size(),1);
    QCOMPARE(P.Value().Items().front().target_,Target.filePath("a.txt"));
    D.lua_+="\n";
    QVERIFY(D.Generated());
    QVERIFY(!Simulate(D.Spec(),A.Value()).HasValue());
    D.lua_=D.Generate();
    D.scope_["cache"]=true;
    QVERIFY(!Simulate(D.Spec(),A.Value()).HasValue());
    QTemporaryDir Second, Other;
    QVERIFY(writeFile(Second.filePath("b.txt")));
    D.scope_["cache"]=false;
    D.scope_["source"]=Source.path()+"; "+Second.path();
    R["conditions"]=QJsonArray{QJsonObject{{"field","name"},{"op","eq"},{"value","a.txt"}}};
    R["destination"]=Target.path();
    R["conflict"]="number";
    D.rows_[0]=R;
    R["conditions"]=QJsonArray{QJsonObject{{"field","name"},{"op","contains"},{"value","b."}}};
    R["action"]="copy";
    R["destination"]=Other.path();
    R["conflict"]="skip";
    D.rows_.append(R);
    D.lua_=D.Generate();
    S=D.Spec();
    A=approve(S);
    QVERIFY(A.HasValue());
    const auto Multiple=Simulate(S,A.Value());
    QVERIFY(Multiple.HasValue());
    QCOMPARE(Multiple.Value().Items().size(),2);
    QCOMPARE(Multiple.Value().Items().front().target_,Target.filePath("a.txt"));
    QCOMPARE(Multiple.Value().Items().back().target_,Other.filePath("b.txt"));
    QVERIFY(!QFileInfo::exists(Other.filePath("b.txt")));
    auto Changed=S;
    Changed.roots_.removeLast();
    QVERIFY(!Simulate(Changed,A.Value()).HasValue());
    Changed=S;
    QTemporaryDir Added;
    Changed.roots_.append(Added.path());
    QVERIFY(!Simulate(Changed,A.Value()).HasValue());
    R["destination"]=Added.path();
    D.rows_[1]=R;
    QVERIFY(!Simulate(D.Spec(),A.Value()).HasValue());
    R["destination"]=Other.path();
    R["conflict"]="replace";
    D.rows_[1]=R;
    QVERIFY(!Simulate(D.Spec(),A.Value()).HasValue());
    S.script_.replace("plan:copy","plan:move");
    const auto EditedScope=approve(S);
    QVERIFY(EditedScope.HasValue());
    const auto Outside=Simulate(S,EditedScope.Value());
    QVERIFY(Outside.HasValue());
    QVERIFY(Outside.Value().Items().back().outside_);
    Document Manual;
    Manual.scope_={{"source",Source.path()},{"destination",Target.path()},{"actions",QJsonArray{"copy"}}};
    Manual.lua_=QString::fromUtf8(CopyAll);
    auto M=Manual.Spec();
    const auto ReadOnly=approve(M);
    QVERIFY(ReadOnly.HasValue());
    const auto Incomplete=Simulate(M,ReadOnly.Value());
    QVERIFY(Incomplete.HasValue() && Incomplete.Value().Items().front().outside_);
    Manual.scope_["conflict"]="skip";
    Manual.lua_.replace("f.relative","'../unauthorized'");
    M=Manual.Spec();
    const auto ManualTicket=approve(M);
    QVERIFY(ManualTicket.HasValue());
    const auto Escape=Simulate(M,ManualTicket.Value());
    QVERIFY(Escape.HasValue() && Escape.Value().Items().front().outside_);
    QTemporaryDir Config;
    operations::FileJobService Jobs(operations::FileJobService::Events(),Config.filePath("jobs"),false,false,2);
    const auto Blocked=Execute(Jobs,Escape.Value(),Escape.Value().Hash(),{Config.path()});
    QCOMPARE(Blocked.error_,QString("rule-scope"));
    QVERIFY(QFileInfo::exists(Source.filePath("a.txt")));
}

void RuleTests::profiles()
{
    const auto Max = Profile(ScriptMode::Rule);
    QCOMPARE(Max.heapBytes_,64u<<20);
    QCOMPARE(Max.instructions_,50000000u);
    QCOMPARE(Max.wallTime_.count(),300000);
    QCOMPARE(Max.hostCalls_,50000u);
    const auto Small = Profile(ScriptMode::Manual);
    QCOMPARE(Small.heapBytes_,8u<<20);
    QCOMPARE(Small.instructions_,1000000u);
    QCOMPARE(Small.wallTime_.count(),30000);
    QCOMPARE(Small.hostCalls_,10000u);
    auto Runtime = MakeLuaRuntime();
    auto Manual = std::make_shared<CommandScriptApi>(automation::Host{},std::set<std::string>{});
    QVERIFY(!Runtime->Load(Manual,Max).HasValue());
    int Calls = 0;
    auto Api = std::make_shared<CommandScriptApi>(automation::Host{},std::set<std::string>{"navigation"},ScriptMode::Rule,
        [&](std::string_view,const ScriptValue::Object&) -> Result<ScriptValue> { ++Calls; return ScriptValue(true); });
    for (const auto* Method : {"call","invoke","capture","fs.copy","job.cancel","viewer.open","events.poll","plan.erase"})
        QVERIFY(!Api->Call(Method,ScriptValue::Object{}).HasValue());
    QCOMPARE(Calls,0);
    QVERIFY(!Manual->Call("plan.new",ScriptValue::Object{}).HasValue());
    auto Limits = Max;
    Limits.hostCalls_ = 1;
    QVERIFY(Runtime->Load(Api,Limits).HasValue());
    QVERIFY(!Runtime->Evaluate("hc.log('one') hc.log('two')").HasValue());
    QCOMPARE(Calls,1);
    QVERIFY(Validate(std::string(1<<20,'x')).HasValue());
    QVERIFY(!Validate(std::string((1<<20)+1,'x')).HasValue());
    QVERIFY(Validate(ScriptValue::Array(4095,true)).HasValue());
    QVERIFY(!Validate(ScriptValue::Array(4096,true)).HasValue());
    ScriptValue Nested(true);
    for (int I=0; I<16; ++I) Nested=ScriptValue::Array{Nested};
    QVERIFY(Validate(Nested).HasValue());
    QVERIFY(!Validate(ScriptValue::Array{Nested}).HasValue());
}

void RuleTests::fiveThousand()
{
    QTemporaryDir Source, Target;
    for (int I=0; I<5000; ++I) QVERIFY(writeFile(Source.filePath(QString::number(I)+".txt")));
    Rule Spec{Source.path(),Target.path(),CopyAll,{"copy"}};
    auto Ticket = approve(Spec);
    QVERIFY(Ticket.HasValue());
    auto R = Simulate(Spec,Ticket.Value());
    if (!R.HasValue()) QFAIL(R.Failure().code_.c_str());
    QCOMPARE(R.Value().Items().size(),5000);
    QVERIFY(R.Value().Check().isEmpty());
    QCOMPARE(R.Value().Hash().size(),32);
    QCOMPARE(QDir(Source.path()).entryList(QDir::Files).size(),5000);
    QCOMPARE(QDir(Target.path()).entryList(QDir::Files).size(),0);
    for (const auto& Entry : R.Value().Items()) {
        QFile File(Entry.source_.path_);
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(),QByteArray("data"));
        QVERIFY(R.Value().Current(Entry));
    }
    QVERIFY(writeFile(R.Value().Items()[123].target_,"occupied"));
    int Changed=0;
    for (const auto& E : R.Value().Items()) Changed+=!R.Value().Current(E);
    QCOMPARE(Changed,1);
    QVERIFY(writeFile(Source.filePath("extra.txt")));
    const auto Over=Simulate(Spec,Ticket.Value());
    QVERIFY(Over.HasValue());
    QCOMPARE(Over.Value().Items().size(),5001);
    QTemporaryDir Config;
    operations::FileJobService Jobs(operations::FileJobService::Events(),Config.filePath("jobs"),false,false,2);
    Execution SmallRun{Config.path()};
    SmallRun.maximum_=100;
    QCOMPARE(Execute(Jobs,R.Value(),R.Value().Hash(),SmallRun).error_,QString("rule-limit"));
    const auto Result=Execute(Jobs,Over.Value(),Over.Value().Hash(),{Config.path()});
    QCOMPARE(Result.error_,"rule-limit");
    QVERIFY(Jobs.Scheduler().Handles().empty());
    QCOMPARE(QDir(Target.path()).entryList(QDir::Files).size(),1);
}

void RuleTests::scope()
{
    QTemporaryDir Source, Target;
    QVERIFY(writeFile(Source.filePath("one.txt")));
    Rule Spec{Source.path(),Target.path(),CopyAll,{"copy"}};
    auto Ticket = approve(Spec);
    QVERIFY(Ticket.HasValue());
    for (int I=0; I<7; ++I) {
        auto Changed=Spec;
        if (I==0) Changed.imported_=true;
        if (I==1) Changed.actions_.append("move");
        if (I==2) Changed.conflict_="replace";
        if (I==3) Changed.companions_={{"copy",true}};
        if (I==4) Changed.destination_=Source.path();
        if (I==5) ++Changed.version_;
        if (I==6) Changed.script_.append(" ");
        QVERIFY(!Simulate(Changed,Ticket.Value()).HasValue());
        if (I==0) {
            auto Approved = approve(Changed);
            QVERIFY(Approved.HasValue());
            QVERIFY(Simulate(Changed,Approved.Value()).HasValue());
        }
    }
    auto Expired = Ticket.Value();
    Expired.expires_=1;
    QCOMPARE(Simulate(Spec,Expired).Failure().code_,"rule-expired");
    for (const auto* Path : {"../bad","/bad","C:/bad","//host/share","x:stream","aux.txt","a./b","foo/../bar","a//b"}) {
        Spec.script_=QByteArray(CopyAll).replace("f.relative","[["+QByteArray(Path)+"]]");
        Ticket=approve(Spec);
        QVERIFY(!Simulate(Spec,Ticket.Value()).HasValue());
    }
    Spec.script_=R"lua(
        local plan=hc.plan.new()
        local batch={run=plan.run,seq=1,items={{action="note",value="a"}}}
        plan:append(batch)
        plan:append(batch)
        return plan:commit()
    )lua";
    Ticket=approve(Spec);
    QCOMPARE(Simulate(Spec,Ticket.Value()).Failure().code_,"rule-sequence");
    Spec.script_="local p=hc.plan.new() p:note('a')";
    Ticket=approve(Spec);
    QCOMPARE(Simulate(Spec,Ticket.Value()).Failure().code_,"rule-unsealed");
    Spec.script_="local p=hc.plan.new() p:note('a') while true do end";
    Ticket=approve(Spec);
    QVERIFY(!Simulate(Spec,Ticket.Value()).HasValue());
    QVERIFY(QDir(Target.path()).isEmpty());
}

void RuleTests::revalidate()
{
    QTemporaryDir Source, Target, Elsewhere;
    QVERIFY(QDir(Source.path()).mkdir("sub"));
    QVERIFY(writeFile(Source.filePath("sub/x")));
    QVERIFY(writeFile(Source.filePath("y")));
    Rule Spec{Source.path(),Target.path(),CopyAll,{"copy"}};
    auto Ticket=approve(Spec);
    const auto R=Simulate(Spec,Ticket.Value());
    if (!R.HasValue()) QFAIL(R.Failure().code_.c_str());
    for (const auto& Item : R.Value().Items()) QVERIFY(R.Value().Current(Item));
    QVERIFY(writeFile(Target.filePath("y")));
    for (const auto& Item : R.Value().Items()) QCOMPARE(R.Value().Current(Item),!Item.target_.endsWith("y"));
    const auto Link=QDir::toNativeSeparators(Target.filePath("sub")).toStdWString();
    const auto To=QDir::toNativeSeparators(Elsewhere.path()).toStdWString();
    QVERIFY(CreateSymbolicLinkW(Link.c_str(),To.c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY));
    for (const auto& Item : R.Value().Items()) QVERIFY(!R.Value().Current(Item));
    QVERIFY(RemoveDirectoryW(Link.c_str()));
    QVERIFY(writeFile(Source.filePath("sub/x"),"different"));
    for (const auto& Item : R.Value().Items()) QVERIFY(!R.Value().Current(Item));
    QVERIFY(QDir(Elsewhere.path()).isEmpty());
}

void RuleTests::reads()
{
    QTemporaryDir Source, Target, Config;
    const auto Sample = QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3";
    QVERIFY(QFile::copy(Sample,Source.filePath("a.mp3")));
    Rule Spec{Source.path(),Target.path(),R"lua(
        local f=hc.fs.walk(hc.args.source)()
        local t=hc.meta.read(f)
        assert(t.kind=="audio" and t.tag.title and #t.error==0)
        assert(hc.meta.readMany({f}).items[1].tag.title==t.tag.title)
        assert(type(hc.meta.raw(f))=="table")
        assert(hc.path.expand("{a:00}/{b}",{a=1,b="abc?"})=="01/abc_")
        assert(hc.wdx("test"):get(f,"one")=="value")
        return hc.plan.new():setTags(f,{title="Changed"}):commit()
    )lua",{"setTags"}};
    const auto Ticket=approve(Spec);
    Options Run{Config.path()};
    Run.wdx_=[](const QString&,const QString& Name,const QString& Field) {
        return ScriptValue(Name=="test" && Field=="one" ? "value" : "wrong");
    };
    auto R=Simulate(Spec,Ticket.Value(),Run);
    if (!R.HasValue()) QFAIL(R.Failure().code_.c_str());
    QCOMPARE(R.Value().Items().size(),1);
    QVERIFY(QDir(Config.path()).isEmpty());
    QVERIFY(QDir(Target.path()).isEmpty());
    Run.memoryOnly_=false;
    Run.prefetch_=true;
    R=Simulate(Spec,Ticket.Value(),Run);
    if (!R.HasValue()) QFAIL(R.Failure().code_.c_str());
    QVERIFY(QFileInfo::exists(Config.filePath("meta/meta.db")));
    std::stop_source Stop;
    Run.stop_=Stop.get_token();
    Run.progress_=[&](int) { Stop.request_stop(); };
    QCOMPARE(Simulate(Spec,Ticket.Value(),Run).Failure().category_,ErrorCategory::Cancelled);
    meta::Service::Shutdown();
    auto Runtime=MakeLuaRuntime();
    auto Manual=std::make_shared<CommandScriptApi>(automation::Host{},std::set<std::string>{},ScriptMode::Manual,
        ManualReads(Source.path(),{}));
    QVERIFY(Runtime->Load(Manual,{}).HasValue());
    QVERIFY(Runtime->Evaluate("assert(hc.plan==nil and hc.fs.walk('source')().ext=='mp3')").HasValue());
}

void RuleTests::execution()
{
    QTemporaryDir Source, Target, Config;
    for (const auto* Name : {"one","two","three","four"}) QVERIFY(writeFile(Source.filePath(Name)));
    Rule Spec{Source.path(),Target.path(),CopyAll,{"copy"}};
    const auto Ticket=approve(Spec);
    const auto R=Simulate(Spec,Ticket.Value());
    if (!R.HasValue()) QFAIL(R.Failure().code_.c_str());
    const auto& Work=R.Value();
    Execution Run{Config.path()};
    const auto JobsRoot=Config.filePath("jobs");
    {
        operations::FileJobService Jobs(operations::FileJobService::Events(),JobsRoot,false,false,2);
        QVERIFY(!Execute(Jobs,Work,"wrong",Run).error_.isEmpty());
        QVERIFY(Jobs.Scheduler().Handles().empty());
        QVERIFY(QDir(Target.path()).isEmpty());
        QVERIFY(writeFile(Work.Items().first().target_,"competitor"));
        const auto Report=Execute(Jobs,Work,Work.Hash(),Run);
        QVERIFY2(Report.error_.isEmpty(),qPrintable(Report.error_));
        QCOMPARE(Report.rows_.size(),4);
        QCOMPARE(Report.rows_.first().reason_,"rule-stale");
        for (int I=1; I<4; ++I) QVERIFY2(Report.rows_[I].completed_,qPrintable(Report.rows_[I].reason_));
        QVERIFY(!Execute(Jobs,Work,Work.Hash(),Run).error_.isEmpty());
    }
    QVERIFY(writeFile(Work.Items().at(1).target_,"changed"));
    operations::FileJobService Restarted(operations::FileJobService::Events(),JobsRoot,false,false,2);
    std::stop_source Stop;
    auto Partial=Run;
    Partial.stop_=Stop.get_token();
    Partial.progress_=[&](const auto&) { Stop.request_stop(); };
    const auto First=Undo(Restarted,Work.Run(),Partial);
    QCOMPARE(First.rows_.size(),1);
    QCOMPARE(First.rows_.first().index_,3);
    QVERIFY2(First.rows_.first().completed_,qPrintable(First.rows_.first().reason_));
    QVERIFY(First.cancelled_);
    const auto Rest=Undo(Restarted,Work.Run(),Run);
    QCOMPARE(Rest.rows_.size(),2);
    QVERIFY(Rest.rows_.first().completed_);
    QCOMPARE(Rest.rows_.last().reason_,"rule-stale");
    QCOMPARE(QDir(Target.path()).entryList(QDir::Files).size(),2);
}

void RuleTests::replaceAndCancel()
{
    QTemporaryDir Source, Target, Config;
    for (const auto* Name : {"a.txt","b.txt"}) {
        QVERIFY(writeFile(Source.filePath(Name),"new"));
        QVERIFY(writeFile(Target.filePath(Name),"original"));
    }
    Rule Spec{Source.path(),Target.path(),CopyAll,{"copy"},"replace"};
    const auto Ticket=approve(Spec);
    auto Work=Simulate(Spec,Ticket.Value());
    if (!Work.HasValue()) QFAIL(Work.Failure().code_.c_str());
    operations::FileJobService Jobs(operations::FileJobService::Events(),Config.filePath("jobs"),false,false,2);
    std::stop_source Stop;
    Execution Run{Config.path(),Stop.get_token()};
    Run.progress_=[&](const auto&) { Stop.request_stop(); };
    auto R=Execute(Jobs,Work.Value(),Work.Value().Hash(),Run);
    QVERIFY(R.cancelled_);
    QCOMPARE(R.rows_.size(),1);
    QVERIFY2(R.rows_.first().completed_,qPrintable(R.rows_.first().reason_));
    auto Back=Undo(Jobs,R.run_,{Config.path()});
    QCOMPARE(Back.rows_.size(),1);
    QVERIFY2(Back.rows_.first().completed_,qPrintable(Back.rows_.first().reason_));
    for (const auto* Name : {"a.txt","b.txt"}) {
        QFile File(Target.filePath(Name));
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(),QByteArray("original"));
    }
}

void RuleTests::conflicts()
{
    QTemporaryDir Source, Target, Config;
    QVERIFY(writeFile(Source.filePath("a.jpg")));
    QVERIFY(writeFile(Source.filePath("a.jpg.xmp")));
    QVERIFY(writeFile(Target.filePath("a.jpg")));
    QVERIFY(writeFile(Target.filePath("a (2).jpg.xmp")));
    Rule Spec{Source.path(),Target.path(),R"lua(
        local p=hc.plan.new()
        for f in hc.fs.walk("source") do if f.ext=="jpg" then p:move(f,f.name) end end
        return p:commit()
    )lua",{"move"},"number",{{"move",true}}};
    auto Ticket=approve(Spec);
    auto Work=Simulate(Spec,Ticket.Value());
    if (!Work.HasValue()) QFAIL(Work.Failure().code_.c_str());
    QCOMPARE(Work.Value().Items().size(),2);
    QCOMPARE(Work.Value().Items().first().target_,Target.filePath("a (3).jpg"));
    QVERIFY(writeFile(Target.filePath("a (3).jpg.xmp")));
    operations::FileJobService Jobs(operations::FileJobService::Events(),Config.filePath("jobs"),false,false,2);
    Execution Run{Config.path()};
    auto Apply=[&] {
        return Execute(Jobs,Work.Value(),Work.Value().Hash(),Run);
    };
    auto R=Apply();
    QCOMPARE(R.rows_.size(),2);
    QCOMPARE(R.rows_.first().reason_,"rule-stale");
    QVERIFY(Jobs.Scheduler().Handles().empty());
    Work=Simulate(Spec,Ticket.Value());
    QVERIFY(Work.HasValue());
    R=Apply();
    QCOMPARE(R.rows_.size(),2);
    for (const auto& Row : R.rows_) QVERIFY2(Row.completed_,qPrintable(Row.reason_));
    QVERIFY(QDir(Source.path()).isEmpty());
    auto Back=Undo(Jobs,Work.Value().Run(),Run);
    QCOMPARE(Back.rows_.size(),2);
    for (const auto& Row : Back.rows_) QVERIFY2(Row.completed_,qPrintable(Row.reason_));
    Spec.conflict_="recycleIdentical";
    Ticket=approve(Spec);
    Run.trash_=false;
    QVERIFY(writeFile(Target.filePath("a.jpg.xmp"),"diff"));
    Work=Simulate(Spec,Ticket.Value());
    QVERIFY(Work.HasValue());
    R=Apply();
    QCOMPARE(R.rows_.first().reason_,"rule-conflict");
    QVERIFY(writeFile(Target.filePath("a.jpg.xmp")));
    Work=Simulate(Spec,Ticket.Value());
    QVERIFY(Work.HasValue());
    R=Apply();
    QCOMPARE(R.rows_.first().reason_,"rule-no-trash");
    QCOMPARE(QDir(Source.path()).entryList(QDir::Files).size(),2);
}

void RuleTests::renameAndTags()
{
    QTemporaryDir Source, Config;
    const auto Sample = QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3";
    QVERIFY(QFile::copy(Sample,Source.filePath("a.mp3")));
    operations::FileJobService Jobs(operations::FileJobService::Events(),Config.filePath("jobs"),false,false,2);
    Execution Run{Config.path()};
    for (const auto& Action : QStringList{"rename","setTags"}) {
        const auto Expr=Action=="rename" ? "rename(f,'b.mp3')" : "setTags(f,{title='Only my field'})";
        Rule Spec{Source.path(),Source.path(),QByteArray("local f=hc.fs.walk('source')() return hc.plan.new():")+Expr+":commit()",{Action}};
        auto Ticket=approve(Spec);
        auto Work=Simulate(Spec,Ticket.Value());
        if (!Work.HasValue()) QFAIL(Work.Failure().code_.c_str());
        const auto R=Execute(Jobs,Work.Value(),Work.Value().Hash(),Run);
        QCOMPARE(R.rows_.size(),1);
        QVERIFY2(R.rows_.first().completed_,qPrintable(R.rows_.first().reason_));
        auto Back=Undo(Jobs,Work.Value().Run(),Run);
        QCOMPARE(Back.rows_.size(),1);
        QVERIFY2(Back.rows_.first().completed_,qPrintable(Back.rows_.first().reason_));
        QVERIFY(QFileInfo::exists(Source.filePath("a.mp3")));
        QVERIFY(Undo(Jobs,Work.Value().Run(),Run).rows_.isEmpty());
    }
}

QTEST_GUILESS_MAIN(RuleTests)
