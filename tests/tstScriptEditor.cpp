#include "stdafx.h"
#include "tstScriptEditor.hpp"
#include <QTableWidget>
#include "UniqueLibs/automation/ruleDocument.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/qtAutomation.hpp"
#include "UniqueLibs/automation/scriptEditor.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/productFont.hpp"
#include "text/ScintillaQtDirectBackend.h"
/// 공통 라이브러리
#include "commonLibs/scripting/scriptExecution.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <QtTest>
#include <QScopedValueRollback>
#include <Scintilla.h>
#include "externalLibs/Lexilla/include/SciLexer.h"
#include <iostream>
DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcScriptEditorTest,"hc.test.script.editor")

namespace
{
    using namespace hc::automation;
    using namespace hc::script;

    class Echo final : public IScriptHostApi
    {
    public:
        std::uint32_t ApiVersion() const override { return 1; }
        Result<ScriptValue> Call(std::string_view, const ScriptValue& Args) override { return Args; }
        void Close() override {}
    };

    bool contains(const Suggestion& S,const QString& Label)
    {
        return std::ranges::any_of(S.items_,[&](const auto& Item) { return Item.label==Label; });
    }

    const auto Example=QStringLiteral(
        "local plan = hc.plan.new()\n"
        "for f in hc.fs.walk(hc.args.source) do\n"
        "    local m = hc.meta.read(f)\n"
        "    local t = m.tag\n"
        "    if t.album then\n"
        "        local dest = hc.path.join(t.album, f.name)\n"
        "        plan:copy(f, dest)\n"
        "    end\n"
        "end\n"
        "return plan:commit()\n");
}

void ScriptEditorTests::catalog()
{
    std::vector<ApiEntry> Entries(std::begin(Catalog),std::end(Catalog));
    const auto Changed=std::ranges::find(Entries,"hc.meta.read",&ApiEntry::name_);
    QVERIFY(Changed!=Entries.end());
    Changed->name_="hc.meta.inspect";
    Changed->description_="테스트 설명";
    LuaLanguageService Service(Entries);
    QVERIFY(!Service.Find("hc.meta.read"));
    const auto* Entry=Service.Find("hc.meta.inspect");
    QVERIFY(Entry);
    QCOMPARE(Service.Signature(*Entry),"hc.meta.inspect(f)");
    QVERIFY(Service.Help(*Entry).contains("테스트 설명"));
    QVERIFY(contains(Service.Complete("hc.meta.",{}),"inspect"));
    QVERIFY(!contains(Service.Complete("hc.meta.",{}),"read"));
    QCOMPARE(Service.Tip("hc.meta.inspect(").entry_,Entry);
    auto Runtime=MakeLuaRuntime();
    QVERIFY(Runtime->Load(std::make_shared<Echo>(),{}).HasValue());
    auto Result=Runtime->Evaluate(Bindings(false,Entries)+
        "assert(hc.meta.read==nil and type(hc.meta.inspect)=='function') return true");
    QVERIFY(Result.HasValue());
}
void ScriptEditorTests::language()
{
    LuaLanguageService S;
    QCOMPARE(S.Diagnose(Example,true).size(),0);
    QVERIFY(!S.Diagnose("return (",true).isEmpty());
    for (const auto& Text : {"if true then\nprint(1)", "return 'abc", "return )", "local n=hc.meta.read(\nf"}) {
        const auto Syntax=S.Diagnose(Text,true);
        QVERIFY(!Syntax.isEmpty());
        QVERIFY(!Syntax.first().warning_);
        QVERIFY(!Syntax.first().original_.isEmpty());
        QVERIFY(!Syntax.first().message_.contains("script.lua"));
        QVERIFY2(Syntax.first().message_.contains(QRegularExpression("[가-힣]")),qPrintable(Syntax.first().message_));
    }
    QCOMPARE(S.FieldType("tag.bpm"),"실수");
    const auto P=S.Diagnose("--[=[hc.fs.move()]=]\nlocal s='hc.abc()'\n hc.fs.copy(f, dest)",true);
    QCOMPARE(P.size(),1);
    QCOMPARE(P.first().fix_,"plan:copy");
    QVERIFY(S.Diagnose("hc.fs.copy(f, dest)",false).isEmpty());
    QVERIFY(!S.Diagnose("hc.plan.new()",false).isEmpty());
    QVERIFY(contains(S.Complete("local t = m.tag\nt.al",{}),"album"));
    QVERIFY(contains(S.Complete("m.tag.",{}),"artist"));
    QVERIFY(contains(S.Complete("local t = 'tag",{"tag.raw.id3v2.TALB"}),"tag.raw.id3v2.TALB"));
    QVERIFY(contains(S.Complete("local dest = 1\n",{}),"dest"));
    QVERIFY(contains(S.Complete("string.",{}),"sub"));
    QVERIFY(S.Complete("-- hc.fs.",{}).items_.isEmpty());
    const auto Call=S.Tip("plan:copy(hc.path.join('x,y', {1,2}), ");
    QVERIFY(Call.entry_);
    QCOMPARE(Call.argument_,1);
    QCOMPARE(S.Symbol("t.album",3),"t.album");
    QCOMPARE(S.Generated(Example),GeneratedState::Ordinary);
    const auto Marked="-- hc-generated sha256="+QString::fromLatin1(QCryptographicHash::hash(
        Example.toUtf8(),QCryptographicHash::Sha256).toHex())+"\n"+Example;
    QCOMPARE(S.Generated(Marked),GeneratedState::Generated);
    QCOMPARE(S.Generated(QString(Marked).replace("\n","\r\n")),GeneratedState::Generated);
    QCOMPARE(S.Generated(Marked+" "),GeneratedState::Modified);
    QCOMPARE(S.Generated(Marked+"\n\n"),GeneratedState::Generated);
    SavedScript Rule{"id","rule",Marked,{},false,"rule"};
    auto Data=EncodeLibrary({Rule});
    QVERIFY(Data.HasValue());
    QCOMPARE(DecodeLibrary(Data.Value()).Value().first().language_,"rule");
}
void ScriptEditorTests::roundTrip()
{
    QTemporaryDir Config;
    hc::settings::Repository Settings(Config.path());
    LibraryStore Store(Settings);
    QVERIFY(Store.Load().HasValue());
    const auto D=hc::rules::Document::Example();
    QVERIFY(Store.Save({{"music","미디어 정리.lua",D.lua_,{},false,"rule",D.Json()}}).HasValue());
    QWidget Parent;
    auto* Dialog=Show(&Parent,[]{return Host{};},&Settings,"music");
    auto* Editor=Dialog->findChild<ScriptEditor*>();
    auto* Save=Dialog->findChild<QPushButton*>("hc.automation.save");
    QCOMPARE(Editor->Text(),D.lua_);
    Save->click();
    auto Saved=Store.Load();
    QVERIFY(Saved.HasValue());
    QCOMPARE(Saved.Value().first().source_,D.lua_);
    const auto Restored=hc::rules::Document::Read(QJsonDocument(Saved.Value().first().document_).toJson());
    QVERIFY(Restored && Restored->Generated());
    const auto Hand=D.lua_+"-- user edit  ";
    Editor->ReplaceText(Hand);
    Save->click();
    QCOMPARE(Store.Load().Value().first().source_,Hand);
    Editor->ReplaceText(D.lua_);
    Editor->findChild<ScintillaQtDirectBackend*>()->Send(SCI_UNDO);
    QCOMPARE(Editor->Text(),Hand);
    Dialog->close();
}

void ScriptEditorTests::simulation()
{
    QTemporaryDir Source,Dest;
    QVERIFY(Source.isValid() && Dest.isValid());
    QFile Input(Source.filePath("test.txt"));
    QVERIFY(Input.open(QIODevice::WriteOnly));
    Input.write("sample");
    Input.close();
    QWidget Parent;
    auto* Dialog=Show(&Parent,[] { return Host{}; });
    auto* Profile=Dialog->findChild<QComboBox*>("hc.automation.language");
    Profile->setCurrentIndex(Profile->findData("rule"));
    auto* Editor=Dialog->findChild<ScriptEditor*>();
    Editor->SetText("local plan=hc.plan.new()\nfor f in hc.fs.walk(hc.args.source) do plan:copy(f,f.name) end\nreturn plan:commit()");
    auto* Simulate=Dialog->findChild<QPushButton*>("hc.automation.simulate");
    QVERIFY(Simulate->isEnabled());
    QTimer::singleShot(0,Dialog,[&] {
        auto* Scope=Dialog->findChild<QDialog*>("hc.rule.dialog");
        if (!Scope) return;
        Scope->findChild<QLineEdit*>("hc.rule.source")->setText(Source.path());
        Scope->findChild<QLineEdit*>("hc.rule.destination")->setText(Dest.path());
        Scope->findChild<QPushButton*>("hc.rule.simulate")->click();
        auto* Poll=new QTimer(Scope);
        connect(Poll,&QTimer::timeout,Scope,[Scope] {
            if (Scope->findChild<QTableWidget*>("hc.rule.preview")->rowCount()==1) Scope->accept();
        });
        Poll->start(50);
        QTimer::singleShot(10000,Scope,&QDialog::reject);
    });
    Simulate->click();
    QTRY_VERIFY_WITH_TIMEOUT(Simulate->isEnabled(),10000);
    const auto Text=Dialog->findChild<QLabel*>("hc.automation.status")->text();
    QVERIFY2(Text.contains("계획 1건"),qPrintable(Text));
    QVERIFY(Input.exists());
    QVERIFY(!QFile::exists(Dest.filePath("test.txt")));
    Dialog->close();
}
void ScriptEditorTests::editorUi()
{
    QTemporaryDir Config;
    QVERIFY(Config.isValid());
    hc::settings::Repository Settings(Config.path());
    LibraryStore Store(Settings);
    QVERIFY(Store.Load().HasValue());
    QVERIFY(Store.Save({{"music","미디어 정리.lua",Example,{},false,"rule"},
        {"photo","스크린샷 정리.lua",Example,{},false,"rule"},
        {"tags","음악 태그 점검.lua","return true",{},false,"lua"},
        {"refresh","패널 새로 고침.lua","return hc.capture()","Ctrl+Alt+R",false,"lua"}}).HasValue());
    QWidget Parent;
    auto* Dialog=Show(&Parent,[] { return Host{}; },&Settings,"photo");
    Dialog->findChild<QListWidget*>("hc.automation.saved")->setCurrentRow(0);
    auto* Editor=Dialog->findChild<ScriptEditor*>();
    auto* View=Editor->findChild<QWidget*>("hc.script.code");
    auto* Engine=Editor->findChild<ScintillaQtDirectBackend*>();
    auto* Badge=Dialog->findChild<QLabel*>("caretLanguageTag");
    auto* Completion=Editor->findChild<QWidget*>("hc.script.completion");
    auto* Tip=Editor->findChild<QWidget*>("hc.script.tip");
    auto* Signature=Dialog->findChild<QLabel*>("hc.script.signature");
    auto* Output=Dialog->findChild<QTabBar*>("hc.script.results");
    QVERIFY(View && Engine && Badge && Completion && Tip && Signature && Output);
    const auto Screen=Dialog->screen()->availableGeometry().adjusted(16,36,-16,-20);
    Dialog->resize(Dialog->size().boundedTo(Screen.size()));
    Dialog->move(Screen.topLeft());
    Dialog->activateWindow();
    View->setFocus();
    QTRY_VERIFY(View->hasFocus());
    QCOMPARE(Editor->Text(),Example);
    QTest::keyClick(View,Qt::Key_F,Qt::ControlModifier);
    auto* Pattern=Editor->findChild<QLineEdit*>("hc.script.find");
    QTRY_VERIFY(Pattern->isVisible());
    Pattern->setText("album");
    QTest::keyClick(Pattern,Qt::Key_Return);
    QCOMPARE(Engine->selectedText(),"album");
    QTest::keyClick(Pattern,Qt::Key_Escape);
    QTRY_VERIFY(!Pattern->isVisible());
    Engine->Send(SCI_COLOURISE,0,-1);
    QVERIFY(Engine->Send(SCI_GETSTYLEAT,0)!=0);
    Editor->Fold(true);
    QCOMPARE(Engine->Send(SCI_GETLINEVISIBLE,2),0);
    Editor->Fold(false);
    QCOMPARE(Engine->Send(SCI_GETLINEVISIBLE,2),1);

    Editor->SetText("local s = ''");
    Editor->SetCursor(11);
    View->setFocus();
    for (auto Text : {"ㅎ","하","한"}) {
        QInputMethodEvent Preedit(QString::fromUtf8(Text),{});
        QApplication::sendEvent(View,&Preedit);
        QVERIFY(View->property("hc.composing").toBool());
        QVERIFY(!Completion->isVisible() && !Tip->isVisible());
        QVERIFY(Badge->isVisible());
        QCOMPARE(Badge->text(),"가");
    }
    QInputMethodEvent Commit;
    Commit.setCommitString("한");
    QApplication::sendEvent(View,&Commit);
    QCOMPARE(Editor->Text(),"local s = '한'");
    QVERIFY(!View->property("hc.composing").toBool());
    auto& Manager=fm::style::ThemeManager::instance();
    const auto Family=hc::theme::CodeFont().family();
    for (int Size : {17,8,32,12}) {
        Manager.setMonoFont(Family,Size);
        QCOMPARE(Engine->Send(SCI_STYLEGETSIZEFRACTIONAL,STYLE_LINENUMBER),Size*75);
        QCOMPARE(Engine->Send(SCI_STYLEGETSIZEFRACTIONAL,0),Size*75);
    }
    {
        const hc::theme::AreaFonts Custom(QJsonObject{
            {"areas",QJsonObject{{"code","custom"}}},
            {"code",QJsonObject{{"family","Consolas"},{"pixelSize",18}}}});
        QScopedValueRollback Restore(hc::theme::customCodeFont,Custom.code_);
        emit Manager.fontsChanged();
        for (int Id : {0,STYLE_LINENUMBER}) {
            char Face[256]={};
            Engine->Send(SCI_STYLEGETFONT,Id,reinterpret_cast<qintptr>(Face));
            QCOMPARE(QString::fromUtf8(Face),QString("Consolas"));
            QCOMPARE(Engine->Send(SCI_STYLEGETSIZEFRACTIONAL,Id),18*75);
        }
        auto* Log=Dialog->findChild<QPlainTextEdit*>();
        QVERIFY(Log);
        for (auto* Widget : std::initializer_list<QWidget*>{Log,Signature,Pattern,Completion}) {
            QCOMPARE(Widget->font().family(),QString("Consolas"));
            QCOMPARE(Widget->font().pointSizeF(),18*0.75);
        }
    }
    emit Manager.fontsChanged();
    QCOMPARE(Engine->Send(SCI_STYLEGETSIZEFRACTIONAL,0),12*75);
    const auto Mock=QStringLiteral(
        "-- 미디어 정리 · 직접 편집\n"
        "local plan = hc.plan.new()\n\n"
        "for f in hc.fs.walk(hc.args.source, { recurse = true }) do\n"
        "  local m = hc.meta.read(f)\n"
        "  if m.kind == 'audio' then\n"
        "    local t = m.tag\n"
        "    local who = t.albumArtist or t.\n"
        "    plan:move(f, hc.path.join(who, f.name), \n"
        "  elseif m.kind == 'image' then\n"
        "    hc.fs.move(f, f.name)\n"
        "  end\n"
        "end\n"
        "return plan:commit()");
    int Previous=-1;
    for (bool Dark : {true,false}) {
        using Scheme=fm::style::ThemeManager::Scheme;
        Manager.setScheme(Dark ? Scheme::Dark : Scheme::Light);
        Editor->SetText(Mock);
        QCOMPARE(Editor->Problems().size(),2);
        QCOMPARE(Dialog->windowTitle(),QStringLiteral("스크립트 편집기 — 미디어 정리.lua"));
        QCOMPARE(Output->tabText(1),"문제 2");
        auto* Counts=Dialog->findChild<QLabel*>("hc.script.counts");
        auto* Issues=Dialog->findChild<QListWidget*>("hc.script.issues");
        QVERIFY(Counts && Issues && Issues->count()==2);
        QCOMPARE(Counts->text(),QStringLiteral("오류 2 · 경고 0"));
        QVERIFY(Issues->item(0)->text().startsWith(QStringLiteral("⨂  9행 5열")));
        QCOMPARE(Issues->item(0)->foreground(),Issues->item(1)->foreground());
        QCOMPARE(Mock.left(Editor->Problems().first().offset_).count('\n'),8);
        QVERIFY(Editor->Problems().first().message_.contains("plan:move"));
        Engine->Send(SCI_COLOURISE,0,-1);
        QCOMPARE(Engine->Send(SCI_GETSTYLEAT,Mock.toUtf8().indexOf("hc.meta.read")),SCE_LUA_WORD8);
        QCOMPARE(Engine->Send(SCI_STYLEGETWEIGHT,SCE_LUA_WORD),600);
        QVERIFY(Engine->Send(SCI_STYLEGETITALIC,SCE_LUA_COMMENTLINE));
        const int Background=int(Engine->Send(SCI_STYLEGETBACK,0));
        QVERIFY(Previous!=Background);
        Previous=Background;
        Output->setCurrentIndex(1);
        View->setFocus();
        QTest::qWait(100);
        Editor->SetCursor(int(Mock.indexOf("or t."))+5);
        QTest::keyClick(View,Qt::Key_Space,Qt::ControlModifier);
        QTRY_VERIFY(Completion->isVisible());
        QCOMPARE(Signature->text(),"m.tag.album");
        const auto Help=Dialog->findChild<QTextBrowser*>()->toPlainText();
        for (const auto& Key : {"id3v2.TALB","vorbis.ALBUM","mp4.©alb","asf.WM/AlbumTitle","[=tag.album]","앨범"})
            QVERIFY2(Help.contains(Key),qPrintable(Help));
        auto* Footer=Completion->findChild<QLabel*>("completionFooter");
        QVERIFY(Footer && Footer->isVisible());
        QCOMPARE(Footer->text(),QStringLiteral("tag 스키마 · 오디오 공급자 · Tab 넣기"));
        QVERIFY(Footer->height()>=Footer->heightForWidth(Footer->width()));
        QVERIFY(Footer->fontMetrics().horizontalAdvance(Footer->text())<=Footer->contentsRect().width()
            || Footer->contentsRect().height()>=2*Footer->fontMetrics().height());
        auto* Candidates=Completion->findChild<QListWidget*>();
        QVERIFY(Candidates);
        QCOMPARE(Candidates->font().weight(),QFont::DemiBold);
        const auto Colors=Candidates->palette();
        QVERIFY(qAbs(Colors.base().color().lightness()-Colors.highlightedText().color().lightness())>95);
        capture(Dialog,Engine,Completion,"comp",Dark);
        QTest::keyClick(View,Qt::Key_Tab);
        QVERIFY(Editor->Text().contains("or t.") && !Editor->Text().contains("or t.\n"));
        Editor->SetText(Mock);
        Dialog->activateWindow();
        View->setFocus();
        QTRY_VERIFY(View->hasFocus());
        // Move across the comma with a real key event after the document change.
        Editor->SetCursor(int(Mock.indexOf("), \n"))+1);
        QTRY_COMPARE(Engine->lineFromPosition(int(Engine->Send(SCI_GETCURRENTPOS))),8);
        QTest::keyClick(View,Qt::Key_Right);
        QTest::keyClick(View,Qt::Key_Right);
        QTRY_VERIFY2_WITH_TIMEOUT(Tip->isVisible(),qPrintable(QString("%1 · %2 · focus %3 · signature %4 · viewport %5x%6")
            .arg(Dark).arg(Editor->Position()).arg(View->hasFocus()).arg(Signature->text()).arg(View->width()).arg(View->height())),3000);
        QVERIFY(Signature->text().startsWith("plan:move("));
        for (auto* Label : Tip->findChildren<QLabel*>()) {
            if (!Label->isVisible()) continue;
            QVERIFY(qAbs(Label->palette().windowText().color().lightness()-Tip->palette().window().color().lightness())>95);
        }
        auto* Heading=Tip->findChild<QLabel*>("hc.script.tip.heading");
        QVERIFY(Heading && Heading->text().contains("font-weight:600'>opt?</span>"));
        QVERIFY(Tip->frameGeometry().right()<=Editor->mapToGlobal(QPoint(Editor->width(),0)).x());
        capture(Dialog,Engine,Tip,"tip",Dark);
        Editor->ShowProblem(0);
        QTRY_VERIFY(Tip->isVisible());
        QCOMPARE(Heading->text(),QStringLiteral("오류 · Lua 문법"));
        Editor->SetCursor(int(Mock.indexOf("hc.fs.move"))+4);
        QTest::keyClick(View,Qt::Key_F1);
        QTRY_VERIFY(Signature->text().startsWith("hc.fs.move("));
        Editor->ShowProblem(1);
        QTRY_VERIFY(Tip->isVisible());
        capture(Dialog,Engine,Tip,"prob",Dark);
        if (Dark) QTest::keyClick(View,Qt::Key_Return,Qt::AltModifier);
        else {
            auto* Link=Tip->findChild<QLabel*>("hc.script.fix");
            QVERIFY(Link && Link->isVisible() && Link->text().contains("Alt+Enter"));
            QTest::mouseClick(Link,Qt::LeftButton,{},QPoint(10,Link->height()/2));
        }
        QVERIFY(!Editor->Text().contains("hc.fs.move("));
        QCOMPARE(Editor->Problems().size(),1);
    }
    Dialog->close();
}
void ScriptEditorTests::capture(QDialog* Dialog,ScintillaQtDirectBackend* Engine,QWidget* Popup,QString State,bool Dark)
{
    const auto Dpr=qEnvironmentVariable("HC_SCRIPT_DPR");
    const auto Root=qEnvironmentVariable("HC_TAG_TEST_ROOT");
    QTest::qWait(80);
    if (Dpr.isEmpty() || Root.isEmpty()) return;
    QCOMPARE(Dialog->devicePixelRatioF(),Dpr.toDouble());
    QVERIFY(Popup->isVisible());
    const auto Base=QDir(Root).filePath("script-"+State+(Dark ? "-dark-" : "-light-")+Dpr);
    auto Image=Dialog->grab();
    if (Popup->isWindow()) {
        QPainter Painter(&Image);
        Painter.drawPixmap(Dialog->mapFromGlobal(Popup->mapToGlobal(QPoint{})),Popup->grab());
    }
    QVERIFY(Image.save(Base+".png"));
    QJsonObject Fonts;
    auto Record=[&](const QString& Name,QWidget* W) {
        const auto Font=W->font();
        const auto Info=QFontInfo(Font);
        Fonts[Name]=QJsonObject{{"family",Info.family()},{"px",Info.pixelSize()},{"pt",Font.pointSizeF()},
            {"weight",int(Font.weight())},{"height",W->fontMetrics().height()},{"width",W->width()}};
    };
    Record("screen",Dialog);
    Record("signature",Dialog->findChild<QLabel*>("hc.script.signature"));
    Record("output",Dialog->findChild<QPlainTextEdit*>());
    Record("help",Dialog->findChild<QTextBrowser*>());
    Record("popup",Popup);
    if (auto* List=Popup->findChild<QListWidget*>()) Record("completionNames",List);
    int Index=0;
    for (auto* Label : Popup->findChildren<QLabel*>())
        if (Label->isVisible()) Record(QString("label%1").arg(++Index),Label);
    for (int Id : {0,STYLE_LINENUMBER}) {
        char Face[256]={};
        Engine->Send(SCI_STYLEGETFONT,Id,reinterpret_cast<qintptr>(Face));
        const auto Size=Engine->Send(SCI_STYLEGETSIZEFRACTIONAL,Id);
        Fonts[Id==0 ? "code" : "number"]=QJsonObject{{"family",QString::fromUtf8(Face)},
            {"px",Size/75.0},{"weight",int(Engine->Send(SCI_STYLEGETWEIGHT,Id))},
            {"rgbBgr",int(Engine->Send(SCI_STYLEGETFORE,Id))},{"lineHeight",int(Engine->Send(SCI_TEXTHEIGHT,0))}};
    }
    QFile Out(Base+".json");
    QVERIFY(Out.open(QIODevice::WriteOnly));
    QVERIFY(Out.write(QJsonDocument(QJsonObject{{"fonts",Fonts},{"dpr",Dpr.toDouble()},
        {"title",Dialog->windowTitle()},{"dark",Dark},{"state",State},{"width",Image.width()},{"height",Image.height()}}).toJson())>0);
}

int main(int Argc,char** Argv)
{
QStandardPaths::setTestModeEnabled(true);
QTemporaryDir Temp;
if (!Temp.isValid()) return 90;
QApplication App(Argc,Argv);
if (Argc==2 && QByteArray(Argv[1])=="--probe-dpr") {
    std::cout<<App.primaryScreen()->devicePixelRatio()<<std::endl;
    return 0;
}
App.setProperty("documentViewsConfigDir",Temp.path());
fm::style::ThemeManager::instance().install(App);
ScriptEditorTests Tests;
return QTest::qExec(&Tests,Argc,Argv);
}
