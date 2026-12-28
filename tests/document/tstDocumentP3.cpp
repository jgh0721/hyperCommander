#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "commonLibs/layout/productLayout.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include <QtTest>
#include "../nativeTestInput.hpp"
#include "markdownPreviewState.hpp"
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QProcess>
#include <QClipboard>
#include <QScreen>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QAbstractNativeEventFilter>
#include <QToolButton>
#include <QToolBar>
#include <QUuid>
#include "UniqueLibs/document/hwpOpenWindow.hpp"
#include "text/QTextView.h"
#include "core/AppSettings.h"
#include "text/ITextEditorBackend.h"
#include "text/FindReplaceWidget.h"
#include <QStackedLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabBar>
#include "pdf/QPDFView.h"
#include <QDialog>
#include <QCheckBox>
#include <QMessageBox>
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <QVBoxLayout>
#include <fmwidgets/Button.h>
#include <fmwidgets/ErrorPanel.h>
#include <fmdock/DockWidget.h>
#include <iostream>
#include <fpdfview.h>
#include <fpdf_edit.h>
#include <fpdf_text.h>
#include <atomic>
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "documentTabsProbe.hpp"
#include "pluginHost/documentViewerClient.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/epubSourceEditor.hpp"
#include "commonLibs/document/epub/epubTemplate.hpp"
#include "UniqueLibs/document/documentHostBroker.hpp"
#include "UniqueLibs/document/documentRecoveryStore.hpp"
#include "UniqueLibs/qtPluginViewerSurface.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "pluginHost/dopusAbi.hpp"
#include <Psapi.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#include <QCryptographicHash>
#include <thread>
#include "pluginHost/pipeChannel.hpp"
using namespace hc::document;
using namespace hc::storage;
using namespace hc::plugins;
namespace {
bool Foreground(HWND Window){
    // Give the test the same activation permission as a real title-bar click.
    // Merely calling SetForegroundWindow does not create last-input ownership.
    if(!IsWindow(Window))return false;
    const bool WasTopmost=(GetWindowLongPtrW(Window,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
    POINT Cursor{};const bool HadCursor=GetCursorPos(&Cursor);
    const auto Restore=qScopeGuard([&]{
        if(HadCursor)SetCursorPos(Cursor.x,Cursor.y);
        if(IsWindow(Window)&&!WasTopmost)SetWindowPos(Window,HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    });
    using DwmAttribute=HRESULT(WINAPI*)(HWND,DWORD,PVOID,DWORD);
    const auto Dwm=GetModuleHandleW(L"dwmapi.dll");
    const auto Attribute=Dwm?reinterpret_cast<DwmAttribute>(GetProcAddress(Dwm,"DwmGetWindowAttribute")):nullptr;
    RECT Bounds{},Clip{};POINT Target{},Actual{};HWND Hit=nullptr;DWORD InputError=0,CursorError=0;UINT Inserted=0;int Cloaked=-1;unsigned Attempts=0;
    QElapsedTimer Timer;Timer.start();
    // A previous row's native dialog/activation events may still be settling.
    // Keep retrying actual input for a short bound; never relax foreground checks.
    while(Timer.elapsed()<1800){
        QTest::qWait(50);
        if(!IsWindow(Window))break;
        if(IsIconic(Window))ShowWindow(Window,SW_RESTORE);
        Cloaked=-1;if(Attribute){DWORD Value=0;if(SUCCEEDED(Attribute(Window,14,&Value,sizeof(Value))))Cloaked=int(Value);}
        if(!IsWindowVisible(Window)||!IsWindowEnabled(Window)||Cloaked>0||!GetWindowRect(Window,&Bounds)||Bounds.right-Bounds.left<40||Bounds.bottom-Bounds.top<30)continue;
        SetWindowPos(Window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
        QTest::qWait(30);
        // Separate retry points so a second activation click is not a caption
        // double-click that would maximize/restore the test window.
        Target={Bounds.left+std::min<LONG>(100+LONG(Attempts%3)*24,(Bounds.right-Bounds.left)/2),Bounds.top+12};
        Hit=WindowFromPoint(Target);
        if(GetAncestor(Hit,GA_ROOT)!=GetAncestor(Window,GA_ROOT))continue;
        SetLastError(0);const auto Positioned=SetCursorPos(Target.x,Target.y);CursorError=Positioned?0:GetLastError();if(!Positioned)continue;
        if(!GetCursorPos(&Actual))continue;Hit=WindowFromPoint(Actual);
        if(GetAncestor(Hit,GA_ROOT)!=GetAncestor(Window,GA_ROOT))continue;
        INPUT Click[2]{};Click[0].type=Click[1].type=INPUT_MOUSE;Click[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;Click[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
        SetLastError(0);Inserted=SendInput(2,Click,sizeof(INPUT));InputError=Inserted==2?0:GetLastError();++Attempts;
        if(Inserted!=2){INPUT Release{};Release.type=INPUT_MOUSE;Release.mi.dwFlags=MOUSEEVENTF_LEFTUP;SendInput(1,&Release,sizeof(INPUT));}
        const auto Until=std::min<qint64>(1800,Timer.elapsed()+200);
        do{
            QTest::qWait(20);
            if(Inserted==2&&GetAncestor(GetForegroundWindow(),GA_ROOT)==GetAncestor(Window,GA_ROOT))return true;
        }while(Timer.elapsed()<Until);
    }
    const auto Current=GetForegroundWindow();DWORD Pid=0;const auto Thread=GetWindowThreadProcessId(Current,&Pid);
    wchar_t Class[128]{},Title[256]{};GetClassNameW(Current,Class,128);GetWindowTextW(Current,Title,256);
    GUITHREADINFO Gui{sizeof(Gui)};const auto GotGui=GetGUIThreadInfo(Thread,&Gui);
    GetClipCursor(&Clip);
    qWarning()<<"Activation setup failed"<<"window"<<quintptr(Window)<<"valid/visible/enabled/iconic"<<bool(IsWindow(Window))<<bool(IsWindowVisible(Window))<<bool(IsWindowEnabled(Window))<<bool(IsIconic(Window))
        <<"cloaked"<<Cloaked<<"bounds"<<Bounds.left<<Bounds.top<<Bounds.right<<Bounds.bottom<<"hit"<<quintptr(Hit)<<"attempts/input/error/cursorError"<<Attempts<<Inserted<<InputError<<CursorError
        <<"target/actual/clip"<<Target.x<<Target.y<<Actual.x<<Actual.y<<Clip.left<<Clip.top<<Clip.right<<Clip.bottom
        <<"foreground/pid/class/title"<<quintptr(Current)<<Pid<<QString::fromWCharArray(Class)<<QString::fromWCharArray(Title)<<"gui"<<GotGui<<Gui.flags<<quintptr(Gui.hwndActive)<<quintptr(Gui.hwndFocus)<<quintptr(Gui.hwndMenuOwner);
    return false;
}
bool NativeKey(WORD Key,bool Control=false){
    std::vector<INPUT> Keys;const auto Add=[&](WORD Value,bool Up){INPUT I{};I.type=INPUT_KEYBOARD;I.ki.wVk=Value;I.ki.dwFlags=(Up?KEYEVENTF_KEYUP:0)|((Value>=VK_PRIOR&&Value<=VK_DOWN)?KEYEVENTF_EXTENDEDKEY:0);Keys.push_back(I);};
    if(Control)Add(VK_CONTROL,false);Add(Key,false);Add(Key,true);if(Control)Add(VK_CONTROL,true);
    return SendInput(UINT(Keys.size()),Keys.data(),sizeof(INPUT))==Keys.size();
}
bool Put(const QString& Path,const QByteArray& Bytes){QFile File(Path);return File.open(QIODevice::WriteOnly)&&File.write(Bytes)==Bytes.size();}
QByteArray Read(const QString& Path){QFile File(Path);return File.open(QIODevice::ReadOnly)?File.readAll():QByteArray{};}
bool Wait(std::function<bool()> Predicate,int Timeout=15000){QElapsedTimer Timer;Timer.start();do{if(Predicate())return true;QTest::qWait(20);}while(Timer.elapsed()<Timeout);return false;}
QJsonObject Doc(QJsonObject State,QString Id){for(const auto& Item:State["documents"].toArray())if(Item.toObject()["documentId"].toString()==Id)return Item.toObject();return {};}
QString Fixture(QString Name){return qEnvironmentVariable("HC_DOCUMENT_FIXTURE_ROOT",QString(HC_DOCUMENT_FIXTURES))+"/"+Name;}
// Presses Open in the prompt that the helper process shows for a large text.
bool PressLargeTextOpen(DWORD Pid){
    struct Search{DWORD pid_;std::vector<HWND> windows_;} Value{Pid,{}};
    if(!Pid)return false;
    EnumWindows([](HWND Window,LPARAM Param)->BOOL{auto& Value=*reinterpret_cast<Search*>(Param);DWORD Owner=0;GetWindowThreadProcessId(Window,&Owner);
        if(Owner==Value.pid_&&IsWindowVisible(Window))Value.windows_.push_back(Window);return TRUE;},reinterpret_cast<LPARAM>(&Value));
    Microsoft::WRL::ComPtr<IUIAutomation> Automation;
    if(Value.windows_.empty()||FAILED(CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&Automation))))return false;
    for(const auto Window:Value.windows_)for(const wchar_t* Name:{L"Open(O)",L"Open",L"\xc5f4\xae30(O)",L"\xc5f4\xae30"}){
        Microsoft::WRL::ComPtr<IUIAutomationElement> Root,Button;Microsoft::WRL::ComPtr<IUIAutomationCondition> ByName,ByType,Both;Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> Invoke;
        VARIANT Text{};Text.vt=VT_BSTR;Text.bstrVal=SysAllocString(Name);const auto Free=qScopeGuard([&]{VariantClear(&Text);});
        VARIANT Type{};Type.vt=VT_I4;Type.lVal=UIA_ButtonControlTypeId;
        if(SUCCEEDED(Automation->ElementFromHandle(Window,&Root))&&Root
            &&SUCCEEDED(Automation->CreatePropertyCondition(UIA_NamePropertyId,Text,&ByName))&&SUCCEEDED(Automation->CreatePropertyCondition(UIA_ControlTypePropertyId,Type,&ByType))
            &&SUCCEEDED(Automation->CreateAndCondition(ByName.Get(),ByType.Get(),&Both))&&SUCCEEDED(Root->FindFirst(TreeScope_Descendants,Both.Get(),&Button))&&Button
            &&SUCCEEDED(Button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&Invoke)))&&Invoke&&SUCCEEDED(Invoke->Invoke()))return true;
    }
    return false;
}
class Native final {
public:
    QWidget parent_; HMODULE module_=nullptr; HWND viewer_=nullptr;
    Native(){parent_.resize(1000,700);parent_.show();const auto Dll=QCoreApplication::applicationDirPath()+'/' + hc::layout::HyperViewerPackage + "/HyperViewer.dll";
        module_=LoadLibraryExW(reinterpret_cast<LPCWSTR>(Dll.utf16()),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if(module_){using Create=HWND(*)(HWND,LPRECT,DWORD);RECT Rect{0,0,1000,700};auto Fn=reinterpret_cast<Create>(GetProcAddress(module_,"DVP_CreateViewer"));if(Fn)viewer_=Fn(reinterpret_cast<HWND>(parent_.winId()),&Rect,0);}}
    ~Native(){if(viewer_)DestroyWindow(viewer_);if(module_)FreeLibrary(module_);}
    QJsonObject Call(QJsonObject Request){using Fn=BOOL(*)(HWND,const char*,UINT,char*,UINT*);auto Invoke=module_?reinterpret_cast<Fn>(GetProcAddress(module_,"HC_DocumentCommand")):nullptr;
        const auto Input=QJsonDocument(Request).toJson(QJsonDocument::Compact);QByteArray Output(HostPayloadLimit,Qt::Uninitialized);UINT Size=Output.size();
        if(!Invoke||!viewer_||!Invoke(viewer_,Input.constData(),Input.size(),Output.data(),&Size))return {{"error","not-ready"}};
        Output.resize(Size);return QJsonDocument::fromJson(Output).object();}
};
class Source final:public IContentSource{
public:
    std::shared_ptr<IStorageProvider> provider_; EntrySnapshot entry_;
    EntrySnapshot Describe()const override{return entry_;}
    Task<std::shared_ptr<IReadStream>> OpenRead(OperationContext Context)override{return provider_->OpenRead(entry_.id_,Context);}
    Task<Unit> Verify(OperationContext Context)override{auto At=provider_->Stat(entry_.id_,Context).get();return Ready<Unit>(At.HasValue()?Result<Unit>{Unit{}}:Result<Unit>{At.Failure()});}
};
std::shared_ptr<Source> Content(QString Path){auto Reader=MakeNativeReadProvider(LocatorKind::Local);auto At=Reader->Resolve({LocatorKind::Local,Path.toStdString()},{}).get();if(!At.HasValue())return {};auto Result=std::make_shared<Source>();Result->provider_=Reader;Result->entry_=At.Value();return Result;}
class Lease final:public IMaterializedFileLease{
public:
    EntrySnapshot entry_;std::shared_ptr<std::atomic<int>> live_;QString local_;
    Lease(EntrySnapshot Entry,std::shared_ptr<std::atomic<int>> Live,QString Local={}):entry_(Entry),live_(Live),local_(std::move(Local)){++*live_;}
    ~Lease(){--*live_;}
    std::string LocalPath()const override{return local_.isEmpty()?entry_.locator_.root_:local_.toStdString();}
    EntrySnapshot Describe()const override{return entry_;}
    std::size_t Depth()const override{return 0;}
};
class Materializer final:public IMaterializer{
public:
    std::shared_ptr<std::atomic<int>> live_;QString copyRoot_;
    Task<std::shared_ptr<IMaterializedFileLease>> Materialize(MaterializationRequest Request,OperationContext Context)override{
        if(auto Stop=Context.Check({"test"}))return Ready<std::shared_ptr<IMaterializedFileLease>>(*Stop);
        QString Local;if(!copyRoot_.isEmpty()){const auto Entry=Request.source_->Describe();Local=copyRoot_+'/'+QFileInfo(QString::fromStdString(Entry.name_)).fileName();if(!QFile::exists(Local)&&!QFile::copy(QString::fromStdString(Entry.locator_.root_),Local))return Ready<std::shared_ptr<IMaterializedFileLease>>(Error{ErrorCategory::Unavailable,"test-materialize-copy"});}
        return Ready<std::shared_ptr<IMaterializedFileLease>>(std::shared_ptr<IMaterializedFileLease>(std::make_shared<Lease>(Request.source_->Describe(),live_,Local)));}
    MaterializationCleanup Recover()override{return {};}
    MaterializationCleanup DrainCleanup()override{return {};}
};
PluginViewerOptions Options(){PluginViewerOptions Result;Result.executable_=QCoreApplication::applicationDirPath()+"/hc-plugin-host-x64.exe";
    Result.manifestPath_=QCoreApplication::applicationDirPath()+'/' + hc::layout::HyperViewerPackage + "/hyperviewer.json";auto Inspected=InspectManifestFile(Result.manifestPath_);
    if(Inspected.HasValue()){Result.binaryPath_=Inspected.Value().binaryPath_;const auto Manifest=Inspected.Value().manifest_;Result.approval_={Manifest,true,false,Manifest.permissions_};}return Result;}
}
class DocumentP3Tests final:public QObject{
    Q_OBJECT
private slots:
void largeTextConfirmation()
{
    QTemporaryDir Root;
    const auto Path = Root.filePath("large-text.txt");
    // Short lines: a line above 8 MiB opens read-only.
    QVERIFY(Put(Path, (QByteArray(63, 't') + '\n').repeated(512 * 1024)));
    for (const bool Hosted : {false, true}) {
        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"), Hosted);
        Workspace.resize(850, 600);
        Workspace.show();
        auto Open = [&] { return Workspace.Handle({{"action","open"},{"path",Path}})["documentId"].toString(); };
        auto Prompt = [&]() -> QMessageBox* {
            for (auto* Candidate : Workspace.findChildren<QMessageBox*>("largeTextOpenConfirmation"))
                if (Candidate->isVisible()) return Candidate;
            return nullptr;
        };
        QVERIFY(!Open().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(Prompt(), 10000);
        Prompt()->button(QMessageBox::Cancel)->click();
        QTRY_VERIFY_WITH_TIMEOUT(Workspace.Snapshot()["documents"].toArray().isEmpty(), 10000);

        const auto Id = Open();
        QVERIFY(!Id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(Prompt(), 10000);
        Prompt()->button(QMessageBox::Open)->click();
        const bool Ready = Wait([&] {
            const auto State = Doc(Workspace.Snapshot(), Id)["lifecycle"].toString();
            return State == "ready" || State == "failed";
        }, 20000);
        const auto State = Doc(Workspace.Snapshot(), Id);
        QVERIFY2(Ready && State["lifecycle"] == "ready", QJsonDocument(State).toJson(QJsonDocument::Compact).constData());
        QVERIFY(!Prompt());
        QVERIFY(!Doc(Workspace.Snapshot(), Id)["view"].toObject()["readOnly"].toBool());
        QVERIFY(!Workspace.Handle({{"action","replaceText"},{"documentId",Id},{"text","edited"}}).contains("error"));
        QVERIFY(Wait([&] { return Doc(Workspace.Snapshot(), Id)["dirty"].toBool(); }));
        Workspace.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        QVERIFY(!Workspace.Handle({{"action","close"},{"documentId",Id},{"discard",true}}).contains("error"));
    }
}
void quickPreviewBenchmark()
{
    const int Size = qEnvironmentVariableIntValue("HC_PREVIEW_BENCH_BYTES");
    if (Size <= 0 || Size > 100 * 1024 * 1024) QSKIP("Explicit benchmark size required");
    QTemporaryDir Root; const auto Path = Root.filePath("bench.txt"); QByteArray Bytes(Size, 'a');
    if (!qEnvironmentVariableIsSet("HC_PREVIEW_BENCH_LONG_LINE")) for (int At = 79; At < Bytes.size(); At += 80) Bytes[At] = '\n';
    QVERIFY(Put(Path, Bytes)); Bytes.clear();
    QWidget Main; Main.resize(900, 600); Main.show();
    for (int Run = 0; Run < 5; ++Run) {
        QtPluginViewerController Controller(&Main, [&] { return MakeNativeMaterializer(Root.path().toStdString()); });
        auto Choice = Options(); Choice.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
        auto* Surface = new QtPluginViewerSurface(&Controller, &Main); Surface->resize(Main.size()); Surface->show();
        const auto Start = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        QElapsedTimer Timer; Timer.start(); Surface->Open(Choice, Content(Path));
        QVERIFY2(Wait([&] { return Surface->IsReady() || Surface->Snapshot().error_.has_value(); }, 60000) && Surface->IsReady(), qPrintable(QString::fromStdString(Surface->Snapshot().error_ ? Surface->Snapshot().error_->code_ : "cold preview failed") + QString::fromUtf8(QJsonDocument(Surface->Details().documentState_).toJson(QJsonDocument::Compact)))); const auto Cold = Timer.elapsed();
        const auto Process = Surface->Details().host_.processId_;
        QTest::qWait(150); Surface->Close(); delete Surface; QTest::qWait(250);
        Surface = new QtPluginViewerSurface(&Controller, &Main); Surface->resize(Main.size()); Surface->show();
        Timer.restart(); Surface->Open(Choice, Content(Path)); bool Reported = false; QVERIFY(Wait([&] { if (!Reported && Timer.elapsed() > 500) { Reported = true; qInfo().noquote() << "Cached pending" << QJsonDocument(Surface->Details().documentState_).toJson(QJsonDocument::Compact); } return Surface->IsReady(); }, 60000));
        QCOMPARE(Surface->Details().host_.processId_, Process);
        qInfo().noquote() << QJsonDocument(QJsonObject{{"run",Run},{"bytes",Size},{"coldReadyMs",Cold},{"cachedReadyMs",Timer.elapsed()},
            {"process",QString::number(Process)},{"startUs",double(Start)},{"source",Path}}).toJson(QJsonDocument::Compact);
        Surface->Close(); delete Surface; Controller.CloseAll(); QVERIFY(Wait([&] { return Controller.IsIdle(); }, 15000));
    }
}
void nativeNetworkPreviewReadsAndSavesDirectly()
{
    const auto Network = qEnvironmentVariable("HC_PREVIEW_NETWORK_ROOT");
    if (Network.isEmpty()) QSKIP("An explicit SMB/RDP test root is required");
    QTemporaryDir Root(QDir(Network).filePath("hc-preview-XXXXXX")); QVERIFY(Root.isValid());
    const auto Path = Root.filePath("network.txt"); QVERIFY(Put(Path, "network original"));
    auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
    auto Entry = Reader->Resolve({LocatorKind::Smb, Path.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
    auto Input = std::make_shared<ProviderContentSource>(Reader, Entry.Value());
    const QByteArray Probe("network original"); const auto* Prefix = reinterpret_cast<const std::byte*>(Probe.constData());
    Input->RememberPrefix({Prefix, Prefix + Probe.size()});
    int Copies = 0; QWidget Main; Main.resize(900,600); Main.show();
    QtPluginViewerController Controller(&Main, [&] { ++Copies; return MakeNativeMaterializer(QDir::tempPath().toStdString()); });
    QtPluginViewerSurface Surface(&Controller, &Main); Surface.resize(Main.size()); Surface.show();
    auto Choice = Options(); Choice.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
    Choice.writer_ = MakeNativeWritableStorage(LocatorKind::Smb, Reader);
    QElapsedTimer Elapsed; Elapsed.start(); Surface.Open(Choice, Input);
    QVERIFY2(Wait([&] { return Surface.IsReady(); }, 30000), Surface.Snapshot().error_ ? Surface.Snapshot().error_->code_.c_str() : "network-preview-not-ready");
    qInfo() << "Network first ready ms:" << Elapsed.elapsed(); QCOMPARE(Copies, 0);
    const auto Id = Surface.Details().documentState_["documents"].toArray().first().toObject()["documentId"].toString();
    auto Send = [&](QJsonObject Request) { const auto Queued = Surface.SendDocument(Request); return Queued.HasValue()
        && Wait([&] { return Surface.Details().commandSequence_ >= Queued.Value(); }) && !Surface.Details().commandError_; };
    QVERIFY(Send({{"action","replaceText"},{"documentId",Id},{"text","network edited"}}));
    QVERIFY(Send({{"action","save"},{"documentId",Id}}));
    QVERIFY(Wait([&] { const auto State = Doc(Surface.Details().documentState_,Id); return !State["dirty"].toBool() && !State["saving"].toBool(); }));
    QCOMPARE(Read(Path), QByteArray("network edited"));
    QVERIFY(Put(Path, "outside change"));
    QVERIFY(Send({{"action","replaceText"},{"documentId",Id},{"text","must not overwrite"}}));
    QVERIFY(Send({{"action","save"},{"documentId",Id}}));
    QVERIFY(Wait([&] { return Doc(Surface.Details().documentState_,Id)["saveState"] == "conflict"; }));
    QCOMPARE(Read(Path), QByteArray("outside change"));
    Surface.Close(); Controller.CloseAll(); QVERIFY(Wait([&] { return Controller.IsIdle(); }));
}
void quickPreviewDetectsNativeImage()
{
    QTemporaryDir Root;
    const auto Path = Root.filePath("preview.png");
    QImage Image(128, 128, QImage::Format_RGB32);
    for (int Y = 0; Y < Image.height(); ++Y) {
        for (int X = 0; X < Image.width(); ++X)
            Image.setPixel(X, Y, qRgb(X * Y % 251, X ^ Y, (X * X + Y * Y) % 251));
    }
    QVERIFY(Image.save(Path));
    QVERIFY(QFileInfo(Path).size() > 8192);
    auto Provider = MakeNativeReadProvider(LocatorKind::Local);
    auto Entry = Provider->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get();
    QVERIFY(Entry.HasValue());
    auto Input = std::make_shared<ProviderContentSource>(Provider, Entry.Value());

    std::atomic<int> PngProbes{0};
    PluginViewerSelectionPolicy Policy;
    Policy.builtinProbe_ = [&](const EntrySnapshot&, std::span<const std::byte> Prefix) {
        if (Prefix.size() >= 8 && QByteArrayView(reinterpret_cast<const char*>(Prefix.data()), 8) == QByteArrayView("\x89PNG\r\n\x1a\n", 8))
            ++PngProbes;
        return false;
    };
    QWidget Main; Main.resize(900, 600); Main.show();
    QtPluginViewerController Controller(&Main, [&] { return MakeNativeMaterializer(Root.path().toStdString()); });
    QtPluginViewerSurface Surface(&Controller, &Main); Surface.resize(Main.size()); Surface.show();
    auto Choice = Options(); Choice.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
    Surface.OpenAutomatic({Choice}, Input, std::move(Policy));
    QVERIFY2(Wait([&] { return Surface.IsReady() || Surface.Snapshot().error_.has_value(); }, 30000) && Surface.IsReady(),
        Surface.Snapshot().error_ ? Surface.Snapshot().error_->code_.c_str() : "quick-preview-not-ready");
    QVERIFY(Wait([&] {
        const auto Docs = Surface.Details().documentState_["documents"].toArray();
        if (Docs.isEmpty()) return false;
        const auto Item = Docs.first().toObject();
        return !Item["loading"].toBool() && Item["error"].toString().isEmpty()
            && Item["view"].toObject()["viewId"].toString() == "image";
    }));
    QCOMPARE(PngProbes.load(), 1);
    Surface.Close(); Controller.CloseAll(); QVERIFY(Wait([&] { return Controller.IsIdle(); }));
}
void quickPreviewReusesAndExpiresHost()
{
    QTemporaryDir Root; const auto First = Root.filePath("first.txt"), Second = Root.filePath("second.txt");
    QVERIFY(Put(First, "first")); QVERIFY(Put(Second, "second"));
    QWidget Main; Main.resize(900, 600); Main.show();
    int Copies = 0;
    QtPluginViewerController Controller(&Main, [&]() { ++Copies; return MakeNativeMaterializer(Root.path().toStdString()); }, 1000);
    auto Choice = Options(); Choice.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
    auto* Surface = new QtPluginViewerSurface(&Controller, &Main); Surface->resize(Main.size()); Surface->show();
    QElapsedTimer FirstOpen; FirstOpen.start(); Surface->Open(Choice, Content(First));
    QVERIFY(Wait([&] { return Surface->IsReady(); }, 30000));
    qInfo() << "Preview first ready ms:" << FirstOpen.elapsed();
    const auto Process = Surface->Details().host_.processId_; QVERIFY(Process);
    QCOMPARE(Copies, 0);
    QElapsedTimer Switch; Switch.start(); QVERIFY(Surface->OpenPrepared({{Content(Second), {}}}));
    QVERIFY(Wait([&] { return Surface->IsReady(); })); QCOMPARE(Surface->Details().host_.processId_, Process);
    qInfo() << "Preview switch ready ms:" << Switch.elapsed();
    Surface->Close(); delete Surface;
    QTest::qWait(250);
    Surface = new QtPluginViewerSurface(&Controller, &Main); Surface->resize(Main.size()); Surface->show();
    QElapsedTimer Reopen; Reopen.start(); Surface->Open(Choice, Content(First));
    QVERIFY(Wait([&] { return Surface->IsReady(); }, 30000));
    qInfo() << "Preview cached reopen ms:" << Reopen.elapsed(); QCOMPARE(Surface->Details().host_.processId_, Process);
    Surface->Close(); delete Surface;
    QVERIFY(Wait([&] { return Controller.IsIdle(); }, 10000));
    Surface = new QtPluginViewerSurface(&Controller, &Main); Surface->resize(Main.size()); Surface->show();
    Surface->Open(Choice, Content(Second));
    QVERIFY(Wait([&] { return Surface->IsReady(); }, 30000)); QVERIFY(Surface->Details().host_.processId_ != Process);
    Controller.CloseAll(); QVERIFY(Wait([&] { return Controller.IsIdle(); })); delete Surface;
}
void quickPreviewEpubReopens_data()
{
    QTest::addColumn<bool>("ReplaceSurface");
    QTest::newRow("same-surface") << false;
    QTest::newRow("new-surface") << true;
}
void quickPreviewEpubReopens()
{
    QFETCH(bool, ReplaceSurface);
    QTemporaryDir Root;
    const auto Book = epub::CreateBook({"Preview reopen", {}, "en", "Preview chapter"});
    QVERIFY2(Book.error_.isEmpty(), qPrintable(Book.error_));
    const auto Path = Root.filePath("reopen.epub");
    QVERIFY(Put(Path, Book.bytes_));
    QWidget Main; Main.resize(900, 600); Main.show();
    QtPluginViewerController Controller(&Main, [&] { return MakeNativeMaterializer(Root.path().toStdString()); }, 30000);
    auto Choice = Options(); Choice.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
    auto Surface = std::make_unique<QtPluginViewerSurface>(&Controller, &Main);
    const auto Cleanup = qScopeGuard([&] { Surface->Close(); Controller.CloseAll(); Wait([&] { return Controller.IsIdle(); }, 30000); });
    const auto ReaderReady = [&] {
        const auto Documents = Surface->Details().documentState_["documents"].toArray();
        if (!Surface->IsReady() || Documents.size() != 1) return false;
        const auto View = Documents[0].toObject()["view"].toObject();
        return View["ready"].toBool() && !View["epub"].toObject()["text"].toString().trimmed().isEmpty();
    };
    quint32 PreviewProcess = 0;
    for (int Cycle = 0; Cycle < 3; ++Cycle) {
        Surface->resize(Main.size()); Surface->show(); Surface->Open(Choice, Content(Path));
        Wait([&] { return ReaderReady() || Surface->Snapshot().status_ == hc::viewer::ViewerStatus::Failed; }, 30000);
        const bool Loaded = ReaderReady();
        if (!Loaded) {
            const auto State = Surface->Snapshot();
            qWarning() << "EPUB preview failed at cycle" << Cycle << "error"
                << (State.error_ ? QString::fromStdString(State.error_->code_) : QString{});
            qWarning().noquote() << QJsonDocument(Surface->Details().documentState_).toJson(QJsonDocument::Compact);
        }
        QVERIFY(Loaded);
        const auto Details = Surface->Details();
        if (Cycle == 0) PreviewProcess = Details.host_.processId_;
        QCOMPARE(Details.host_.processId_, PreviewProcess);
        const auto Child = reinterpret_cast<HWND>(Details.child_.toULongLong(nullptr, 16));
        QVERIFY2(IsWindowVisible(GetWindow(Child, GW_CHILD)),
            "Reopened EPUB workspace must cover the native Opening container");
        const auto View = Details.documentState_["documents"].toArray()[0].toObject()["view"].toObject();
        QCOMPARE(View["viewId"].toString(), QString("epub"));
        QVERIFY(!View["epub"].toObject()["text"].toString().trimmed().isEmpty());
        qInfo() << "EPUB preview cycle" << Cycle << "host" << Details.host_.processId_
            << "visible" << bool(IsWindowVisible(GetWindow(Child, GW_CHILD)));
        // Ctrl+Q first lets the workspace finish its asynchronous document close.
        QVERIFY(Surface->SendDocument({{"action", "requestViewerClose"}}).HasValue());
        QVERIFY(Wait([&] { return Surface->Details().documentState_["closeRequested"].toBool(); }, 30000));
        Surface->Close();
        if (ReplaceSurface) Surface = std::make_unique<QtPluginViewerSurface>(&Controller, &Main);
        QTest::qWait(500);
    }
}
void statusBarMeasuredLayout(){
    DocumentStatusBar Bar;Bar.resize(1400,32);Bar.show();
    QList<DocumentStatusField> Fields{{"position",QString::fromUtf8("줄 88 / 109 · 열 6"),"88:6 / 109",{},"text.goToLine"},{"encoding","UTF-8 (BOM)","UTF-8 BOM"},{"eol","CRLF"}};
    for(int I=0;I<8;++I)Fields.append(DocumentStatusField{QString("extra%1").arg(I),QString("metadata %1 with long text").arg(I),{},{},{},false});
    Fields.append(DocumentStatusField{"mode",QString::fromUtf8("편집"),{},{},{},true,true});
    Fields.append(DocumentStatusField{"state",QString::fromUtf8("저장 실패 · 미저장"),{},{},{},true,true});
    Bar.SetFields(Fields);QCoreApplication::processEvents();
    auto VisibleExtras=[&]{int Count=0;for(int I=0;I<8;++I)if(!Bar.findChild<QWidget*>(QString("status.extra%1").arg(I))->isHidden())++Count;return Count;};
    const auto Wide=VisibleExtras();QVERIFY(Wide>0);
    Bar.resize(640,Bar.height());QCoreApplication::processEvents();QVERIFY(VisibleExtras()<Wide);
    for(const auto& Field:Fields)if(Field.essential_){auto* Item=Bar.findChild<QWidget*>("status."+Field.id_);QVERIFY(!Item->isHidden());QVERIFY(Bar.rect().contains(Item->geometry()));}
    QString Command;Bar.activated_=[&](const QString& Id){Command=Id;};Bar.findChild<QToolButton*>("status.position")->click();QCOMPARE(Command,QString("text.goToLine"));
    Bar.resize(1400,Bar.height());QCoreApplication::processEvents();QCOMPARE(VisibleExtras(),Wide);
    Bar.grab().save(QCoreApplication::applicationDirPath()+"/statusbar-layout.png");
}
void statusBarWorkspace(){
    QTemporaryDir Root;const auto Path=Root.filePath("status.py");QVERIFY(Put(Path,QByteArray::fromHex("efbbbf")+"alpha\r\nbeta\r\n"));
    DocumentWorkspaceWidget Viewer(Root.filePath("recovery"));Viewer.resize(960,600);Viewer.show();
    Viewer.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
    const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";}));
    auto* Bar=static_cast<DocumentStatusBar*>(Viewer.findChild<QWidget*>("documentStatusBar"));QVERIFY(Bar);
    auto Text=[&](const QString& Key){for(const auto& Field:Bar->Fields())if(Field.id_==Key)return Field.text_;return QString{};};
    QTRY_VERIFY(Text("encoding").contains("BOM"));QCOMPARE(Text("eol"),QString("CRLF"));
    auto* Pane=Viewer.findChild<DocumentViewPane*>();QVERIFY(Pane);auto* Input=Pane->findChild<QTextView*>();QVERIFY(Input);
    Input->goToPosition(2,3);QTRY_VERIFY(Text("position").contains(QString::fromUtf8("줄 2")));
    Pane->Execute({{"action","replaceText"},{"text","changed\r\n"}});QTRY_VERIFY(Text("state").contains(QString::fromUtf8("미저장")));
    Input->setLineEnding(QTextView::LF);QTRY_COMPARE(Text("eol"),QString("LF"));
    QTRY_VERIFY(Text("position").contains("/ 2"));
    Viewer.ShowShellError("status-test-error");QTRY_VERIFY(Text("state").contains(QString::fromUtf8("오류")));QVERIFY(Text("state").contains(QString::fromUtf8("미저장")));QVERIFY(!Text("position").isEmpty());
    Viewer.grab().save(QCoreApplication::applicationDirPath()+"/statusbar-workspace.png");
    Viewer.RequestClose();QVERIFY(Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty();}));
}
// 오류 화면(Carbon 시안 er-12 · er-10 · 결정 8): 열기 실패는 빈 문서 자리 대신 오류 패널(빈 상태 배치) — 한국어 제목 · 원인,
// 코드는 접힌 세부 정보에만. 파일 없음은 '다른 파일 선택…' · '다시 시도', '다시 시도'는 실제로 다시 연다.
void openFailureErrorScreen(){
    QTemporaryDir Root;const auto Path=Root.filePath(QString::fromUtf8("없는 파일.txt"));
    DocumentWorkspaceWidget Viewer(Root.filePath("recovery"));Viewer.resize(960,600);Viewer.show();
    Viewer.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
    const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(!Id.isEmpty());
    QVERIFY(Wait([&]{return !Doc(Viewer.Snapshot(),Id)["error"].toString().isEmpty();}));
    auto* Panel=Viewer.findChild<fm::ui::ErrorPanel*>("documentOpenError");QVERIFY(Panel);QTRY_VERIFY(Panel->isVisible());
    QCOMPARE(Panel->placement(),fm::ui::ErrorPanel::Page);
    QVERIFY2(Panel->title().contains(QString::fromUtf8("없는 파일.txt를 열지 못했습니다")),qPrintable(Panel->title()));
    QVERIFY(!Panel->description().contains("document-"));QVERIFY2(Panel->detailsSummary().contains("document-file-missing"),qPrintable(Panel->detailsSummary()));
    QVERIFY(Panel->detailsText().contains(QDir::toNativeSeparators(Path)));QVERIFY(!Panel->isDetailsExpanded());
    QVERIFY(Panel->action("open")&&Panel->action("reload"));QCOMPARE(Panel->action("open")->role(),fm::ui::Button::Primary);
    auto* Pane=Viewer.findChild<DocumentViewPane*>();QVERIFY(Pane);QCOMPARE(Panel->geometry(),Pane->rect());
    // 탭은 글자 ' · 오류' 대신 이름 뒤 빨간 점(시안 er-12 .dtab) — 제목은 이름 그대로, 오류는 errorText(도구 설명 · 접근성 이름).
    fm::dock::DockWidget* Dock=nullptr;for(auto* Candidate:Viewer.findChildren<fm::dock::DockWidget*>())if(Candidate->isAncestorOf(Pane))Dock=Candidate;
    QVERIFY(Dock);QTRY_COMPARE(Dock->errorText(),QString::fromUtf8("오류"));QVERIFY(!Dock->title().contains(QString::fromUtf8("오류")));
    QVERIFY(Dock->title().startsWith(QString::fromUtf8("없는 파일.txt")));
    Viewer.grab().save(QCoreApplication::applicationDirPath()+"/open-failure-error-screen.png");
    QVERIFY(Put(Path,"recovered\n"));Panel->action("reload")->click();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";}));QTRY_VERIFY(!Panel->isVisible());
    QTRY_VERIFY(Dock->errorText().isEmpty());
    Viewer.RequestClose();QVERIFY(Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty();}));
}
void statusBarEpubSource(){
    const auto Path=qEnvironmentVariable("HC_EPUB_READER_EPUB");if(Path.isEmpty())QSKIP("EPUB fixture required");QFile File(Path);QVERIFY(File.open(QIODevice::ReadOnly));
    QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());EpubSourceEditor Editor(File.readAll(),Path);Editor.SetRecoveryEnabled(false);Editor.resize(960,640);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
    QString Chapter;for(const auto& Value:Editor.Snapshot()["resources"].toArray()){const auto Row=Value.toObject();if(Row["mediaType"]=="application/xhtml+xml"){Chapter=Row["path"].toString();break;}}
    QVERIFY(!Chapter.isEmpty());QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource",Chapter}})["accepted"].toBool());Editor.SetSourceVisible(true);
    QSignalSpy Changed(&Editor,&EpubSourceEditor::StatusChanged);QVERIFY(Editor.Execute({{"action","epub.edit.cursor"},{"position",0},{"anchor",0}})["accepted"].toBool());QVERIFY(Changed.count()>0);
    auto Fields=Editor.StatusFields();auto Find=[&](const QString& Id){for(const auto& Field:Fields)if(Field.id_==Id)return Field.text_;return QString{};};
    QVERIFY(Find("position").contains(QString::fromUtf8("줄 1")));QCOMPARE(Find("encoding"),QString("UTF-8"));QCOMPARE(Find("resource"),Chapter);QVERIFY(!Find("validation").isEmpty());
    Editor.SetSourceVisible(false);Fields=Editor.StatusFields();QVERIFY(Find("position").isEmpty());QVERIFY(!Find("problems").isEmpty());
}
void statusBarPdfAndImage(){
    auto Pdf=ReadDocumentFile(Fixture("basic.pdf"));QVERIFY(Pdf.HasValue());DocumentViewPane Pane;QVERIFY(Pane.Load(Pdf.Value(),false));
    auto Fields=Pane.StatusFields();auto Text=[&](const QString& Key){for(const auto& Field:Fields)if(Field.id_==Key)return Field.text_;return QString{};};
    QVERIFY(Text("page").contains("1 / 2"));Pane.Execute({{"action","pdf.page"},{"page",1}});Fields=Pane.StatusFields();QVERIFY(Text("page").contains("2 / 2"));
    // 첫 결과가 1번이다. 찾기는 뒤에서 돌고 다 훑으면 searching 이 꺼진다.
    Pane.Execute({{"action","pdf.page"},{"page",0}});Pane.Execute({{"action","pdf.search"},{"text","search"}});QTRY_VERIFY(!Pane.ViewState()["searching"].toBool());
    const int Found=Pane.ViewState()["searchCount"].toInt();QVERIFY(Found>0);Fields=Pane.StatusFields();QCOMPARE(Text("search"),QString("찾기 1 / %1").arg(Found));
    TextInput Input;Input.viewId_="image";Input.path_="sample.png";Input.image_=QImage(320,200,QImage::Format_ARGB32);Input.image_.fill(Qt::blue);DocumentViewPane Image;QVERIFY(Image.Load(Input,false));Fields=Image.StatusFields();QVERIFY(Text("dimensions").contains("320"));QVERIFY(Text("fit").contains("%"));
}

void workspaceReactivation_data(){
    QTest::addColumn<bool>("Hosted");QTest::addColumn<QString>("Kind");QTest::addColumn<bool>("Minimize");
    for(bool Hosted:{false,true})for(const auto& Kind:{QString("text"),QString("pdf"),QString("image"),QString("hwp"),QString("hwpx")})for(bool Minimize:{false,true})
        QTest::newRow(qPrintable(QString("%1-%2-%3").arg(Hosted?"viewer":"editor",Kind,Minimize?"minimize":"switch")))<<Hosted<<Kind<<Minimize;
}
void workspaceReactivation(){
    QFETCH(bool,Hosted);QFETCH(QString,Kind);QFETCH(bool,Minimize);QTemporaryDir Root;
    const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");if((Kind=="hwp"||Kind=="hwpx")&&Corpus.isEmpty())QSKIP("RHWP corpus required");
    QString Path=Root.filePath("input.txt");QVERIFY(Put(Path,"body alpha"));
    if(Kind=="pdf")Path=Fixture("basic.pdf");
    if(Kind=="image"){for(int I=0;I<3;++I){QImage Image(80,80,QImage::Format_RGB32);Image.fill(QColor(30+I*60,70,100));QVERIFY(Image.save(Root.filePath(QString("image%1.png").arg(I))));}Path=Root.filePath("image0.png");}
    if(Kind=="hwp"||Kind=="hwpx")Path=Corpus+(Kind=="hwp"?"/c02.hwp":"/c07.hwpx");
    DocumentWorkspaceWidget Viewer(Root.filePath("recovery"),Hosted);Viewer.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
    if(Kind=="hwp"||Kind=="hwpx"){QFile Inventory(QCoreApplication::applicationDirPath()+"/runtime-inventory.json");QVERIFY(Inventory.open(QIODevice::ReadOnly));Viewer.ConfigureHwp(MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),QCryptographicHash::hash(Inventory.readAll(),QCryptographicHash::Sha256).toHex()));}
    Viewer.resize(900,700);Viewer.show();const auto Window=reinterpret_cast<HWND>(Viewer.winId());Foreground(Window);QTRY_COMPARE(GetForegroundWindow(),Window);
    const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";},45000));
    auto* Pane=Viewer.findChild<DocumentViewPane*>();QVERIFY(Pane);
    // Two toolbar rows keep the workspace toolbar (and this field) across view reloads; one row hides it with a document.
    {auto Chrome=Viewer.ChromeSettings();Chrome["toolbarLayout"]="split";QVERIFY(Viewer.ApplyChromeSettings(Chrome));}
    auto* ToolbarField=new QLineEdit;Viewer.findChild<QToolBar*>("mainToolbar")->addWidget(ToolbarField);QTRY_VERIFY(ToolbarField->isVisible());
    int Acks=0;if(auto* Hwp=Viewer.findChild<HwpOpenWindow*>())for(auto* W:Hwp->findChildren<QWidget*>())if(auto* B=dynamic_cast<HwpProcessBackend*>(W))
        connect(B,&HwpSdiBackend::EditorReply,&Viewer,[&](quint64,QJsonObject R){if(R["requestType"]=="DocumentNavigate"&&R["ok"].toBool())++Acks;});
    QProcess Peer;Peer.start(QCoreApplication::applicationFilePath(),{"--focus-peer"});QVERIFY(Wait([&]{return Peer.canReadLine();}));
    const auto Other=reinterpret_cast<HWND>(Peer.readLine().trimmed().toULongLong());QVERIFY(IsWindow(Other));
    const auto Cleanup=qScopeGuard([&]{SendMessageW(Other,WM_APP+117,reinterpret_cast<WPARAM>(Window),0);Peer.kill();Peer.waitForFinished();Viewer.RequestClose();Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty();},30000);});
    ShowWindow(Other,SW_SHOWNOACTIVATE);Foreground(Window);QTRY_COMPARE(GetForegroundWindow(),Window);
    for(int Cycle=0;Cycle<2;++Cycle){
        QTest::qWait(50);ToolbarField->setFocus();QCOMPARE(QApplication::focusWidget(),ToolbarField);
        QVERIFY(AllowSetForegroundWindow(DWORD(Peer.processId())));
        if(Minimize)Viewer.showMinimized();SendMessageW(Other,WM_APP+117,reinterpret_cast<WPARAM>(Other),0);QTRY_COMPARE(GetForegroundWindow(),Other);
        ToolbarField->setFocus(Qt::ActiveWindowFocusReason);QTest::qWait(60);QCOMPARE(GetForegroundWindow(),Other);
        if(Minimize)ShowWindow(Window,SW_RESTORE);SendMessageW(Other,WM_APP+117,reinterpret_cast<WPARAM>(Window),0);QTRY_COMPARE(GetForegroundWindow(),Window);
        QWidget* Input=Pane->InputWidget();while(Input&&Input->focusProxy())Input=Input->focusProxy();QVERIFY(Input);QTRY_COMPARE(QApplication::focusWidget(),Input);
        QVERIFY(GetFocus()&&(GetFocus()==Window||IsChild(Window,GetFocus())));
        if(Kind=="text"){QVERIFY(NativeKey('X'));auto* Text=Pane->findChild<QTextView*>();QVERIFY(Text);QTRY_COMPARE(Text->Content().count('x'),Cycle+1);}
        else if(Kind=="pdf"){QVERIFY(NativeKey(Cycle?VK_HOME:VK_END));QTRY_COMPARE(Pane->ViewState()["page"].toInt(),Cycle?0:1);}
        else if(Kind=="image"){QVERIFY(NativeKey(VK_SPACE));QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["path"].toString()==Root.filePath(QString("image%1.png").arg(Cycle+1))&&Viewer.IsIdle();}));}
        else {QVERIFY(NativeKey(Cycle?VK_HOME:VK_NEXT));QTRY_COMPARE_WITH_TIMEOUT(Acks,Cycle+1,10000);}
        QVERIFY(ToolbarField->text().isEmpty());
    }
}
void nativeHwpEditorReactivation_data(){QTest::addColumn<QString>("Name");QTest::newRow("hwp")<<QString("c02.hwp");QTest::newRow("hwpx")<<QString("c05.hwpx");}
void nativeHwpEditorReactivation(){
    QFETCH(QString,Name);const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");if(Corpus.isEmpty())QSKIP("RHWP corpus required");
    QTemporaryDir Root;const auto Original=Read(Corpus+'/'+Name);const auto FileName="focus-"+QUuid::createUuid().toString(QUuid::Id128)+'.'+QFileInfo(Name).suffix();
    const auto Path=Root.filePath(FileName);QVERIFY(Put(Path,Original));
    QProcess Editor;Editor.start(QCoreApplication::applicationDirPath()+"/HyperEditor.exe",{"--rhwp-edit","--config-dir",Root.filePath("config"),"--",Path});QVERIFY(Editor.waitForStarted());
    struct Search{QString name_;DWORD pid_;HWND window_=nullptr;} Target{FileName,DWORD(Editor.processId())};
    const auto Title=[&]{wchar_t Text[1024]{};if(Target.window_)GetWindowTextW(Target.window_,Text,1024);return QString::fromWCharArray(Text);};
    const auto Stop=qScopeGuard([&]{if(Target.window_)PostMessageW(Target.window_,WM_CLOSE,0,0);if(!Editor.waitForFinished(2000)){Editor.kill();Editor.waitForFinished();}});
    QVERIFY(Wait([&]{EnumWindows([](HWND W,LPARAM P)->BOOL{auto& S=*reinterpret_cast<Search*>(P);DWORD Pid=0;GetWindowThreadProcessId(W,&Pid);wchar_t Text[1024]{};GetWindowTextW(W,Text,1024);if(Pid==S.pid_&&QString::fromWCharArray(Text).startsWith(S.name_)){S.window_=W;return FALSE;}return TRUE;},reinterpret_cast<LPARAM>(&Target));return Target.window_&&Title().contains(QString::fromUtf8("한글 문서 편집"));},45000));
    QProcess Peer;Peer.start(QCoreApplication::applicationFilePath(),{"--focus-peer"});QVERIFY(Wait([&]{return Peer.canReadLine();}));const auto Other=reinterpret_cast<HWND>(Peer.readLine().trimmed().toULongLong());QVERIFY(IsWindow(Other));
    const auto StopPeer=qScopeGuard([&]{Peer.kill();Peer.waitForFinished();});
    ShowWindow(Other,SW_SHOWNOACTIVATE);ShowWindow(Target.window_,SW_RESTORE);Foreground(Target.window_);
    QVERIFY2(Wait([&]{return GetAncestor(GetForegroundWindow(),GA_ROOT)==Target.window_;},5000),qPrintable(QString("editor foreground=%1 expected=%2 visible=%3").arg(quintptr(GetForegroundWindow())).arg(quintptr(Target.window_)).arg(IsWindowVisible(Target.window_))));
    for(int Cycle=0;Cycle<2;++Cycle){
        const auto Before=QCryptographicHash::hash(Read(Path),QCryptographicHash::Sha256);
        if(Cycle)ShowWindow(Target.window_,SW_MINIMIZE);Foreground(Other);QTRY_COMPARE(GetForegroundWindow(),Other);
        QTest::qWait(60);QCOMPARE(GetForegroundWindow(),Other);if(Cycle)ShowWindow(Target.window_,SW_RESTORE);
        SendMessageW(Other,WM_APP+117,reinterpret_cast<WPARAM>(Target.window_),0);QTRY_COMPARE(GetAncestor(GetForegroundWindow(),GA_ROOT),Target.window_);
        const auto Thread=GetWindowThreadProcessId(Target.window_,nullptr);
        QVERIFY(Wait([&]{GUITHREADINFO Info{sizeof(GUITHREADINFO)};DWORD Pid=0;if(!GetGUIThreadInfo(Thread,&Info)||!Info.hwndFocus||!IsChild(Target.window_,Info.hwndFocus))return false;GetWindowThreadProcessId(Info.hwndFocus,&Pid);return Pid!=Target.pid_;},10000));
        QVERIFY(NativeKey('X'));QVERIFY(Wait([&]{return Title().contains('*');},10000));
        QVERIFY(NativeKey('S',true));QVERIFY(Wait([&]{return !Title().contains('*')&&QCryptographicHash::hash(Read(Path),QCryptographicHash::Sha256)!=Before;},30000));
    }
    QCOMPARE(Read(Corpus+'/'+Name),Original);QTest::qWait(200);PostMessageW(Target.window_,WM_CLOSE,0,0);
    QVERIFY2(Wait([&]{return Editor.state()==QProcess::NotRunning;},20000),qPrintable(QString("close title=%1 visible=%2 stderr=%3").arg(Title()).arg(IsWindowVisible(Target.window_)).arg(QString::fromUtf8(Editor.readAllStandardError()))));
}
void pdfNavigationKeys_data(){
    QTest::addColumn<bool>("Hosted");QTest::addColumn<int>("Target");
    for(bool Hosted:{false,true})for(int Target=0;Target<4;++Target)
        QTest::newRow(qPrintable(QString("%1-%2").arg(Hosted?"viewer":"editor").arg(Target)))<<Hosted<<Target;
}
void pdfNavigationKeys(){
    QFETCH(bool,Hosted);QFETCH(int,Target);QTemporaryDir Root;
    DocumentWorkspaceWidget Viewer(Root.path(),Hosted);Viewer.resize(900,650);Viewer.show();
    const auto Id=Viewer.Handle({{"action","open"},{"path",Fixture("basic.pdf")}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";}));
    auto* Pdf=Viewer.findChild<QPDFView*>();QVERIFY(Pdf);QCOMPARE(Pdf->totalPageCount(),2);
    auto* Scroll=Pdf->findChild<QScrollArea*>("canvasScrollArea");QVERIFY(Scroll);
    QWidget* Input=Target==0?static_cast<QWidget*>(Pdf):Target==1?Scroll->viewport():Target==2?static_cast<QWidget*>(Scroll):Scroll->verticalScrollBar();
    QCOMPARE(Pdf->focusPolicy(),Qt::StrongFocus);QCOMPARE(Scroll->focusProxy(),Pdf);
    for(const auto Step:{std::pair{Qt::Key_PageDown,1},std::pair{Qt::Key_PageUp,0},std::pair{Qt::Key_End,1},std::pair{Qt::Key_Home,0},std::pair{Qt::Key_PageUp,0}}){
        QTest::keyClick(Input,Step.first);QTRY_COMPARE(Pdf->currentPage(),Step.second);
    }
    QTest::keyClick(Input,Qt::Key_End,Qt::ControlModifier);QTRY_COMPARE(Pdf->currentPage(),1);
    QTest::keyClick(Input,Qt::Key_Home,Qt::ControlModifier);QTRY_COMPARE(Pdf->currentPage(),0);
    QTest::keyClick(Input,Qt::Key_End,Qt::KeypadModifier);QTRY_COMPARE(Pdf->currentPage(),1);QTest::keyClick(Input,Qt::Key_Home,Qt::KeypadModifier);QTRY_COMPARE(Pdf->currentPage(),0);
    Pdf->setZoomLevel(200);QTRY_VERIFY(Scroll->verticalScrollBar()->maximum()>0);
    Scroll->verticalScrollBar()->setValue(0);QTest::keyClick(Input,Qt::Key_Down);QTRY_VERIFY(Scroll->verticalScrollBar()->value()>0);
    QTest::keyClick(Input,Qt::Key_Up);QTRY_COMPARE(Scroll->verticalScrollBar()->value(),0);
    // The page number is a status bar picker; the toolbar's text field (문서에서 찾기) keeps Home/End for editing.
    auto* Field=Viewer.findChild<QLineEdit*>("pdfSearchField");QVERIFY(Field);Field->setText("page");Field->setFocus();
    Pdf->goToPage(1);QTest::keyClick(Field,Qt::Key_Home);QCOMPARE(Pdf->currentPage(),1);QCOMPARE(Field->cursorPosition(),0);
    QTest::keyClick(Field,Qt::Key_End);QCOMPARE(Pdf->currentPage(),1);QCOMPARE(Field->cursorPosition(),Field->text().size());
}
void hwpNavigationKeys_data(){QTest::addColumn<QString>("Name");QTest::newRow("hwp")<<QString("c02.hwp");QTest::newRow("hwpx")<<QString("c07.hwpx");}
void pdfTabNavigationFocus(){
    QTemporaryDir Root;const auto SecondPath=Root.filePath("second.pdf");QVERIFY(QFile::copy(Fixture("basic.pdf"),SecondPath));
    DocumentWorkspaceWidget Viewer(Root.path(),true);Viewer.show();QApplication::setActiveWindow(&Viewer);
    const auto First=Viewer.Handle({{"action","open"},{"path",Fixture("basic.pdf")}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),First)["lifecycle"]=="ready";}));
    auto* Pdf=Viewer.findChild<QPDFView*>();QVERIFY(Pdf);
    const auto Second=Viewer.Handle({{"action","open"},{"path",SecondPath}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Second)["lifecycle"]=="ready";}));
    test::DocumentTabs Tabs(&Viewer);QVERIFY(Tabs);QCOMPARE(Tabs.count(),2);
    QVERIFY(Tabs.tabButton(0));QTest::mouseClick(Tabs.tabButton(0),Qt::LeftButton,Qt::NoModifier,Tabs.tabButton(0)->rect().center());
    QTRY_VERIFY(Pdf->hasFocus());QTest::keyClick(QApplication::focusWidget(),Qt::Key_End);QTRY_COMPARE(Pdf->currentPage(),1);
    QCOMPARE(Doc(Viewer.Snapshot(),Second)["view"].toObject()["page"].toInt(),0);
}
void hwpNavigationKeys(){
    QFETCH(QString,Name);const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");if(Corpus.isEmpty())QSKIP("Pinned RHWP corpus required");
    QTemporaryDir Root;QFile Inventory(QCoreApplication::applicationDirPath()+"/runtime-inventory.json");QVERIFY(Inventory.open(QIODevice::ReadOnly));
    DocumentWorkspaceWidget Viewer(Root.path(),true);Viewer.ConfigureHwp(MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),QCryptographicHash::hash(Inventory.readAll(),QCryptographicHash::Sha256).toHex()));
    Viewer.show();Foreground(reinterpret_cast<HWND>(Viewer.winId()));QApplication::setActiveWindow(&Viewer);
    const auto Pdf=Viewer.Handle({{"action","open"},{"path",Fixture("basic.pdf")}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Pdf)["lifecycle"]=="ready";}));
    const auto Path=Corpus+'/'+Name;const auto Before=Read(Path);
    const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";},45000));
    auto* Window=Viewer.findChild<HwpOpenWindow*>();QVERIFY(Window);QCOMPARE(Window->focusProxy(),Window->Document());
    HwpProcessBackend* Backend=nullptr;for(auto* W:Window->findChildren<QWidget*>())if(auto* B=dynamic_cast<HwpProcessBackend*>(W))Backend=B;
    QVERIFY(Backend);QCOMPARE(Window->Document()->focusProxy(),Backend);QCOMPARE(Backend->focusPolicy(),Qt::StrongFocus);
    test::DocumentTabs Tabs(&Viewer);QVERIFY(Tabs);
    Tabs.setCurrentIndex(0);Tabs.setCurrentIndex(1);QTRY_VERIFY(Backend->hasFocus());
    int Acks=0;connect(Backend,&HwpSdiBackend::EditorReply,&Viewer,[&](quint64,QJsonObject Reply){if(Reply["requestType"]=="DocumentNavigate"&&Reply["ok"].toBool())++Acks;});
    for(const auto Key:{Qt::Key_PageDown,Qt::Key_PageUp,Qt::Key_End,Qt::Key_Home,Qt::Key_Down,Qt::Key_Up})QTest::keyClick(QApplication::focusWidget(),Key);
    QTRY_COMPARE_WITH_TIMEOUT(Acks,6,10000);
    QTest::keyClick(Backend,Qt::Key_End,Qt::ControlModifier);QTest::keyClick(Backend,Qt::Key_Home,Qt::ControlModifier);QTRY_COMPARE_WITH_TIMEOUT(Acks,8,10000);
    QTest::keyClick(Backend,Qt::Key_End,Qt::KeypadModifier);QTest::keyClick(Backend,Qt::Key_Home,Qt::KeypadModifier);QTRY_COMPARE_WITH_TIMEOUT(Acks,10,10000);
    QVERIFY(!Doc(Viewer.Snapshot(),Id)["dirty"].toBool());QCOMPARE(Read(Path),Before);
    Viewer.RequestClose();QVERIFY(Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty()&&HwpProcessBackend::IsDrained();},30000));
}
void viewerUnboundedTabsAndFiles(){
    QTemporaryDir Root;DocumentWorkspaceWidget Viewer(Root.filePath("recovery"),true);QStringList Ids;
    for(int Index=0;Index<20;++Index){
        const auto Path=Root.filePath(QString::number(Index)+".txt");QVERIFY(Put(Path,"tab\n"));
        const auto Reply=Viewer.Handle({{"action","open"},{"path",Path}});QVERIFY2(!Reply.contains("error"),qPrintable(Reply["error"].toString()));Ids<<Reply["documentId"].toString();
    }
    QVERIFY(Wait([&]{return Viewer.IsIdle();},30000));QCOMPARE(Viewer.Snapshot()["documents"].toArray().size(),20);
    for(const auto& Id:Ids)QCOMPARE(Doc(Viewer.Snapshot(),Id)["lifecycle"].toString(),QString("ready"));
    const auto TextPath=Root.filePath("large.txt");QByteArray Text;Text.reserve(17*1024*1024);while(Text.size()<=16*1024*1024)Text+="line with bounded paragraph layout 0123456789\r\n";
    QVERIFY(Put(TextPath,Text));const auto TextId=Viewer.Handle({{"action","open"},{"path",TextPath}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),TextId)["lifecycle"]!="opening";},45000));QCOMPARE(Doc(Viewer.Snapshot(),TextId)["lifecycle"].toString(),QString("ready"));
    const auto Original=Read(Fixture("basic.pdf"));QVERIFY(Original.contains("startxref"));
    auto Pdf=Original;Pdf+=QByteArray(65*1024*1024,' ');Pdf+='\n';Pdf+=Original.mid(Original.lastIndexOf("startxref"));
    const auto PdfPath=Root.filePath("large.pdf");QVERIFY(Put(PdfPath,Pdf));
    const auto PdfId=Viewer.Handle({{"action","open"},{"path",PdfPath}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),PdfId)["lifecycle"]!="opening";},45000));QCOMPARE(Doc(Viewer.Snapshot(),PdfId)["lifecycle"].toString(),QString("ready"));
    QCOMPARE(Doc(Viewer.Snapshot(),PdfId)["view"].toObject()["pageCount"].toInt(),2);
    Viewer.RequestClose();QVERIFY(Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty();},30000));
}
void mixedPdfHwpTabs(){
    const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");
    if(Corpus.isEmpty())QSKIP("Pinned RHWP corpus required");
    QTemporaryDir Root;const auto Previous=qApp->property("documentViewsConfigDir");
    qApp->setProperty("documentViewsConfigDir",Root.path());
    const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",Previous);});
    QFile Inventory(QCoreApplication::applicationDirPath()+"/runtime-inventory.json");QVERIFY(Inventory.open(QIODevice::ReadOnly));
    DocumentWorkspaceWidget Viewer(Root.filePath("recovery"),true);
    Viewer.ConfigureHwp(MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),QCryptographicHash::hash(Inventory.readAll(),QCryptographicHash::Sha256).toHex()));
    Viewer.show();
    const auto Pdf=Viewer.Handle({{"action","open"},{"path",Fixture("basic.pdf")}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Pdf)["lifecycle"]=="ready";}));
    test::DocumentTabs Tabs(&Viewer);auto* Edit=Viewer.findChild<QAction*>("editHwpDocument");
    QVERIFY(Tabs);QVERIFY(Edit);QVERIFY(!Edit->isVisible());QStringList Ids;
    for(const auto& Name:{QString("c02.hwp"),QString("c05.hwpx")}){
        const auto Path=Corpus+'/'+Name;const auto Before=Read(Path);QVERIFY(!Before.isEmpty());
        const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(!Id.isEmpty());Ids<<Id;
        QVERIFY2(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]!="opening";},45000),"RHWP load timed out");
        const auto State=Doc(Viewer.Snapshot(),Id);QVERIFY2(State["lifecycle"]=="ready",QJsonDocument(State).toJson().constData());
        QCOMPARE(Tabs.count(),int(Ids.size()+1));QVERIFY(Edit->isVisible());QTRY_VERIFY(Edit->isEnabled());
        QVERIFY(Viewer.findChild<QToolBar*>("mainToolbar")->actions().contains(Edit));
        QVERIFY(!State["canSave"].toBool());QVERIFY(!State["canSaveAs"].toBool());
        auto* Window=Tabs.currentWidget()->findChild<HwpOpenWindow*>();QVERIFY(Window);QVERIFY(!Window->isWindow());
        QVERIFY(Window->Document());
        for (auto* Embedded : {static_cast<QWidget*>(Window), static_cast<QWidget*>(Window->Document())}) {
            QVERIFY(!Embedded->isWindow());
            QVERIFY(!Embedded->findChild<QWidget*>("fm.window.minimize"));
            const auto Handle = reinterpret_cast<HWND>(Embedded->winId());
            const auto Style = GetWindowLongPtrW(Handle, GWL_STYLE);
            QVERIFY(Style & WS_CHILD);
            QVERIFY(!(Style & (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)));
        }
        Viewer.resize(920, 780); QCoreApplication::processEvents();
        QCOMPARE(Window->Document()->geometry(), Window->rect());
        int Prints=0;Window->SetPrintDialogFactory([&](QPrinter&,QWidget*){++Prints;return false;});
        Viewer.findChild<QAction*>("printDocument")->trigger();QTRY_COMPARE(Prints,1);QVERIFY(!Doc(Viewer.Snapshot(),Id)["dirty"].toBool());
        Edit->trigger();const auto Request=Viewer.Snapshot()["editRequest"].toObject();QCOMPARE(Request["documentId"].toString(),Id);
        QVERIFY(!Viewer.Handle({{"action","editResult"},{"token",Request["token"]},{"accepted",true}}).contains("error"));
        QCOMPARE(Read(Path),Before);QCOMPARE(Viewer.Handle({{"action","saveAs"},{"documentId",Id},{"path",Root.filePath("forbidden.hwp")}})["error"].toString(),QString("document-edit-in-hypereditor"));
        QVERIFY(!QFile::exists(Root.filePath("forbidden.hwp")));
    }
    Viewer.Handle({{"action","activate"},{"documentId",Pdf}});QVERIFY(!Edit->isVisible());QCOMPARE(Doc(Viewer.Snapshot(),Pdf)["view"].toObject()["viewId"].toString(),QString("pdf"));
    Viewer.Handle({{"action","activate"},{"documentId",Ids.last()}});
    const auto Evidence=qEnvironmentVariable("HC_RHWP_TEST_EVIDENCE");if(!Evidence.isEmpty()){
        Viewer.raise();Viewer.activateWindow();QTest::qWait(300);
        const auto Top=Viewer.mapToGlobal(QPoint());
        QVERIFY(Viewer.screen()->grabWindow(0,Top.x(),Top.y(),Viewer.width(),Viewer.height()).save(Evidence+"/mixed-tabs-screen.png"));
    }
    Viewer.RequestClose();QVERIFY(Wait([&]{return Viewer.Snapshot()["documents"].toArray().isEmpty()&&HwpProcessBackend::IsDrained();},30000));
}
void hostedMixedHwpTabs(){
    const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");if(Corpus.isEmpty())QSKIP("Pinned RHWP corpus required");
    QtPluginViewerController Controller(nullptr,[] {return MakeNativeMaterializer(QDir::tempPath().toStdString());});
    QtPluginViewerSurface Surface(&Controller);Surface.resize(1000,760);Surface.show();Surface.Open(Options(),Content(Fixture("basic.pdf")));
    QVERIFY2(Wait([&]{return Surface.IsReady();},30000),qPrintable(Surface.Snapshot().error_?QString::fromStdString(Surface.Snapshot().error_->code_):QString("not-ready")));
    for(const auto& Name:{QString("c02.hwp"),QString("c05.hwpx")}){
        auto Sent=Surface.SendDocument({{"action","open"},{"path",Corpus+'/'+Name}});QVERIFY(Sent.HasValue());
        QVERIFY(Wait([&]{return Surface.Details().commandSequence_>=Sent.Value();},10000));
        QVERIFY2(!Surface.Details().commandError_,"Open command failed");
        const auto Ready=[&]{const auto S=Surface.Details().documentState_;const auto D=Doc(S,S["activeDocumentId"].toString());return D["lifecycle"]=="ready"||D["lifecycle"]=="failed";};
        QVERIFY(Wait(Ready,45000));const auto S=Surface.Details().documentState_;const auto D=Doc(S,S["activeDocumentId"].toString());
        QVERIFY2(D["lifecycle"]=="ready",QJsonDocument(D).toJson().constData());
    }
    QCOMPARE(Surface.Details().documentState_["documents"].toArray().size(),3);
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();},30000));
}
void viewerTabEmbedding_data(){
    QTest::addColumn<QStringList>("Kinds");
    for (const auto* Kind : {"hwp", "hwpx", "epub", "image", "animated", "pdf", "text", "markdown"})
        QTest::newRow(Kind) << QStringList{QString::fromLatin1(Kind)};
    if (!qEnvironmentVariable("HC_VIEWER_EXTRA_HWP").isEmpty()) QTest::newRow("user-hwp") << QStringList{"user-hwp"};
    if (!qEnvironmentVariable("HC_VIEWER_EXTRA_HWPX").isEmpty()) {
        QTest::newRow("user-hwpx") << QStringList{"user-hwpx"};
        QTest::newRow("mixed-user-hwpx") << QStringList{"user-hwpx", "epub", "image", "pdf", "text", "markdown"};
    }
    QTest::newRow("mixed-hwp-first") << QStringList{"hwp", "epub", "image", "pdf", "hwpx", "text", "animated", "markdown"};
    QTest::newRow("mixed-epub-first") << QStringList{"epub", "image", "hwpx", "pdf", "text", "hwp", "markdown", "animated"};
}
void viewerTabEmbedding(){
    QFETCH(QStringList, Kinds);
    const auto Corpus = qEnvironmentVariable("HC_RHWP_TEST_CORPUS");
    const auto Epub = qEnvironmentVariable("HC_EPUB_READER_EPUB");
    if (Kinds != QStringList{"markdown"} && (Corpus.isEmpty() || Epub.isEmpty())) QSKIP("HWP and EPUB fixtures required");
    QTemporaryDir Root;
    const auto Markdown = Root.filePath("sample.md"); QVERIFY(Put(Markdown, "# Viewer tab\n\nMixed documents.\n"));
    const QMap<QString, QString> Paths{{"hwp", Corpus + "/c02.hwp"}, {"hwpx", Corpus + "/c05.hwpx"},
        {"epub", Epub}, {"image", Fixture("photo.jpg")}, {"animated", Fixture("animated-colors.webp")},
        {"pdf", Fixture("basic.pdf")}, {"text", Fixture("sample.cpp")}, {"markdown", Markdown},
        {"user-hwp", qEnvironmentVariable("HC_VIEWER_EXTRA_HWP")}, {"user-hwpx", qEnvironmentVariable("HC_VIEWER_EXTRA_HWPX")}};
    QMap<QString, QByteArray> Originals;
    for (const auto& Kind : Kinds) { Originals[Kind] = Read(Paths[Kind]); QVERIFY(!Originals[Kind].isEmpty()); }
    QtPluginViewerController Controller(nullptr, [] { return MakeNativeMaterializer(QDir::tempPath().toStdString()); });
    QtPluginViewerSurface Surface(&Controller); Surface.resize(1000, 760); Surface.show();
    const auto Send = [&](QJsonObject Request) {
        const auto Sent = Surface.SendDocument(std::move(Request));
        return Sent.HasValue() && Wait([&] { return Surface.Details().commandSequence_ >= Sent.Value(); }, 10000)
            && !Surface.Details().commandError_;
    };
    HWND Viewer = nullptr;
    QStringList Ids;
    for (qsizetype Index = 0; Index < Kinds.size(); ++Index) {
        const auto Path = Paths[Kinds[Index]];
        if (Index == 0) {
            Surface.Open(Options(), Content(Path));
            QVERIFY2(Wait([&] { return Surface.IsReady(); }, 45000), "F3 viewer did not become ready");
            QVERIFY(Send({{"action", "present"}}));
            QVERIFY(Wait([&] {
                struct Search { DWORD pid_; HWND window_ = nullptr; } Found{Surface.Details().host_.processId_};
                EnumWindows([](HWND Candidate, LPARAM Data) -> BOOL {
                    auto* Found = reinterpret_cast<Search*>(Data); DWORD Pid = 0; GetWindowThreadProcessId(Candidate, &Pid);
                    wchar_t Title[256]{}; GetWindowTextW(Candidate, Title, 256);
                    if (Pid == Found->pid_ && IsWindowVisible(Candidate) && QString::fromWCharArray(Title).startsWith("HyperViewer")) {
                        Found->window_ = Candidate; return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&Found));
                Viewer = Found.window_; return Viewer != nullptr;
            }));
        } else QVERIFY(Send({{"action", "open"}, {"path", Path}}));
        QVERIFY(Wait([&] {
            const auto State = Surface.Details().documentState_;
            return State["documents"].toArray().size() == Index + 1
                && !Ids.contains(State["activeDocumentId"].toString())
                && Doc(State, State["activeDocumentId"].toString())["lifecycle"] == "ready";
        }, 45000));
        const auto State = Surface.Details().documentState_; Ids << State["activeDocumentId"].toString();
        QCOMPARE(State["documents"].toArray().size(), Index + 1);
        if (Kinds[Index] == "markdown") {
            const auto Preview = [&] { return Doc(Surface.Details().documentState_, Ids.last())["view"].toObject()["markdown"].toObject(); };
            QTRY_VERIFY2_WITH_TIMEOUT(hc::tests::MarkdownRendered(Preview()), qPrintable(QJsonDocument(Preview()).toJson(QJsonDocument::Compact)), 15000);
        }
    }
    for (const auto& Size : {QSize(900, 650), QSize(1180, 850)}) {
        // FullViewer presents a separate host window; the Qt surface is only its controller.
        const auto Scale = Surface.devicePixelRatioF();
        QVERIFY(SetWindowPos(Viewer, nullptr, 60, 60, qRound(Size.width() * Scale), qRound(Size.height() * Scale), SWP_NOZORDER | SWP_NOACTIVATE));
        QCoreApplication::processEvents();
        for (const auto& Id : Ids) {
            QVERIFY(Send({{"action", "activate"}, {"documentId", Id}}));
            QTRY_COMPARE_WITH_TIMEOUT(Surface.Details().documentState_["activeDocumentId"].toString(), Id, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(Doc(Surface.Details().documentState_, Id)["lifecycle"].toString(), QString("ready"), 10000);
            bool FramedHwp = false;
            EnumChildWindows(Viewer, [](HWND Child, LPARAM Data) -> BOOL {
                wchar_t Class[256]{}; GetClassNameW(Child, Class, 256);
                const auto Name = QString::fromWCharArray(Class);
                if (Name.contains("HwpOpenWindow") || Name.contains("HwpSdiWindow")) {
                    const auto Style = GetWindowLongPtrW(Child, GWL_STYLE);
                    if (!(Style & WS_CHILD) || (Style & (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU)))
                        *reinterpret_cast<bool*>(Data) = true;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&FramedHwp));
            QVERIFY(!FramedHwp);
            const auto Evidence = qEnvironmentVariable("HC_RHWP_TEST_EVIDENCE");
            if (!Evidence.isEmpty() && Size.width() == 1180) {
                // Avoid repeated title-bar clicks becoming a double-click/maximize gesture.
                if (GetAncestor(GetForegroundWindow(), GA_ROOT) != Viewer) QVERIFY(Foreground(Viewer));
                QTest::qWait(200);
                GUITHREADINFO Thread{sizeof(GUITHREADINFO)};
                QVERIFY(GetGUIThreadInfo(GetWindowThreadProcessId(Viewer, nullptr), &Thread));
                QVERIFY(Thread.hwndFocus && GetAncestor(Thread.hwndFocus, GA_ROOT) == Viewer);
                const auto Name = QString::fromLatin1(QTest::currentDataTag()) + "-" + Kinds[Ids.indexOf(Id)] + ".png";
                // Capture the composed desktop: a parent HWND DC omits GPU/cross-process child surfaces.
                RECT Bounds{}; QVERIFY(GetWindowRect(Viewer, &Bounds));
                const auto Dpr = Surface.screen()->devicePixelRatio();
                QVERIFY(Surface.screen()->grabWindow(0, qRound(Bounds.left / Dpr), qRound(Bounds.top / Dpr),
                    qRound((Bounds.right - Bounds.left) / Dpr), qRound((Bounds.bottom - Bounds.top) / Dpr)).save(Evidence + '/' + Name));
            }
        }
    }
    Surface.Close(); QVERIFY(Wait([&] { return Controller.IsIdle(); }, 30000));
    for (const auto& Kind : Kinds) QCOMPARE(Read(Paths[Kind]), Originals[Kind]);
}
void hwpResizeLatency_data(){
    QTest::addColumn<QString>("Name"); QTest::addColumn<bool>("Editable");
    for (const auto& Name : {QString("hwp"), QString("hwpx")})
        for (bool Edit : {false, true}) QTest::newRow(qPrintable(Name + (Edit ? "-f4" : "-f3"))) << Name << Edit;
}
void hwpResizeLatency(){
    if (!qEnvironmentVariableIsSet("HC_HWP_RESIZE_BENCHMARK")) QSKIP("Explicit resize measurement required");
    QFETCH(QString, Name); QFETCH(bool, Editable);
    const auto Path = qEnvironmentVariable(Name == "hwp" ? "HC_VIEWER_EXTRA_HWP" : "HC_VIEWER_EXTRA_HWPX");
    QVERIFY(QFile::exists(Path)); const auto Original = Read(Path);
    QTemporaryDir Root;
    QtPluginViewerController Controller(nullptr, [] { return MakeNativeMaterializer(QDir::tempPath().toStdString()); });
    QtPluginViewerSurface Surface(&Controller); QProcess Editor; HWND Viewer = nullptr;
    DWORD Pid = 0;
    const auto Close = qScopeGuard([&] {
        if (Editable) { if (Viewer && IsWindow(Viewer)) PostMessageW(Viewer, WM_CLOSE, 0, 0); Editor.waitForFinished(30000); }
        else { Surface.Close(); Wait([&] { return Controller.IsIdle(); }, 30000); }
    });
    if (Editable) {
        Editor.start(QCoreApplication::applicationDirPath() + "/HyperEditor.exe", {"--rhwp-edit", "--config-dir", Root.path(), "--", Path});
        QVERIFY(Editor.waitForStarted(5000)); Pid = DWORD(Editor.processId());
    } else {
        Surface.show(); Surface.Open(Options(), Content(Path));
        QVERIFY(Wait([&] { return Surface.IsReady(); }, 45000));
        const auto Presented = Surface.SendDocument({{"action", "present"}}); QVERIFY(Presented.HasValue());
        QVERIFY(Wait([&] { return Surface.Details().commandSequence_ >= Presented.Value(); }));
        Pid = Surface.Details().host_.processId_;
    }
    QVERIFY(Wait([&] {
        struct Search { DWORD pid_; bool editable_; HWND window_ = nullptr; } Found{Pid, Editable};
        EnumWindows([](HWND Window, LPARAM Data) -> BOOL {
            auto* Found = reinterpret_cast<Search*>(Data); DWORD Pid = 0; GetWindowThreadProcessId(Window, &Pid);
            wchar_t Title[1024]{}; GetWindowTextW(Window, Title, 1024); const auto Text = QString::fromWCharArray(Title);
            if (Pid == Found->pid_ && IsWindowVisible(Window)
                && (Found->editable_ ? Text.contains(QString::fromUtf8("한글 문서 편집")) : Text.startsWith("HyperViewer"))) {
                Found->window_ = Window; return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&Found)); Viewer = Found.window_; return Viewer != nullptr;
    }, 45000));
    if (!Editable) QVERIFY(Wait([&] {
        const auto State = Surface.Details().documentState_;
        return Doc(State, State["activeDocumentId"].toString())["lifecycle"] == "ready";
    }, 45000));
    struct Windows { HWND proxy_ = nullptr, cold_ = nullptr; } Windows;
    QVERIFY(Wait([&] {
        EnumChildWindows(Viewer, [](HWND Window, LPARAM Data) -> BOOL {
            auto* Found = reinterpret_cast<struct Windows*>(Data);
            if (GetPropW(Window, L"HyperCommander.RhwpProxyOwner")) Found->proxy_ = Window;
            wchar_t Class[256]{}; GetClassNameW(Window, Class, 256);
            if (QString::fromWCharArray(Class) == "HyperCommander.RhwpColdSurface") Found->cold_ = Window;
            return TRUE;
        }, reinterpret_cast<LPARAM>(&Windows)); return Windows.proxy_ && Windows.cold_;
    }));
    const auto Parent = GetParent(Windows.proxy_); const auto Renderer = GetWindow(Windows.cold_, GW_CHILD); QVERIFY(Renderer);
    QJsonArray Samples;
    for (int Index = 0; Index < 10; ++Index) {
        RECT Before{}; QVERIFY(GetClientRect(Parent, &Before));
        const auto Scale = Surface.devicePixelRatioF();
        const auto Width = qRound((Index % 2 ? 1120 : 920) * Scale);
        const auto Height = qRound((Index % 2 ? 850 : 700) * Scale);
        QElapsedTimer Timer; Timer.start();
        QVERIFY(SetWindowPos(Viewer, nullptr, 60, 60, Width, Height, SWP_NOZORDER | SWP_NOACTIVATE));
        const auto CallMs = Timer.nsecsElapsed() / 1000000.0;
        RECT Expected{}, Proxy{}, Cold{}, Final{};
        QVERIFY(Wait([&] {
            if (!GetClientRect(Parent, &Expected) || (Expected.right == Before.right && Expected.bottom == Before.bottom)) return false;
            if (!GetClientRect(Windows.proxy_, &Proxy) || !GetClientRect(Windows.cold_, &Cold) || !GetClientRect(Renderer, &Final)) return false;
            const auto Same = [&](const RECT& Actual) { return qAbs(Actual.right - Expected.right) <= 1 && qAbs(Actual.bottom - Expected.bottom) <= 1; };
            return Same(Proxy) && Same(Cold) && Same(Final);
        }, 3000));
        Samples.append(QJsonObject{{"callMs", CallMs}, {"settleMs", Timer.nsecsElapsed() / 1000000.0}});
        QTest::qWait(35);
    }
    const auto Evidence = qEnvironmentVariable("HC_HWP_RESIZE_EVIDENCE"); QVERIFY(!Evidence.isEmpty());
    const auto Record = QJsonDocument(QJsonObject{{"case", QString::fromLatin1(QTest::currentDataTag())}, {"dpr", Surface.devicePixelRatioF()}, {"samples", Samples}}).toJson();
    QVERIFY(Put(Evidence + '/' + QString::fromLatin1(QTest::currentDataTag()) + ".json", Record));
    QCOMPARE(Read(Path), Original);
}
void hostedHwpEditLaunch(){
    const auto Corpus=qEnvironmentVariable("HC_RHWP_TEST_CORPUS");if(Corpus.isEmpty())QSKIP("Pinned RHWP corpus required");
    QTemporaryDir Root;const auto Name="edit-"+QUuid::createUuid().toString(QUuid::Id128)+".hwp";const auto Path=Root.filePath(Name);
    QVERIFY(QFile::copy(Corpus+"/c02.hwp",Path));const auto Before=Read(Path);
    QtPluginViewerController Controller(nullptr,[]{return MakeNativeMaterializer(QDir::tempPath().toStdString());});
    QtPluginViewerSurface Surface(&Controller);Surface.resize(1000,760);Surface.show();Surface.Open(Options(),Content(Path));
    QVERIFY2(Wait([&]{return Surface.IsReady();},45000),qPrintable(Surface.Snapshot().error_?QString::fromStdString(Surface.Snapshot().error_->code_):QString("not-ready")));
    const auto Id=Surface.Details().documentState_["activeDocumentId"].toString();
    QVERIFY(Surface.SendDocument({{"action","editHwp"},{"documentId",Id}}).HasValue());
    struct EditorSearch {QString name_;HWND window_=nullptr;DWORD pid_=0;} Editor{Name};
    const auto Find=[&]{EnumWindows([](HWND Window,LPARAM Data)->BOOL{
        auto* Search=reinterpret_cast<EditorSearch*>(Data);wchar_t Title[1024]{};GetWindowTextW(Window,Title,1024);
        const auto Text=QString::fromWCharArray(Title);
        if(Text.startsWith(Search->name_)&&Text.contains(QString::fromUtf8("한글 문서 편집"))){Search->window_=Window;GetWindowThreadProcessId(Window,&Search->pid_);return FALSE;}return TRUE;
    },reinterpret_cast<LPARAM>(&Editor));return Editor.window_!=nullptr;};
    const auto Cleanup=qScopeGuard([&]{if(Editor.window_&&IsWindow(Editor.window_))PostMessageW(Editor.window_,WM_CLOSE,0,0);});
    QVERIFY(Wait(Find,45000));HANDLE Process=OpenProcess(SYNCHRONIZE,FALSE,Editor.pid_);QVERIFY(Process);
    const auto Release=qScopeGuard([&]{CloseHandle(Process);});
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();},30000));
    QCOMPARE(WaitForSingleObject(Process,0),DWORD(WAIT_TIMEOUT));QVERIFY(IsWindow(Editor.window_));
    PostMessageW(Editor.window_,WM_CLOSE,0,0);QVERIFY(Wait([&]{return WaitForSingleObject(Process,0)==WAIT_OBJECT_0;},30000));
    QCOMPARE(Read(Path),Before);
}
void viewerEscapeSettingAndUnsavedChanges(){
    QTemporaryDir Root; const auto Previous=qApp->property("documentViewsConfigDir");
    qApp->setProperty("documentViewsConfigDir",Root.path());
    const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",Previous);});
    DocumentSettingsDialog Settings(hc::settings::UnifiedConfig::FileName(Root.path()),{});
    auto* Option=Settings.findChild<QCheckBox*>("documentViews/common/closeViewerOnEscape");
    QVERIFY(Option); QVERIFY(Option->isChecked());
    Option->setChecked(false); QVERIFY(Settings.Apply());
    DocumentWorkspaceWidget Viewer(Root.filePath("viewer"),true);
    QVERIFY(!Viewer.Snapshot()["closeViewerOnEscape"].toBool());
    QVERIFY(!Viewer.Handle({{"action","escape"}})["accepted"].toBool());
    QVERIFY(!Viewer.Snapshot()["closeRequested"].toBool());
    Option->setChecked(true); QVERIFY(Settings.Apply());
    const auto Path=Root.filePath("dirty.txt"); QVERIFY(Put(Path,"original"));
    const auto Id=Viewer.Handle({{"action","open"},{"path",Path}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Viewer.Snapshot(),Id)["lifecycle"]=="ready";}));
    Viewer.Handle({{"action","replaceText"},{"documentId",Id},{"text","changed"}});
    Viewer.SetClosePrompt([](const QString&){return int(QMessageBox::Cancel);});
    Viewer.Handle({{"action","escape"}});
    QVERIFY(!Viewer.Snapshot()["closeRequested"].toBool());
    QVERIFY(Doc(Viewer.Snapshot(),Id)["dirty"].toBool());
    Viewer.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
    Viewer.show(); Viewer.activateWindow(); Viewer.setFocus();
    QVERIFY(QTest::qWaitForWindowActive(&Viewer));
    QTest::keyClick(&Viewer,Qt::Key_Escape);
    QTRY_VERIFY(Viewer.Snapshot()["closeRequested"].toBool());
    QCOMPARE(Read(Path),QByteArray("original"));
    Viewer.hide();
    DocumentWorkspaceWidget Editor(Root.filePath("editor"),false);
    Editor.show(); Editor.activateWindow(); Editor.setFocus();
    QVERIFY(QTest::qWaitForWindowActive(&Editor));
    QTest::keyClick(&Editor,Qt::Key_Escape);
    QVERIFY(Editor.isVisible()); QVERIFY(!Editor.Snapshot()["closeRequested"].toBool());
    QVERIFY(!Editor.Handle({{"action","escape"}})["accepted"].toBool());
}
void textSearchEscapeTakesPriority_data(){
    QTest::addColumn<bool>("Hosted");
    QTest::addColumn<bool>("CloseOnEscape");
    QTest::addColumn<bool>("ReplaceMode");
    QTest::addColumn<int>("FocusTarget");
    for (const bool Hosted : {false, true})
        for (const bool CloseOnEscape : {false, true})
            for (const bool ReplaceMode : {false, true})
                for (int FocusTarget = 0; FocusTarget < 3; ++FocusTarget) {
                    const auto Name = QString("%1-close%2-replace%3-focus%4")
                        .arg(Hosted ? "viewer" : "editor").arg(CloseOnEscape).arg(ReplaceMode).arg(FocusTarget);
                    QTest::newRow(qPrintable(Name)) << Hosted << CloseOnEscape << ReplaceMode << FocusTarget;
                }
}
void textSearchEscapeTakesPriority(){
    QFETCH(bool, Hosted); QFETCH(bool, CloseOnEscape); QFETCH(bool, ReplaceMode); QFETCH(int, FocusTarget);
    QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
    qApp->setProperty("documentViewsConfigDir", Root.path());
    const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
    DocumentSettingsDialog Settings(hc::settings::UnifiedConfig::FileName(Root.path()), {});
    auto* Option = Settings.findChild<QCheckBox*>("documentViews/common/closeViewerOnEscape");
    QVERIFY(Option); Option->setChecked(CloseOnEscape); QVERIFY(Settings.Apply());
    const auto Path = Root.filePath("search.txt"); const QByteArray Content("search text\nsearch again\n");
    QVERIFY(Put(Path, Content));
    DocumentWorkspaceWidget Window(Root.filePath("recovery"), Hosted);
    Window.show(); Window.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&Window));
    const auto Id = Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
    QVERIFY(!Id.isEmpty()); QTRY_COMPARE(Doc(Window.Snapshot(), Id)["lifecycle"].toString(), QString("ready"));
    auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
    auto* Input = Text->Backend()->widget(); QVERIFY(Input); Input->setFocus();
    QTest::keyClick(Input, ReplaceMode ? Qt::Key_H : Qt::Key_F, Qt::ControlModifier);
    auto* Search = Text->findChild<FindReplaceWidget*>(); QVERIFY(Search);
    QVERIFY(Search->isVisible()); QCOMPARE(Search->isReplaceMode(), ReplaceMode);
    QWidget* Target = QApplication::focusWidget(); QVERIFY(qobject_cast<QLineEdit*>(Target));
    if (FocusTarget == 1) Target = Input;
    if (FocusTarget == 2) Target = Search->findChild<QToolButton*>();
    QVERIFY(Target); Target->setFocus(); QTRY_VERIFY(Target->hasFocus());
    QTest::keyClick(Target, Qt::Key_Escape);
    QVERIFY(!Search->isVisible()); QVERIFY(Window.isVisible());
    QVERIFY(!Window.Snapshot()["closeRequested"].toBool());
    QCOMPARE(Window.Snapshot()["documents"].toArray().size(), 1);
    QVERIFY(!Doc(Window.Snapshot(), Id)["dirty"].toBool());
    QCOMPARE(Text->Content().toUtf8(), Content); QTRY_VERIFY(Input->hasFocus());
    QTest::keyClick(Input, Qt::Key_Escape);
    QTRY_COMPARE(Window.Snapshot()["closeRequested"].toBool(), Hosted && CloseOnEscape);
    QCOMPARE(Read(Path), Content);
}
void largeImageEscapesFromImageViewport(){
    QTemporaryDir Root;
    auto Path = QStringLiteral("D:/Pictures/20260223_154916.jpg");
    if (!QFileInfo::exists(Path)) {
        Path = Root.filePath("large.jpg");
        QImage Image(4100, 4100, QImage::Format_RGB32); QVERIFY(!Image.isNull());
        Image.fill(Qt::blue); QVERIFY(Image.save(Path, "JPEG"));
    }
    {
        const auto Input = ReadDocumentFile(Path);
        QVERIFY2(Input.HasValue(), Input.HasValue() ? "" : Input.Failure().code_.c_str());
        QCOMPARE(Input.Value().viewId_, QString("image"));
        QVERIFY(qint64(Input.Value().image_.width()) * Input.Value().image_.height() > 16 * 1024 * 1024);
    }
    DocumentWorkspaceWidget Viewer(Root.filePath("viewer"), true);
    Viewer.show(); Viewer.activateWindow();
    const auto Id = Viewer.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
    QVERIFY(!Id.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(Doc(Viewer.Snapshot(), Id)["lifecycle"] == "ready", 30000);
    auto* Scroll = Viewer.findChild<QScrollArea*>("canvasScrollArea"); QVERIFY(Scroll);
    Scroll->viewport()->setFocus();
    QTest::keyClick(Scroll->viewport(), Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(Viewer.Snapshot()["closeRequested"].toBool(), 30000);
}
void hostedPreferencesWindowLifecycle(){
    QTemporaryDir Root; QVERIFY(Put(Root.filePath("settings-test.txt"), "test"));
    Native Dll; QVERIFY(Dll.viewer_);
    QVERIFY(Wait([&]{return Dll.Call({{"action","state"}}).contains("documents");}));
    QVERIFY(!Dll.Call({{"action","open"},{"path",Root.filePath("settings-test.txt")}}).contains("error"));
    QVERIFY(Wait([&]{return Dll.Call({{"action","state"}})["idle"].toBool();}));
    const auto Pid=GetCurrentProcessId();
    struct Search { DWORD pid_; HWND dialog_=nullptr; };
    auto Find=[&]{Search State{Pid};EnumWindows([](HWND Window,LPARAM Param)->BOOL{
        auto* State=reinterpret_cast<Search*>(Param);DWORD Owner=0;GetWindowThreadProcessId(Window,&Owner);
        wchar_t Title[64]{};GetWindowTextW(Window,Title,64);
        if(Owner==State->pid_&&QString::fromWCharArray(Title)==QString::fromUtf8("설정")&&IsWindowVisible(Window)){State->dialog_=Window;return FALSE;}return TRUE;
    },reinterpret_cast<LPARAM>(&State));return State.dialog_;};
    for(int Pass=0;Pass<2;++Pass){
        QVERIFY(Dll.Call({{"action","preferences"}})["accepted"].toBool());
        HWND Dialog=nullptr;QVERIFY(Wait([&]{Dialog=Find();return Dialog!=nullptr;}));
        RECT Bounds{};QVERIFY(GetWindowRect(Dialog,&Bounds));QVERIFY(Bounds.right>Bounds.left&&Bounds.bottom>Bounds.top);
        QVERIFY(MonitorFromRect(&Bounds,MONITOR_DEFAULTTONULL));QVERIFY(IsWindowEnabled(Dialog));QVERIFY(IsWindowEnabled(Dll.viewer_));
        QVERIFY(Dll.Call({{"action","preferences"}})["accepted"].toBool());QCOMPARE(Find(),Dialog);
        const auto Foreground=GetForegroundWindow();
        QVERIFY(!Dll.Call({{"action","focus"}})["accepted"].toBool());
        QCOMPARE(GetForegroundWindow(),Foreground);
        QVERIFY(PostMessageW(Dialog,WM_CLOSE,0,0));QVERIFY(Wait([&]{return !IsWindow(Dialog);}));
        QVERIFY(Dll.Call({{"action","state"}})["idle"].toBool());
    }
}
void viewerSessionProtocolFallback()
{
    for (int Version = 0; Version < 3; ++Version) {
        int Commands = 0;
        bool Finish = false;
        const auto Workspace = QUuid::createUuid().toString(QUuid::Id128);
        DocumentViewerClient Client([&](QJsonObject Request, OperationContext) -> Result<QJsonObject> {
            const bool Hello = Request["messageType"] == "Hello";
            QJsonObject Body;
            if (Hello) {
                QJsonArray Features{"saveStream"};
                if (Version) Features.append("viewerSessions");
                if (Version == 2) Features.append("networkSessions");
                Body["capabilities"] = Features;
            } else {
                if (Request["payload"].toObject()["action"] == "park") ++Commands;
                Body[Finish ? "parked" : "pending"] = true;
            }
            return QJsonObject{{"protocolVersion", int(HostVersion)}, {"workspaceId", Workspace}, {"requestId", Request["requestId"]},
                {"messageType", Hello ? "Ready" : "ExecuteResult"}, {"payload", Body},
                {"payloadLength", QJsonDocument(Body).toJson(QJsonDocument::Compact).size()}};
        });
        QVERIFY(Client.Hello({}).HasValue());
        QCOMPARE(Client.ViewerSessions(), Version > 0);
        QCOMPARE(Client.NetworkSessions(), Version == 2);
        if (Version == 1) continue;
        QElapsedTimer Time; Time.start();
        auto Reply = Client.Execute({{"action", "park"}, {"sessionId", Workspace}});
        QVERIFY(!Reply.HasValue());
        if (!Version) {
            QCOMPARE(Commands, 0);
            QCOMPARE(Reply.Failure().code_, std::string("document-session-unsupported"));
        } else {
            QCOMPARE(Reply.Failure().code_, std::string("document-session-timeout"));
            QVERIFY(Time.elapsed() >= 4900 && Time.elapsed() < 8000);
            Finish = true;
            auto Late = Client.Execute({{"action", "sessionResult"}});
            QVERIFY(Late.HasValue() && Late.Value()["parked"].toBool());
            QCOMPARE(Commands, 1);
        }
    }
}

void providerCopySaveDialog_data()
{
    QTest::addColumn<bool>("Reused");
    QTest::newRow("first") << false; QTest::newRow("next") << true;
}
// 커밋 폴더 · 압축 파일처럼 원본에 쓸 수 없는 문서: 실제 뷰어 프로세스의 저장 창이 마지막 저장 폴더와 원래 이름으로 열린다.
void providerCopySaveDialog()
{
    QFETCH(bool, Reused);
    QTemporaryDir Root; const auto Saved = Root.filePath("saved"); QVERIFY(QDir().mkpath(Saved));
    const auto Restore = qScopeGuard([] { AppSettings Values; Values.remove("common/lastSaveFolder"); });
    { AppSettings Values; Values.setValue("common/lastSaveFolder", Saved); }
    const auto Path = Root.filePath("blob.txt"), First = Root.filePath("first.txt"); QVERIFY(Put(Path, "commit") && Put(First, "first"));
    auto Input = Content(Path); QVERIFY(Input);
    Input->entry_.locator_ = {LocatorKind::Plugin, "git://0123456789abcdef/commit/0123456789abcdef0123456789abcdef01234567/blob"};
    Input->entry_.name_ = QStringLiteral("보고서: 1?.txt").toStdString();
    QWidget Main; Main.resize(900, 600); Main.show();
    QtPluginViewerController Controller(&Main, [&] { return MakeNativeMaterializer(Root.path().toStdString()); });
    QtPluginViewerSurface Surface(&Controller, &Main); Surface.resize(Main.size()); Surface.show();
    const auto Finish = qScopeGuard([&] { Surface.Close(); Controller.CloseAll(); Wait([&] { return Controller.IsIdle(); }); });
    const auto Active = [&] { const auto State = Surface.Details().documentState_; return Doc(State, State["activeDocumentId"].toString()); };
    const auto Settled = [&](const QString& Name) {
        return Wait([&] { return Surface.Snapshot().error_ || (Surface.IsReady() && Active()["displayName"].toString() == Name && Active()["lifecycle"] == "ready"); }, 30000) && !Surface.Snapshot().error_;
    };
    const auto Name = QString::fromStdString(Input->entry_.name_);
    Surface.Open(Options(), Reused ? Content(First) : Input);
    if (Reused) { QVERIFY(Settled("first.txt")); QVERIFY(Surface.OpenPrepared({{Input, {}}})); }
    QVERIFY2(Settled(Name), QJsonDocument(Surface.Details().documentState_).toJson().constData());
    const auto Id = Active()["documentId"].toString();
    const auto Send = [&](QJsonObject Request) {
        Request["documentId"] = Id; const auto Queued = Surface.SendDocument(Request);
        return Queued.HasValue() && Wait([&] { return Surface.Details().commandSequence_ >= Queued.Value(); }) && !Surface.Details().commandError_;
    };
    QVERIFY(Send({{"action", "replaceText"}, {"text", "edited"}}));
    QVERIFY(Send({{"action", "chooseSaveAs"}}));
    struct Search { DWORD pid_; HWND dialog_ = nullptr; QStringList edits_; } Found{DWORD(Surface.Details().host_.processId_)};
    const auto Expected = QStringLiteral("보고서_ 1_.txt");
    const bool Shown = Wait([&] {
        Found.dialog_ = nullptr; Found.edits_.clear();
        EnumWindows([](HWND Window, LPARAM Param) -> BOOL {
            auto& Value = *reinterpret_cast<Search*>(Param); DWORD Owner = 0; GetWindowThreadProcessId(Window, &Owner);
            wchar_t Class[32]{}; GetClassNameW(Window, Class, 32);
            if (Owner != Value.pid_ || !IsWindowVisible(Window) || wcscmp(Class, L"#32770")) return TRUE;
            Value.dialog_ = Window; return FALSE;
        }, reinterpret_cast<LPARAM>(&Found));
        if (Found.dialog_) EnumChildWindows(Found.dialog_, [](HWND Window, LPARAM Param) -> BOOL {
            wchar_t Class[32]{}, Text[512]{}; GetClassNameW(Window, Class, 32); DWORD_PTR Size = 0;
            if (!wcscmp(Class, L"Edit") && SendMessageTimeoutW(Window, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(Text), SMTO_ABORTIFHUNG, 1000, &Size))
                reinterpret_cast<Search*>(Param)->edits_ << QString::fromWCharArray(Text);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&Found));
        return Found.edits_.contains(Expected);
    });
    qInfo() << "Save dialog" << bool(Found.dialog_) << Found.edits_;
    if (Found.dialog_) { QTest::qWait(500); PostMessageW(Found.dialog_, WM_COMMAND, Shown ? IDOK : IDCANCEL, 0); }
    QVERIFY(Shown);
    QVERIFY(Wait([&] { return Read(QDir(Saved).filePath(Expected)).endsWith("edited"); }));
    QVERIFY(Wait([&] { return !Active()["dirty"].toBool() && Active()["displayName"].toString() == Expected; }));
    QCOMPARE(Read(Path), QByteArray("commit"));
}
void providerCopyEditorName_data()
{
    QTest::addColumn<QStringList>("Options"); QTest::addColumn<QString>("Suffix");
    QTest::newRow("text") << QStringList{"--document-copy"} << QString("txt");
    QTest::newRow("epub") << QStringList{"--epub-edit", "--document-copy"} << QString("epub");
    QTest::newRow("hwpx") << QStringList{"--rhwp-edit-copy"} << QString("hwpx");
}
// 편집기에 넘긴 사본: 창이 임시 폴더의 파일 이름이 아니라 원래 이름을 보인다. '--'로 시작하는 이름은 옵션으로 읽지 않는다.
void providerCopyEditorName()
{
    QFETCH(QStringList, Options); QFETCH(QString, Suffix);
    const auto Program = QCoreApplication::applicationDirPath() + "/HyperEditor.exe";
    if (!QFileInfo::exists(Program)) QSKIP("HyperEditor.exe is required");
    QTemporaryDir Root; const auto Path = Root.filePath("content." + Suffix);
    QByteArray Bytes = "copy";
    if (Suffix == "epub") {
        epub::NewBook Book; Book.title_ = "Copy"; Book.language_ = "ko"; Book.chapterTitle_ = "1";
        Bytes = epub::CreateBook(Book).bytes_;
    }
    QVERIFY(Put(Path, Bytes));
    const auto Name = QStringLiteral("--config-dir=보고서.") + Suffix;
    QProcess Editor;
    Editor.start(Program, QStringList{"--config-dir", Root.filePath("config")} + Options + QStringList{"--document-name=" + Name, "--", Path});
    QVERIFY(Editor.waitForStarted(10000));
    const auto Stop = qScopeGuard([&] { Editor.kill(); Editor.waitForFinished(5000); });
    struct Search { DWORD pid_; QStringList titles_; } Found{DWORD(Editor.processId())};
    const bool Shown = Wait([&] {
        Found.titles_.clear();
        EnumWindows([](HWND Window, LPARAM Param) -> BOOL {
            auto& Value = *reinterpret_cast<Search*>(Param); DWORD Owner = 0; GetWindowThreadProcessId(Window, &Owner);
            wchar_t Title[512]{};
            if (Owner == Value.pid_ && IsWindowVisible(Window) && GetWindowTextW(Window, Title, 512)) Value.titles_ << QString::fromWCharArray(Title);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&Found));
        return Found.titles_.join('\n').contains(Name) || Editor.state() != QProcess::Running;
    }, 30000);
    qInfo() << "Editor titles" << Found.titles_ << Editor.state();
    QVERIFY(Shown && Editor.state() == QProcess::Running);
    QVERIFY(!Found.titles_.join('\n').contains("content." + Suffix));
}
void viewerNetworkSession()
{
    const auto Share = QDir::fromNativeSeparators(qEnvironmentVariable("HC_TEST_VIEWER_SHARE"));
    if (Share.isEmpty()) QSKIP("set HC_TEST_VIEWER_SHARE to a temporary directory on //localhost/C$");
    QVERIFY(Share.startsWith("//localhost/C$/", Qt::CaseInsensitive));
    QTemporaryDir Root(Share + "/hc-viewer-XXXXXX"), Local;
    QVERIFY2(Root.isValid(), qPrintable(Root.errorString()));
    QVERIFY(Local.isValid());
    const auto Path = Root.filePath("session.txt"), Moved = Root.filePath("offline.txt");
    const QByteArray Original = "initial\r\n";
    QVERIFY(Put(Path, Original));
    const auto Provider = MakeNativeReadProvider(LocatorKind::Smb);
    const auto Resolve = [&]() -> std::shared_ptr<IContentSource> {
        auto File = Provider->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(Path).toStdString()}, {}).get();
        if (!File.HasValue()) { qWarning() << File.Failure().code_.c_str(); return {}; }
        return std::make_shared<ProviderContentSource>(Provider, File.Value());
    };
    auto Source = Resolve();
    QVERIFY(Source);
    const auto Parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    QVERIFY(Parent);
    const auto Release = qScopeGuard([&] { DestroyWindow(Parent); });
    const auto Anchor = QString::number(quintptr(Parent), 16);
    PluginViewerService Service([&] { return MakeNativeMaterializer(Local.path().toStdString()); });
    const auto Drain = qScopeGuard([&] { Service.CancelAll(); Wait([&] { return Service.IsIdle(); }); });
    DocumentRecoveryStore Store(qApp->property("documentViewsConfigDir").toString() + "/recovery");
    QString Session;
    for (int Pass = 0; Pass < 5; ++Pass) {
        const bool Detached = Pass == 1 || Pass == 2;
        auto Settings = Options();
        if (Pass == 1 || Pass == 3) Settings.purpose_ = hc::viewer::ViewerPurpose::QuickPreview;
        if (Pass == 2) Source = PluginViewerService::NetworkSessionSource(Path);
        if (Pass >= 3) Source = Resolve();
        QVERIFY(Source);
        if (Pass != 4) Settings.sessionId_ = Session;
        auto Started = Pass == 4 ? Service.Prepare(Settings, Anchor, 800, 600) : Service.Open(Settings, Source, Anchor, 800, 600);
        QVERIFY2(Started.HasValue(), Started.HasValue() ? "" : Started.Failure().code_.c_str());
        auto Viewer = Started.Value();
        const auto State = [&] { return Viewer->Details().documentState_; };
        const auto Tab = [&] { auto List = State()["documents"].toArray(); return List.isEmpty() ? QJsonObject{} : List.first().toObject(); };
        if (Pass == 4) {
            QVERIFY(Wait([&] { return Viewer->Details().documentChannel_; }));
            QVERIFY(Viewer->OpenDocuments({{Source, {}, {}, Session}}).HasValue());
        }
        const bool Ready = Wait([&] { return Viewer->Snapshot().error_ || (!Tab().isEmpty() && State()["idle"].toBool() && !Tab()["loading"].toBool()); });
        const auto Snap = Viewer->Snapshot();
        QVERIFY2(Ready && !Snap.error_, Snap.error_ ? Snap.error_->code_.c_str() : QJsonDocument(State()).toJson().constData());
        QVERIFY2(Tab()["error"].toString().isEmpty(), QJsonDocument(Tab()).toJson().constData());
        if (!Pass) Session = Tab()["sessionId"].toString();
        QCOMPARE(Session.size(), 32);
        QCOMPARE(Tab()["sessionId"].toString(), Session);
        QCOMPARE(QDir::fromNativeSeparators(Tab()["networkOriginal"].toString()), Path);
        QCOMPARE(QDir::cleanPath(State()["recoveryRoot"].toString()), Store.Root());
        QCOMPARE(Tab()["dirty"].toBool(), Pass != 0);
        QCOMPARE(Tab()["parkable"].toBool(), !Detached);
        QCOMPARE(Tab()["canSave"].toBool(), !Detached);
        const auto Document = Tab()["documentId"].toString();
        const auto Send = [&](QJsonObject Request) {
            auto Result = Viewer->SendDocument(Request);
            if (!Result.HasValue() || !Wait([&] { return Viewer->Details().commandSequence_ >= Result.Value(); })) return false;
            const auto Details = Viewer->Details();
            if (Details.commandError_) qWarning() << Details.commandError_->code_.c_str();
            return !Details.commandError_;
        };
        if (Pass == 0 || Pass == 3) {
            if (!Pass) {
                QVERIFY(Send({{"action", "replaceText"}, {"documentId", Document}, {"text", "preserved"}}));
                // 보관을 시작하기 전에 원본을 치워 서버의 바탕 파일에 의존하지 않는지 본다.
                QVERIFY(QFile::rename(Path, Moved));
            }
            QVERIFY(Send({{"action", "park"}, {"sessionId", Session}}));
            QVERIFY(Viewer->Details().documentReply_["parked"].toBool());
        } else {
            if (Pass == 1) {
                QCOMPARE(Tab()["originalComparison"].toString(), QString("unavailable"));
                QVERIFY(!Tab()["recoveryNotice"].toString().isEmpty());
                QVERIFY(Put(Path, "external"));
                QVERIFY(Send({{"action", "compareSessionOriginal"}, {"documentId", Document}}));
                QVERIFY(Wait([&] { return Tab()["originalComparison"] == "changed"; }));
                QCOMPARE(Read(Path), QByteArray("external"));
                QVERIFY(QFile::rename(Path, Root.filePath("changed.txt")));
                QVERIFY(QFile::rename(Moved, Path));
                QVERIFY(Send({{"action", "compareSessionOriginal"}, {"documentId", Document}}));
                QVERIFY(Wait([&] { return Tab()["originalComparison"] == "unchanged"; }));
                QVERIFY(!Tab()["canSave"].toBool());
            } else {
                const auto Saved = Local.filePath(QString::number(Pass) + ".txt");
                QVERIFY(Send({{"action", "saveAs"}, {"documentId", Document}, {"path", Saved}}));
                QVERIFY(Wait([&] { return Read(Saved) == "preserved"; }));
            }
            QVERIFY(Send({{"action", "close"}, {"documentId", Document}, {"discard", true}}));
            QVERIFY(Wait([&] { return Tab().isEmpty() && State()["idle"].toBool(); }));
        }
        Viewer->Close();
        QVERIFY(Wait([&] { return Service.IsIdle(); }));
        Service.Collect();
        QCOMPARE(Read(Pass == 0 ? Moved : Path), Original);
        if (Pass != 4) {
            auto Manifest = Store.ReadSession(Session);
            QVERIFY(Manifest.HasValue());
            auto Item = Manifest.Value()["documents"].toArray().first().toObject();
            QVERIFY(Item["networkOriginal"].toBool());
            QCOMPARE(QDir::fromNativeSeparators(Item["path"].toString()), Path);
            auto Copy = Store.Read((Store.Root() + "/" + Item["snapshot"].toString()).toStdString());
            QVERIFY(Copy.HasValue() && Copy.Value().bytes_ == "preserved");
        }
    }
}
void viewerSessionProcess()
{
    QTemporaryDir Root;
    const auto Path = Root.filePath("session.txt");
    QVERIFY(Put(Path, "initial\r\n"));
    // offscreen의 가상 winId 대신 이 프로세스 소유의 보이지 않는 HWND를 넘긴다.
    const auto Parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    QVERIFY(Parent);
    const auto Release = qScopeGuard([&] { DestroyWindow(Parent); });
    const auto Anchor = QString::number(quintptr(Parent), 16);
    PluginViewerService Service([&] { return MakeNativeMaterializer(Root.path().toStdString()); });
    const auto Drain = qScopeGuard([&] { Service.CancelAll(); Wait([&] { return Service.IsIdle(); }); });
    const auto Config = qApp->property("documentViewsConfigDir").toString();
    QCOMPARE(hc::settings::DocumentPaths().directory_, Config);
    QString Session;
    for (int Pass = 0; Pass != 3; ++Pass) {
        auto Settings = Options();
        Settings.sessionId_ = Session;
        auto Start = Service.Open(Settings, Content(Path), Anchor, 800, 600);
        QVERIFY2(Start.HasValue(), Start.HasValue() ? "" : Start.Failure().code_.c_str());
        const auto Viewer = Start.Value();
        const auto State = [&] { return Viewer->Details().documentState_; };
        const auto Ready = Wait([&] {
            return Viewer->Snapshot().status_ == hc::viewer::ViewerStatus::Ready && State()["parkable"].toBool()
                && State()["idle"].toBool() && (Pass == 0 || State()["documents"].toArray().first().toObject()["dirty"].toBool());
        }, 30000);
        const auto Snapshot = Viewer->Snapshot();
        QVERIFY2(Ready, Snapshot.error_ ? Snapshot.error_->code_.c_str() : QJsonDocument(State()).toJson().constData());
        const auto Details = Viewer->Details();
        QVERIFY(Details.viewerSessions_ && Details.host_.processId_ && Details.host_.processId_ != GetCurrentProcessId());
        QCOMPARE(QDir::cleanPath(State()["recoveryRoot"].toString()), Config + "/recovery");
        const auto Document = State()["activeDocumentId"].toString();
        if (Pass == 0) Session = State()["sessionId"].toString();
        QCOMPARE(Session.size(), 32);
        QCOMPARE(State()["sessionId"].toString(), Session);
        const auto Send = [&](QJsonObject Request) {
            auto Result = Viewer->SendDocument(Request);
            return Result.HasValue() && Wait([&] { return Viewer->Details().commandSequence_ >= Result.Value(); })
                && !Viewer->Details().commandError_;
        };
        if (Pass == 0) {
            QVERIFY(Send({{"action", "replaceText"}, {"documentId", Document}, {"text", "draft"}}));
            QVERIFY(Send({{"action", "park"}, {"sessionId", Session}}));
            QVERIFY(Viewer->Details().documentReply_["parked"].toBool());
        } else if (Pass == 1) {
            QVERIFY(Send({{"action", "replaceText"}, {"documentId", Document}, {"text", "latest"}}));
            QVERIFY(Send({{"action", "checkpoint"}}));
            DocumentRecoveryStore Store(Config + "/recovery");
            QVERIFY(Wait([&] {
                auto Manifest = Store.ReadSession(Session);
                if (!Manifest.HasValue() || Manifest.Value()["cleanShutdown"].toBool()) return false;
                const auto Item = Manifest.Value()["documents"].toArray().first().toObject();
                auto Copy = Store.Read((Store.Root() + "/" + Item["snapshot"].toString()).toStdString());
                return Copy.HasValue() && Copy.Value().bytes_ == "latest";
            }));
            Viewer->ForceStop();
        } else {
            const auto Saved = Root.filePath("reopened.txt");
            QVERIFY(Send({{"action", "saveAs"}, {"documentId", Document}, {"path", Saved}}));
            QVERIFY(Wait([&] { return Read(Saved) == "latest"; }));
            QVERIFY(Send({{"action", "close"}, {"documentId", Document}}));
            QVERIFY(Wait([&] { return State()["documents"].toArray().isEmpty() && State()["idle"].toBool(); }));
        }
        Viewer->Close();
        QVERIFY(Wait([&] { return Service.IsIdle(); }));
        Service.Collect();
        QCOMPARE(Read(Path), QByteArray("initial\r\n"));
    }
}
void protocolNegotiationAndFences(){
    QTemporaryDir Root;DocumentWorkspaceWidget Workspace(Root.path());quint64 Sequence=0;QString WorkspaceId;
    auto Send=[&](QString Type,QJsonObject Payload=QJsonObject{},QString Id=QString{},QString Generation=QString{}){
        QJsonObject Request{{"protocolVersion",int(HostVersion)},{"requestId",QString::number(++Sequence)},{"workspaceId",WorkspaceId},{"documentId",Id},{"generation",Generation},
            {"messageType",Type},{"payloadLength",QJsonDocument(Payload).toJson(QJsonDocument::Compact).size()},{"payload",Payload}};
        return Workspace.HandleMessage(Request);};
    QCOMPARE(Send("DocumentState")["messageType"].toString(),QString("Error"));
    auto Hello=Send("Hello");QCOMPARE(Hello["messageType"].toString(),QString("Ready"));WorkspaceId=Hello["workspaceId"].toString();QCOMPARE(WorkspaceId.size(),32);
    QCOMPARE(Send("Hello")["messageType"].toString(),QString("Error"));QCOMPARE(Send("Unknown")["payload"].toObject()["code"].toString(),QString("document-message-type"));
    auto Heart=Send("Heartbeat");QVERIFY(Heart["payload"].toObject()["alive"].toBool());
    auto Wrong=QJsonObject{{"protocolVersion",99},{"requestId",QString::number(++Sequence)},{"messageType","Hello"},{"payload",QJsonObject{}},{"payloadLength",2}};
    QCOMPARE(Workspace.HandleMessage(Wrong)["payload"].toObject()["code"].toString(),QString("document-protocol-version"));
    Wrong["protocolVersion"]=int(HostVersion);Wrong["messageType"]="DocumentState";Wrong["workspaceId"]="forged";
    QCOMPARE(Workspace.HandleMessage(Wrong)["payload"].toObject()["code"].toString(),QString("document-workspace-token"));
    Wrong["workspaceId"]=WorkspaceId;Wrong["payloadLength"]=3;QCOMPARE(Workspace.HandleMessage(Wrong)["messageType"].toString(),QString("Error"));
    QVERIFY(Put(Root.filePath("source.txt"),"old"));auto Id=Workspace.Handle({{"action","open"},{"path",Root.filePath("source.txt")}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Workspace.Snapshot(),Id)["lifecycle"].toString()=="ready";}));
    QCOMPARE(Send("Execute",{{"action","replaceText"},{"text","bad"}},Id,"999")["messageType"].toString(),QString("Error"));
    QVERIFY(!Doc(Workspace.Snapshot(),Id)["dirty"].toBool());
}
void immutableLargeSaveAndLeaseRetirement(){
    QTemporaryDir Root;const auto Path=Root.filePath("large.txt");QByteArray Original(2*1024*1024,'x');Original.replace(0,3,"old");QVERIFY(Put(Path,Original));
    auto Input=ReadDocumentFile(Path);QVERIFY(Input.HasValue());auto Live=std::make_shared<std::atomic<int>>(0);
    auto Pin=std::make_shared<Lease>(Input.Value().source_,Live);DocumentHostBroker Broker;const auto Token=Broker.Bind(Input.Value().source_,MakeNativeWritableStorage(LocatorKind::Local,MakeNativeReadProvider(LocatorKind::Local)),Pin,Input.Value().hash_);Pin.reset();QCOMPARE(Live->load(),1);
    DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));auto Id=Workspace.Handle({{"action","open"},{"path",Path},{"sourceToken",Token},{"broker",true}})["documentId"].toString();
    QVERIFY(Wait([&]{return Doc(Workspace.Snapshot(),Id)["lifecycle"].toString()=="ready";}));
    QVERIFY(!Workspace.Handle({{"action","text.replaceAll"},{"documentId",Id},{"text","old"},{"replacement","new"}}).contains("error"));
    auto Prepared=Workspace.Handle({{"action","prepareSave"},{"documentId",Id}});QVERIFY(!Prepared.contains("bytes"));QCOMPARE(Prepared["byteLength"].toString(),QString::number(Original.size()));
    QVERIFY(!Workspace.Handle({{"action","text.replaceAll"},{"documentId",Id},{"text","new"},{"replacement","later"}}).contains("error"));
    QVERIFY(Workspace.Handle({{"action","saveRead"},{"documentId",Id},{"saveToken","stale"},{"offset","0"},{"count",10}}).contains("error"));
    QByteArray Bytes;while(Bytes.size()<Original.size()){auto Chunk=Workspace.Handle({{"action","saveRead"},{"documentId",Id},{"saveToken",Prepared["saveToken"]},{"offset",QString::number(Bytes.size())},{"count",int(HostChunkLimit)}});QVERIFY(!Chunk.contains("error"));Bytes+=QByteArray::fromBase64(Chunk["bytes"].toString().toLatin1());}
    auto Expected=Original;Expected.replace(0,3,"new");QCOMPARE(Bytes,Expected);
    auto Wrong=Prepared;Wrong["sha256"]="bad";QVERIFY(!Broker.CommitBytes(Wrong,Bytes)["committed"].toBool());
    auto Committed=Broker.CommitBytes(Prepared,Bytes);QVERIFY2(Committed["committed"].toBool(),qPrintable(Committed["error"].toString()));
    QVERIFY(!Workspace.Handle(Committed).contains("error"));QVERIFY(Doc(Workspace.Snapshot(),Id)["dirty"].toBool());QCOMPARE(Read(Path),Expected);
    // The later revision arrives in chunks through a file.
    Prepared=Workspace.Handle({{"action","prepareSave"},{"documentId",Id}});QVERIFY(!Prepared.contains("error"));Expected.replace(0,3,"later");
    Committed=Broker.CommitStream(Prepared,[&](qint64 Offset,int Count)->Result<QJsonObject>{return Workspace.Handle({{"action","saveRead"},{"documentId",Id},{"saveToken",Prepared["saveToken"]},{"offset",QString::number(Offset)},{"count",Count}});},{},0);
    QVERIFY2(Committed["committed"].toBool(),qPrintable(Committed["error"].toString()));
    QVERIFY(!Workspace.Handle(Committed).contains("error"));QVERIFY(!Doc(Workspace.Snapshot(),Id)["dirty"].toBool());QCOMPARE(Read(Path),Expected);
    QVERIFY(!Broker.CommitBytes(Prepared,Bytes)["committed"].toBool());Broker.Retain({});QCOMPARE(Live->load(),0);QVERIFY(!Broker.CommitBytes(Prepared,Bytes)["committed"].toBool());
}
void hostedPromptStopsTheOpeningLimit(){
    // The first document must appear within a limit, but the user may take longer to answer.
    QTemporaryDir Root;const auto Path=Root.filePath("large.txt");QVERIFY(Put(Path,QByteArray(33*1024*1024,'t').replace(100,1,"\n")));
    auto Live=std::make_shared<std::atomic<int>>(0);QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.resize(700,500);Surface.show();auto Choice=Options();Choice.initialContentStall_=std::chrono::milliseconds(2000);Surface.Open(Choice,Content(Path));
    const auto State=[&]{return Surface.Details().documentState_;};
    QVERIFY2(Wait([&]{return State()["awaitingUser"].toBool()||Surface.Snapshot().error_;},15000)&&!Surface.Snapshot().error_,Surface.Snapshot().error_?Surface.Snapshot().error_->code_.c_str():"no-prompt");
    QTest::qWait(5000);QVERIFY2(!Surface.Snapshot().error_,Surface.Snapshot().error_?Surface.Snapshot().error_->code_.c_str():"");QVERIFY(State()["awaitingUser"].toBool());
    QVERIFY(Wait([&]{return PressLargeTextOpen(Surface.Details().host_.processId_);}));
    QVERIFY2(Wait([&]{return (Surface.IsReady()&&State()["documents"].toArray().first().toObject()["lifecycle"].toString()=="ready")||Surface.Snapshot().error_;},30000)&&!Surface.Snapshot().error_,
        Surface.Snapshot().error_?Surface.Snapshot().error_->code_.c_str():"document-not-ready");
    QVERIFY(!State()["awaitingUser"].toBool());
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void hostedLargeSaveMemory_data(){
    QTest::addColumn<qint64>("Length");
    QTest::newRow("30 MiB")<<qint64(30)*1024*1024;
    if(qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS"))QTest::newRow("1 GiB")<<qint64(1024)*1024*1024;
}
void hostedLargeSaveMemory(){
    // The document lives in the helper: saving it must not bring its bytes into this process.
    QFETCH(qint64,Length);
    QTemporaryDir Root;const auto Path=Root.filePath("large.txt");QByteArray Part(1024*1024,'x');for(int At=79;At<Part.size();At+=80)Part[At]='\n';
    const auto Expected=[&](const QByteArray& Head,bool Write)->QByteArray{
        QFile File(Path);if(Write&&!File.open(QIODevice::WriteOnly))return {};
        QCryptographicHash Hash(QCryptographicHash::Sha256);
        for(qint64 Done=0;Done<Length;Done+=Part.size()){auto Piece=Part;if(!Done)Piece.replace(0,Head.size(),Head);Hash.addData(Piece);if(Write&&File.write(Piece)!=Piece.size())return {};}
        return Hash.result();
    };
    const auto Actual=[&]{QFile File(Path);QCryptographicHash Hash(QCryptographicHash::Sha256);return File.open(QIODevice::ReadOnly)&&Hash.addData(&File)?Hash.result():QByteArray{};};
    QVERIFY(!Expected("old",true).isEmpty());
    auto Live=std::make_shared<std::atomic<int>>(0);QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.resize(700,500);Surface.show();QElapsedTimer Timer;Timer.start();Surface.Open(Options(),Content(Path));
    const auto State=[&]{return Surface.Details().documentState_["documents"].toArray().first().toObject();};
    bool Waited=false;
    QVERIFY2(Wait([&]{
        if(Length>=32*1024*1024&&PressLargeTextOpen(Surface.Details().host_.processId_))Waited=true;
        return (Surface.IsReady()&&State()["lifecycle"].toString()=="ready")||Surface.Snapshot().error_;
    },120000)&&!Surface.Snapshot().error_,Surface.Snapshot().error_?Surface.Snapshot().error_->code_.c_str():"document-not-ready");
    qInfo("%lld bytes opened in %lld ms, prompt %d",Length,Timer.elapsed(),int(Waited));
    const auto Id=State()["documentId"].toString();
    const auto Send=[&](QJsonObject Request){const auto Queued=Surface.SendDocument(Request);return Queued.HasValue()&&Wait([&]{return Surface.Details().commandSequence_>=Queued.Value();},60000)&&!Surface.Details().commandError_;};
    const auto Private=[]{PROCESS_MEMORY_COUNTERS_EX Memory{};Memory.cb=sizeof(Memory);K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory),sizeof(Memory));return qint64(Memory.PrivateUsage);};
    QByteArray Head("old");
    for(const QByteArray Next:{QByteArray("new"),QByteArray("abc"),QByteArray("def")}){
        const bool Replaced=Send({{"action","text.replaceAll"},{"documentId",Id},{"text",QString(Head)},{"replacement",QString(Next)},{"caseSensitive",true}});
        QVERIFY2(Replaced,Surface.Details().commandError_?Surface.Details().commandError_->code_.c_str():"command-not-sent");
        QVERIFY(Wait([&]{return State()["dirty"].toBool();}));Head=Next;
        const auto Base=Private();std::atomic<qint64> Peak=Base;std::atomic<bool> Stop=false;
        std::thread Sampler([&]{while(!Stop){Peak=std::max<qint64>(Peak,Private());std::this_thread::sleep_for(std::chrono::milliseconds(2));}});
        const auto Done=qScopeGuard([&]{Stop=true;if(Sampler.joinable())Sampler.join();});
        Timer.restart();const bool Sent=Send({{"action","save"},{"documentId",Id}});
        const bool Saved=Sent&&Wait([&]{return (!State()["dirty"].toBool()&&!State()["saving"].toBool())||Surface.Snapshot().error_;},120000)&&!Surface.Snapshot().error_;
        const auto Elapsed=Timer.elapsed();Stop=true;Sampler.join();
        qInfo("%lld bytes saved in %lld ms: host private memory peak %+.1f MiB, afterwards %+.1f MiB",Length,Elapsed,double(Peak-Base)/(1024*1024),double(Private()-Base)/(1024*1024));
        QVERIFY2(Saved,QJsonDocument(State()).toJson(QJsonDocument::Compact).constData());
        QVERIFY(Peak-Base<32*1024*1024);QCOMPARE(Actual(),Expected(Next,false));
    }
    QCOMPARE(QDir(Root.path()).entryList(QDir::Files|QDir::Hidden|QDir::System),QStringList{"large.txt"});
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void mixedExeAndDllEquivalence(){
    QTemporaryDir Root;DocumentWorkspaceWidget Exe(Root.filePath("recovery"));Native Dll;QVERIFY(Dll.viewer_);QVERIFY(Wait([&]{return Dll.Call({{"action","state"}}).contains("documents");}));
    for(int Mode=0;Mode<2;++Mode){
        QStringList Ids;for(const auto& Name:QStringList{"sample.cpp","basic.pdf","alpha.png"}){
            const auto Path=Root.filePath(QString::number(Mode)+"-"+Name);QVERIFY(QFile::copy(Fixture(Name),Path));
            auto Call=[&](QJsonObject Request){return Mode?Dll.Call(Request):Exe.Handle(Request);};
            auto Id=Call({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(!Id.isEmpty());Ids<<Id;
        }
        auto Call=[&](QJsonObject Request){return Mode?Dll.Call(Request):Exe.Handle(Request);};
        QVERIFY(Wait([&]{return Call({{"action","state"}})["idle"].toBool();}));
        for(const auto& Id:Ids)
            QCOMPARE(Call({{"action","captureProtection"},{"documentId",Id},{"enabled",true}})["error"].toString(), QString("document-view-command-unsupported"));
        QVERIFY(!Call({{"action","text.find"},{"documentId",Ids[0]},{"text","main"}}).contains("error"));
        QVERIFY(!Call({{"action","replaceText"},{"documentId",Ids[0]},{"text","P3 edited\r\n"}}).contains("error"));
        QVERIFY(!Call({{"action","pdf.search"},{"documentId",Ids[1]},{"text","search"}}).contains("error"));
        QVERIFY(!Call({{"action","pdf.rotate"},{"documentId",Ids[1]},{"angle",90}}).contains("error"));
        QVERIFY(!Call({{"action","image.crop"},{"documentId",Ids[2]},{"x",1},{"y",1},{"width",12},{"height",8}}).contains("error"));
        for(int Index=0;Index<3;++Index){
            auto Id=Ids[Index];auto Printed=Root.filePath(QString("print-%1-%2.pdf").arg(Mode).arg(Index));
            QVERIFY(!Call({{"action","printToPdf"},{"documentId",Id},{"path",Printed}}).contains("error"));QVERIFY(Read(Printed).startsWith("%PDF-"));
            Call({{"action","save"},{"documentId",Id}});
        }
        QVERIFY(Wait([&]{return Call({{"action","state"}})["idle"].toBool();}));
        auto State=Call({{"action","state"}});for(auto Id:Ids)QVERIFY(!Doc(State,Id)["dirty"].toBool());
        QImage Image(Root.filePath(QString::number(Mode)+"-alpha.png"));QCOMPARE(Image.size(),QSize(12,8));
    }
    QCOMPARE(Read(Root.filePath("0-sample.cpp")),Read(Root.filePath("1-sample.cpp")));
    for(int Mode=0;Mode<2;++Mode){
        PdfiumLock Hold; const auto Bytes=Read(Root.filePath(QString::number(Mode)+"-basic.pdf"));auto Document=FPDF_LoadMemDocument64(Bytes.constData(),Bytes.size(),nullptr);QVERIFY(Document);QCOMPARE(FPDF_GetPageCount(Document),2);
        auto Page=FPDF_LoadPage(Document,0);QCOMPARE(FPDFPage_GetRotation(Page),1);auto Text=FPDFText_LoadPage(Page);QVERIFY(FPDFText_CountChars(Text)>0);FPDFText_ClosePage(Text);FPDF_ClosePage(Page);
        Page=FPDF_LoadPage(Document,1);QCOMPARE(FPDFPage_GetRotation(Page),2);FPDF_ClosePage(Page);FPDF_CloseDocument(Document);
    }
    QCOMPARE(Read(Root.filePath("0-alpha.png")),Read(Root.filePath("1-alpha.png")));
}
void externalEditorOpensMultipleWindows(){
    QTemporaryDir Root;
    const auto First=Root.filePath("first.txt"),Second=Root.filePath("second.txt");
    QVERIFY(Put(First,"first"));QVERIFY(Put(Second,"second"));
    QProcess Editor;
    Editor.start(QCoreApplication::applicationDirPath()+"/HyperEditor.exe",
        {"--config-dir",Root.path(),"--",First,Second});
    QVERIFY(Editor.waitForStarted(10000));
    const auto Pid=DWORD(Editor.processId());QVERIFY(Pid&&Pid!=GetCurrentProcessId());
    QVERIFY(Wait([&]{
        struct Finder{DWORD pid_;int count_=0;};Finder State{Pid};
        EnumWindows([](HWND Window,LPARAM Context)->BOOL{
            auto* Search=reinterpret_cast<Finder*>(Context);DWORD Owner=0;GetWindowThreadProcessId(Window,&Owner);
            wchar_t Title[256]{};GetWindowTextW(Window,Title,256);
            // The title names the document (prototype: 'first.txt — HyperEditor').
            const auto Text=QString::fromWCharArray(Title);
            if(Owner==Search->pid_&&IsWindowVisible(Window)&&(Text=="HyperEditor"||Text.endsWith(QString::fromUtf8(" — HyperEditor"))))
                ++Search->count_;
            return TRUE;
        },reinterpret_cast<LPARAM>(&State));return State.count_==2;
    },15000));
    Editor.terminate();
    if(!Editor.waitForFinished(5000)){Editor.kill();QVERIFY(Editor.waitForFinished(5000));}
    QCOMPARE(Read(First),QByteArray("first"));QCOMPARE(Read(Second),QByteArray("second"));
}
void busySdkLoadKeepsLatestSlotAndInternalTabs(){
    QTemporaryDir Root;QVERIFY(Put(Root.filePath("one.txt"),QByteArray(1024*1024,'x')));QVERIFY(Put(Root.filePath("two.txt"),"two"));QVERIFY(Put(Root.filePath("three.txt"),"three"));QVERIFY(Put(Root.filePath("internal.txt"),"internal"));
    DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));
    const auto Internal=Workspace.Handle({{"action","open"},{"path",Root.filePath("internal.txt")}})["documentId"].toString();
    const auto First=Workspace.Handle({{"action","openHost"},{"path",Root.filePath("one.txt")}})["documentId"].toString();
    QVERIFY(!Workspace.Handle({{"action","openHost"},{"path",Root.filePath("two.txt")}}).contains("error"));
    QVERIFY(!Workspace.Handle({{"action","openHost"},{"path",Root.filePath("three.txt")}}).contains("error"));
    QVERIFY(Wait([&]{auto State=Workspace.Snapshot();return State["idle"].toBool()&&Doc(State,First).isEmpty()&&State["documents"].toArray().size()==2;}));
    QVERIFY(!Doc(Workspace.Snapshot(),Internal).isEmpty());
    bool Latest=false;for(const auto& Item:Workspace.Snapshot()["documents"].toArray())if(Item.toObject()["hostSlot"].toBool())Latest=Item.toObject()["path"].toString()==Root.filePath("three.txt");QVERIFY(Latest);
}
void isolatedF3WindowOwnership(){
    QTemporaryDir Root;const auto Path=Root.filePath("tiny.txt");QVERIFY(Put(Path,QByteArray(369,'x')));
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.Open(Options(),Content(Path));
    QVERIFY(Wait([&]{return Surface.IsReady()&&Surface.Details().documentState_["idle"].toBool();},30000));
    const auto Sequence=Surface.SendDocument({{"action","present"}});QVERIFY(Sequence.HasValue());
    QVERIFY(Wait([&]{return Surface.Details().commandSequence_>=Sequence.Value();}));
    QVERIFY(!Surface.Details().commandError_);
    const auto Pid=Surface.Details().host_.processId_;QVERIFY(Pid&&Pid!=GetCurrentProcessId());
    HWND Viewer=nullptr;
    QVERIFY(Wait([&]{
        struct Finder{DWORD pid_;HWND window_=nullptr;};Finder State{Pid};
        EnumWindows([](HWND Window,LPARAM Context)->BOOL{
            auto* Search=reinterpret_cast<Finder*>(Context);DWORD Owner=0;GetWindowThreadProcessId(Window,&Owner);
            wchar_t Title[256]{};GetWindowTextW(Window,Title,256);
            if(Owner==Search->pid_&&IsWindowVisible(Window)&&QString::fromWCharArray(Title).startsWith("HyperViewer"))
                {Search->window_=Window;return FALSE;}return TRUE;
        },reinterpret_cast<LPARAM>(&State));Viewer=State.window_;return Viewer!=nullptr;
    }));
    QCOMPARE(GetAncestor(Viewer,GA_ROOT),Viewer);
    bool Parsed=false;const auto Native=Surface.Details().documentReply_["nativeWindow"].toString().toULongLong(&Parsed,16);
    QVERIFY(Parsed);QCOMPARE(quintptr(Native),quintptr(Viewer));
    QVERIFY(!IsChild(reinterpret_cast<HWND>(Surface.winId()),Viewer));
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void isolatedComicArchiveReading(){
    QTemporaryDir Root;
    QImage Page(40,60,QImage::Format_RGB32);Page.fill(Qt::green);
    QVERIFY(Page.save(Root.filePath("1.png")));QVERIFY(Page.save(Root.filePath("2.png")));
    auto Backend = MakeApprovedWcxBackend(BuiltinSevenZipOptions());
    const auto CloseBackend = qScopeGuard([&] { CloseApprovedWcxBackend(Backend); });
    ArchiveUpdate Create{Root.filePath("comic 01.zip").toStdString(), Root.path().toStdString(), {"1.png", "2.png"}};
    Create.creation_ = ArchiveCreationOptions{1, false};
    const auto Packed = Backend->Update(std::move(Create), {});
    QVERIFY2(Packed.HasValue(), Packed.HasValue() ? "" : Packed.Failure().code_.c_str());
    QVERIFY(QFile::rename(Root.filePath("comic 01.zip"),Root.filePath("comic 01.cbz")));
    QVERIFY(QFile::copy(Root.filePath("comic 01.cbz"),Root.filePath("comic 02.cbz")));
    const auto Private=Root.filePath("private");QVERIFY(QDir().mkpath(Private));
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtPluginViewerController Controller(nullptr,[Live,Private]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;Item->copyRoot_=Private;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.Open(Options(),Content(Root.filePath("comic 01.cbz")));
    const bool Ready=Wait([&]{return Surface.IsReady()&&Surface.Details().documentState_["idle"].toBool();},30000);
    QVERIFY2(Ready,qPrintable(QString::fromStdString(Surface.Snapshot().error_?Surface.Snapshot().error_->code_:std::string{})+" "+QString::fromUtf8(QJsonDocument(Surface.Details().documentState_).toJson(QJsonDocument::Compact))));
    auto State=Surface.Details().documentState_;const auto Id=State["activeDocumentId"].toString();
    const auto Document=Doc(State,Id);
    QVERIFY2(Document["lifecycle"]=="ready",qPrintable(QJsonDocument(State).toJson(QJsonDocument::Compact)));
    QVERIFY(Wait([&]{return Doc(Surface.Details().documentState_,Id)["view"].toObject()["reading"].toObject()["book"].toString()==Root.filePath("comic 01.cbz");}));
    QCOMPARE(Doc(Surface.Details().documentState_,Id)["view"].toObject()["reading"].toObject()["pageCount"].toInt(),2);
    const auto Sequence=Surface.SendDocument({{"action","reading.page"},{"page",1},{"documentId",Id}});QVERIFY(Sequence.HasValue());
    QVERIFY(Wait([&]{return Surface.Details().commandSequence_>=Sequence.Value();}));QVERIFY(!Surface.Details().commandError_);
    QCOMPARE(Doc(Surface.Details().documentState_,Id)["view"].toObject()["reading"].toObject()["page"].toInt(),1);
    const auto Next=Surface.SendDocument({{"action","reading.volume"},{"direction",1},{"documentId",Id}});QVERIFY(Next.HasValue());
    QVERIFY(Wait([&]{return Doc(Surface.Details().documentState_,Id)["view"].toObject()["reading"].toObject()["book"].toString()==Root.filePath("comic 02.cbz");}));
    QVERIFY(!Doc(Surface.Details().documentState_,Id)["dirty"].toBool());
    // A book opened inside the viewer, as from its recent documents. The host never named this folder.
    QVERIFY(QDir().mkpath(Root.filePath("elsewhere")));
    const auto Other=Root.filePath("elsewhere/other.zip");QVERIFY(QFile::copy(Root.filePath("comic 01.cbz"),Other));
    const auto Opened=Surface.SendDocument({{"action","open"},{"path",Other}});QVERIFY(Opened.HasValue());
    QJsonObject Reading;
    const bool Found=Wait([&]{
        for(const auto& Item:Surface.Details().documentState_["documents"].toArray()){
            const auto Candidate=Item.toObject()["view"].toObject()["reading"].toObject();
            if(Candidate["book"].toString()==Other)Reading=Candidate;
        }
        return !Reading.isEmpty();
    });
    QVERIFY2(Found,QJsonDocument(Surface.Details().documentState_).toJson(QJsonDocument::Compact).constData());
    QCOMPARE(Reading["pageCount"].toInt(),2);QCOMPARE(Reading["listingWarning"].toString(),QString());
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void optionalIsolatedComicLandscapeReading(){
    const auto Path=qEnvironmentVariable("HC_COMIC_BENCH_PATH");
    if(Path.isEmpty()) QSKIP("Set HC_COMIC_BENCH_PATH for the real archive integration check");
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.resize(1200,800);Surface.show();
    Surface.Open(Options(),Content(Path));
    const auto Close=qScopeGuard([&]{Surface.Close();Wait([&]{return Controller.IsIdle();});});
    QVERIFY(Wait([&]{return Surface.IsReady() && !Surface.Details().documentState_["activeDocumentId"].toString().isEmpty();},30000));
    const auto Id=Surface.Details().documentState_["activeDocumentId"].toString();QVERIFY(!Id.isEmpty());
    const auto Reading=[&]{return Doc(Surface.Details().documentState_,Id)["view"].toObject()["reading"].toObject();};
    QVERIFY(Wait([&]{return Reading()["pageCount"].toInt()==101;},30000));
    const auto Present=Surface.SendDocument({{"action","present"}});QVERIFY(Present.HasValue());
    QVERIFY(Wait([&]{return Surface.Details().commandSequence_>=Present.Value();}));
    for(const int Page:{13,14,13,14}){
        const auto Sequence=Surface.SendDocument({{"action","reading.page"},{"page",Page},{"documentId",Id}});
        QVERIFY(Sequence.HasValue());
        QVERIFY(Wait([&]{return Reading()["presentedPage"].toInt(-1)==Page && !Reading()["transitioning"].toBool();},30000));
        QCOMPARE(Reading()["presentedLastPage"].toInt(-1),Page);
        QVERIFY(!Surface.Details().commandError_);
    }
    QVERIFY(!Doc(Surface.Details().documentState_,Id)["dirty"].toBool());
}
void isolatedFileDialogsRemainResponsive_data(){
    QTest::addColumn<bool>("SaveAs");QTest::addColumn<bool>("Modal");QTest::addColumn<bool>("CancelHost");QTest::addColumn<bool>("Preview");
    QTest::newRow("open")<<false<<false<<false<<false;QTest::newRow("save-as")<<true<<false<<false<<false;
    QTest::newRow("dirty-close")<<false<<true<<false<<false;QTest::newRow("cancel-modal")<<false<<true<<true<<false;
    QTest::newRow("print-preview")<<false<<true<<false<<true;
}
void isolatedFileDialogsRemainResponsive(){
    QFETCH(bool,SaveAs);QFETCH(bool,Modal);QFETCH(bool,CancelHost);QFETCH(bool,Preview);
    QTemporaryDir Root;const auto Path=Root.filePath(Modal&&!Preview?"dialog.txt":"dialog.png");
    QImage Page(40,60,QImage::Format_RGB32);Page.fill(Qt::green);
    if(Modal&&!Preview)QVERIFY(Put(Path,"original"));else QVERIFY(Page.save(Path));
    QWidget Main;Main.resize(900,650);Main.show();QVERIFY(QTest::qWaitForWindowExposed(&Main));
    QVERIFY(Foreground(reinterpret_cast<HWND>(Main.winId())));QVERIFY(QTest::qWaitForWindowActive(&Main));
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtViewerHost Host(&Main,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    const auto Drain=qScopeGuard([&]{Host.CloseAll();Wait([&]{return Host.IsIdle();});});
    bool Finished=false,Success=false;QString Failure;
    auto* Window=Host.OpenPlugin(Options(),{{Content(Path),{}}},"File dialog",
        [&](bool Ready,const QString& Error){Finished=true;Success=Ready;Failure=Error;});
    QVERIFY(Window);QVERIFY(Wait([&]{return Finished;},30000));QVERIFY2(Success,qPrintable(Failure));
    QPointer<QtPluginViewerSurface> Surface=Window->findChild<QtPluginViewerSurface*>();QVERIFY(Surface);
    const auto Connection=connect(Surface,&QtPluginViewerSurface::Failed,this,[&](const QString& Code){Failure=Code;});
    const auto Disconnect=qScopeGuard([&]{disconnect(Connection);});
    const auto Pid=Surface->Details().host_.processId_;
    WinHandle Process(OpenProcess(SYNCHRONIZE,FALSE,Pid));QVERIFY(Process.Valid());
    QVERIFY(Wait([&]{DWORD ForegroundPid=0;GetWindowThreadProcessId(GetForegroundWindow(),&ForegroundPid);return ForegroundPid==Pid;}));
    const auto Viewer=GetForegroundWindow();
    QVERIFY(Wait([&]{const auto State=Surface->Details().documentState_;return !State["activeDocumentId"].toString().isEmpty()
        &&Doc(State,State["activeDocumentId"].toString())["lifecycle"]=="ready";}));
    if(Modal&&!Preview){const auto Id=Surface->Details().documentState_["activeDocumentId"].toString();
        const auto Changed=Surface->SendDocument({{"action","replaceText"},{"documentId",Id},{"text","changed"}});QVERIFY(Changed.HasValue());
        QVERIFY(Wait([&]{return Surface->Details().commandSequence_>=Changed.Value();}));
        const auto Details=Surface->Details();QVERIFY2(!Details.commandError_,Details.commandError_?Details.commandError_->code_.c_str():"");
        QVERIFY2(Wait([&]{return Doc(Surface->Details().documentState_,Id)["dirty"].toBool();}),qPrintable(QJsonDocument(Surface->Details().documentState_).toJson()));}
    const auto Press=[](WORD Key,WORD Modifier=0,WORD SecondModifier=0){
        std::vector<INPUT> Keys;const auto Append=[&](WORD Code,DWORD Flags){INPUT Input{};Input.type=INPUT_KEYBOARD;Input.ki.wVk=Code;Input.ki.dwFlags=Flags;Keys.push_back(Input);};
        if(Modifier)Append(Modifier,0);if(SecondModifier)Append(SecondModifier,0);Append(Key,0);Append(Key,KEYEVENTF_KEYUP);
        if(SecondModifier)Append(SecondModifier,KEYEVENTF_KEYUP);if(Modifier)Append(Modifier,KEYEVENTF_KEYUP);
        return SendInput(UINT(Keys.size()),Keys.data(),sizeof(INPUT))==Keys.size();};
    const auto Type=[](const QString& Text){std::vector<INPUT> Keys;for(const auto Character:Text){INPUT Input{};Input.type=INPUT_KEYBOARD;
        Input.ki.wScan=Character.unicode();Input.ki.dwFlags=KEYEVENTF_UNICODE;Keys.push_back(Input);
        Input.ki.dwFlags|=KEYEVENTF_KEYUP;Keys.push_back(Input);}return SendInput(UINT(Keys.size()),Keys.data(),sizeof(INPUT))==Keys.size();};
    const auto Launch=[&]{if(Preview)return Surface->SendDocument({{"action","printPreview"},{"documentId",Surface->Details().documentState_["activeDocumentId"]}}).HasValue();
        return Modal?Press('W',VK_CONTROL):SaveAs?Press('S',VK_CONTROL,VK_SHIFT):Press('O',VK_CONTROL);};
    const auto FindDialog=[&]{struct Search{DWORD pid_;QString title_;HWND found_=nullptr;}State{Pid,Preview?QString{}:Modal?QString::fromUtf8("변경 내용 저장"):SaveAs?QString::fromUtf8("다른 이름 저장"):QString::fromUtf8("문서 열기")};
        EnumWindows([](HWND Candidate,LPARAM Context)->BOOL{auto* Search=reinterpret_cast<struct Search*>(Context);
            DWORD Owner=0;GetWindowThreadProcessId(Candidate,&Owner);wchar_t Title[256]{};GetWindowTextW(Candidate,Title,256);
            const auto Parent=GetWindow(Candidate,GW_OWNER);
            const bool Match=Search->title_.isEmpty()?Parent&&!IsWindowEnabled(Parent):QString::fromWCharArray(Title)==Search->title_;
            if(Owner==Search->pid_&&IsWindowVisible(Candidate)&&Match)
                {Search->found_=Candidate;return FALSE;}return TRUE;},reinterpret_cast<LPARAM>(&State));
        return State.found_;};
    QVERIFY(Launch());HWND Dialog=nullptr;QVERIFY(Wait([&]{Dialog=FindDialog();return Dialog!=nullptr;}));
    const auto Closed=qScopeGuard([&]{if(IsWindow(Dialog))PostMessageW(Dialog,WM_CLOSE,0,0);});
    QString Phase="first-dialog",Selected;const auto FirstDialog=Dialog;bool Completed=false;
    const auto ClassName=[](HWND Native){wchar_t Text[128]{};GetClassNameW(Native,Text,128);return QString::fromWCharArray(Text);};
    const auto NativeText=[](HWND Native){wchar_t Text[1024]{};DWORD_PTR Count=0;
        if(!SendMessageTimeoutW(Native,WM_GETTEXT,std::size(Text),reinterpret_cast<LPARAM>(Text),SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,100,&Count))return QString{};
        return QString::fromWCharArray(Text,int(std::min<DWORD_PTR>(Count,std::size(Text)-1)));};
    const auto DialogReady=[&]{DWORD OwnerPid=0;const auto Thread=GetWindowThreadProcessId(Dialog,&OwnerPid);GUITHREADINFO Info{sizeof(Info)};
        return OwnerPid==Pid&&IsWindowVisible(Dialog)&&IsWindowEnabled(Dialog)&&GetAncestor(GetForegroundWindow(),GA_ROOT)==GetAncestor(Dialog,GA_ROOT)
            &&GetGUIThreadInfo(Thread,&Info)&&GetAncestor(Info.hwndActive,GA_ROOT)==GetAncestor(Dialog,GA_ROOT)
            &&Info.hwndFocus&&(Info.hwndFocus==Dialog||IsChild(Dialog,Info.hwndFocus));};
    const std::function<QJsonObject(HWND)> Describe=[&](HWND Native){DWORD OwnerPid=0;const auto Thread=GetWindowThreadProcessId(Native,&OwnerPid);GUITHREADINFO Info{sizeof(Info)};const auto Gui=GetGUIThreadInfo(Thread,&Info);
        return QJsonObject{{"hwnd",QString::number(quintptr(Native),16)},{"owner",QString::number(quintptr(GetWindow(Native,GW_OWNER)),16)},{"pid",qint64(OwnerPid)},{"thread",qint64(Thread)},
            {"class",ClassName(Native)},{"text",OwnerPid==Pid?NativeText(Native):QString{}},{"visible",bool(IsWindowVisible(Native))},{"enabled",bool(IsWindowEnabled(Native))},
            {"gui",bool(Gui)},{"flags",qint64(Info.flags)},{"active",QString::number(quintptr(Info.hwndActive),16)},{"focus",QString::number(quintptr(Info.hwndFocus),16)},
            {"focusClass",ClassName(Info.hwndFocus)},{"focusText",OwnerPid==Pid?NativeText(Info.hwndFocus):QString{}}};};
    const auto Evidence=qScopeGuard([&]{if(Completed)return;
        qWarning()<<"Native dialog failure phase"<<Phase<<"selected"<<Selected<<"first"<<Describe(FirstDialog)<<"current"<<Describe(Dialog)<<"foreground"<<Describe(GetForegroundWindow());
        struct NativeDialogDump{DWORD pid_;unsigned remaining_=20;const std::function<QJsonObject(HWND)>* describe_;QJsonArray values_;};NativeDialogDump DumpState{Pid,20,&Describe,{}};
        EnumWindows([](HWND Candidate,LPARAM Param)->BOOL{auto& Value=*reinterpret_cast<NativeDialogDump*>(Param);DWORD OwnerPid=0;GetWindowThreadProcessId(Candidate,&OwnerPid);
            if(OwnerPid!=Value.pid_||!IsWindowVisible(Candidate))return TRUE;if(!Value.remaining_)return FALSE;--Value.remaining_;Value.values_.append((*Value.describe_)(Candidate));
            EnumChildWindows(Candidate,[](HWND Child,LPARAM Param)->BOOL{auto& Value=*reinterpret_cast<NativeDialogDump*>(Param);if(!IsWindowVisible(Child))return TRUE;
                if(!Value.remaining_)return FALSE;--Value.remaining_;Value.values_.append((*Value.describe_)(Child));return TRUE;},Param);return Value.remaining_!=0;},reinterpret_cast<LPARAM>(&DumpState));
        qWarning()<<"Native dialog visible windows"<<DumpState.values_;
        const auto Shot=QDir(QCoreApplication::applicationDirPath()).filePath(QString("dialog-%1-%2.png").arg(QString::fromLatin1(QTest::currentDataTag()),Phase));
        if(Main.screen())qWarning()<<"Native dialog screenshot"<<Shot<<Main.screen()->grabWindow(0).save(Shot);
    });
    // Exercise native directory browsing, including a redirected drive when
    // explicitly supplied by a connected RDP test session.
    if(!Modal){const auto Browse=qEnvironmentVariable("HC_FILE_DIALOG_TEST_DIR",Root.path());
        Phase="first-dialog-input";QVERIFY(Foreground(Dialog));QVERIFY(Wait(DialogReady,3000));
        QVERIFY(Press('D',VK_MENU));QVERIFY(Type(QDir::toNativeSeparators(Browse)));QVERIFY(Press(VK_RETURN));}
    Phase="first-dialog-hold";
    QTest::qWait(18500);
    QCOMPARE(WaitForSingleObject(Process.Get(),0),DWORD(WAIT_TIMEOUT));
    QVERIFY2(Surface,qPrintable(Failure));
    const auto Details=Surface->Details();
    QVERIFY2(Details.host_.running_,Details.host_.failure_?Details.host_.failure_->code_.c_str():"Host exited while browsing files");
    QVERIFY(IsWindow(Dialog));QVERIFY(IsWindowVisible(Dialog));
    if(CancelHost){Host.CloseAll();QVERIFY(Wait([&]{return Host.IsIdle();},5000));
        QCOMPARE(WaitForSingleObject(Process.Get(),0),DWORD(WAIT_OBJECT_0));QCOMPARE(Read(Path),QByteArray("original"));Completed=true;return;}
    if(Modal){SetLastError(0);const auto Posted=PostMessageW(Dialog,WM_CLOSE,0,0);const auto Error=GetLastError();
        QVERIFY2(Posted,qPrintable(QString("dialog close error=%1 valid=%2 visible=%3").arg(Error).arg(bool(IsWindow(Dialog))).arg(bool(IsWindowVisible(Dialog)))));
        QVERIFY(Wait([&]{return !IsWindow(Dialog)||!IsWindowVisible(Dialog);}));}
    const auto Sequence=Surface->SendDocument({{"action","state"}});QVERIFY(Sequence.HasValue());
    QVERIFY(Wait([&]{return Surface&&Surface->Details().commandSequence_>=Sequence.Value();},3000));
    QVERIFY(!Surface->Details().commandError_);
    if(Modal){QCOMPARE(Surface->Details().documentState_["documents"].toArray().size(),1);
        if(!Preview)QCOMPARE(Read(Path),QByteArray("original"));else QVERIFY(!QImage(Path).isNull());Completed=true;return;}
    Phase="first-dialog-cancel";
    QVERIFY(PostMessageW(Dialog,WM_CLOSE,0,0));
    QVERIFY(Wait([&]{return !IsWindow(Dialog)||!IsWindowVisible(Dialog);}));
    QVERIFY(Surface->IsReady());
    QCOMPARE(Surface->Details().documentState_["documents"].toArray().size(),1);
    Selected=Root.filePath(SaveAs?"saved.png":"picked.png");
    if(!SaveAs)QVERIFY(Page.save(Selected));
    QVERIFY(Wait([&]{return IsWindowEnabled(Viewer);}));
    QVERIFY(Foreground(Viewer));QVERIFY(Wait([&]{return GetForegroundWindow()==Viewer;}));QTest::qWait(200);
    Phase="second-dialog-launch";QVERIFY(Launch());QVERIFY(Wait([&]{Dialog=FindDialog();return Dialog!=nullptr;}));
    Phase="second-dialog-focus";QVERIFY(Foreground(Dialog));QVERIFY(Wait(DialogReady,3000));QVERIFY(Press('N',VK_MENU));
    HWND Filename=nullptr;QVERIFY(Wait([&]{GUITHREADINFO Info{sizeof(Info)};if(!DialogReady()||!GetGUIThreadInfo(GetWindowThreadProcessId(Dialog,nullptr),&Info))return false;
        Filename=Info.hwndFocus;return IsChild(Dialog,Filename)&&ClassName(Filename).contains("Edit",Qt::CaseInsensitive);},3000));
    Phase="second-dialog-filename";QVERIFY(Press('A',VK_CONTROL));QVERIFY(Type(QDir::toNativeSeparators(Selected)));
    QVERIFY(Wait([&]{return DialogReady()&&NativeText(Filename)==QDir::toNativeSeparators(Selected);},3000));
    qInfo()<<"Native dialog exact filename verified"<<ClassName(Filename)<<NativeText(Filename);
    Phase="second-dialog-accept";QVERIFY(Press(VK_RETURN));
    QVERIFY(Wait([&]{return !IsWindow(Dialog)||!IsWindowVisible(Dialog);}));
    Phase="second-dialog-document";QVERIFY(Wait([&]{if(!Surface)return false;for(const auto& Item:Surface->Details().documentState_["documents"].toArray()){
        const auto Document=Item.toObject();if(Document["path"].toString()==Selected&&Document["lifecycle"]=="ready"&&!Document["loading"].toBool())return true;}return false;}));
    QVERIFY(!QImage(Selected).isNull());Completed=true;
}
void isolatedImageSiblingKeyboardNavigation_data(){
    QTest::addColumn<bool>("Direct");
    QTest::newRow("local-direct")<<true;QTest::newRow("materialized")<<false;
}
void isolatedImageSiblingKeyboardNavigation(){
    QFETCH(bool,Direct);QTemporaryDir Root;
    QImage Page(40,60,QImage::Format_RGB32);Page.fill(Qt::green);
    for(int I=1;I<=3;++I)QVERIFY(Page.save(Root.filePath(QString::number(I)+".png")));
    const auto Private=Root.filePath("private");QVERIFY(QDir().mkpath(Private));
    QWidget Main;Main.resize(900,650);Main.show();Main.activateWindow();QVERIFY(QTest::qWaitForWindowActive(&Main));
    QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Main.winId())));
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtViewerHost Host(&Main,[Live,Private]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;Item->copyRoot_=Private;return std::shared_ptr<IMaterializer>(Item);});
    const auto Drain=qScopeGuard([&]{Host.CloseAll();Wait([&]{return Host.IsIdle();});});
    bool Finished=false,Success=false;QString Failure;
    auto Source=Content(Root.filePath("2.png"));QVERIFY(Source);
    // A locally backed SMB descriptor exercises the non-direct materializer path.
    if(!Direct)Source->entry_.locator_.kind_=LocatorKind::Smb;
    auto* Window=Host.OpenPlugin(Options(),{{Source,{}}},"Image keys",
        [&](bool Ready,const QString& Error){Finished=true;Success=Ready;Failure=Error;});
    QVERIFY(Window);QVERIFY(Wait([&]{return Finished;},30000));QVERIFY2(Success,qPrintable(Failure));
    auto* Surface=Window->findChild<QtPluginViewerSurface*>();QVERIFY(Surface);
    const auto Pid=Surface->Details().host_.processId_;
    QVERIFY(Wait([&]{DWORD ForegroundPid=0;GetWindowThreadProcessId(GetForegroundWindow(),&ForegroundPid);return ForegroundPid==Pid;}));
    const auto Viewer=GetForegroundWindow();
    const auto Current=[&]{const auto State=Surface->Details().documentState_;return Doc(State,State["activeDocumentId"].toString());};
    const auto Id=Current()["documentId"].toString();
    QCOMPARE(Current()["path"].toString(),Direct?Root.filePath("2.png"):Private+"/2.png");
    QCOMPARE(Live->load(),Direct?0:1);
    QVERIFY(!Current()["sourceToken"].toString().isEmpty());
    QVERIFY(Wait([&]{return Current()["lifecycle"]=="ready"&&!Current()["loading"].toBool();}));
    QVERIFY(Surface->SendDocument({{"action","focus"}}).HasValue());
    const auto ViewerThread=GetWindowThreadProcessId(Viewer,nullptr);
    QVERIFY(Wait([&]{GUITHREADINFO Info{sizeof(Info)};
        return GetGUIThreadInfo(ViewerThread,&Info)&&GetForegroundWindow()==Viewer
            &&(Info.hwndFocus==Viewer||IsChild(Viewer,Info.hwndFocus));}));
    const auto Press=[&](WORD Key){INPUT Keys[2]{};Keys[0].type=Keys[1].type=INPUT_KEYBOARD;Keys[0].ki.wVk=Keys[1].ki.wVk=Key;Keys[1].ki.dwFlags=KEYEVENTF_KEYUP;return SendInput(2,Keys,sizeof(INPUT));};
    QCOMPARE(Press(VK_SPACE),UINT(2));
    QVERIFY(Wait([&]{return Current()["path"].toString()==Root.filePath("3.png")&&Current()["lifecycle"]=="ready";},20000));
    QCOMPARE(Surface->Details().documentState_["documents"].toArray().size(),1);QCOMPARE(Current()["documentId"].toString(),Id);
    QVERIFY(Current()["sourceToken"].toString().isEmpty());
    QCOMPARE(Press(VK_BACK),UINT(2));
    QVERIFY(Wait([&]{return Current()["path"].toString()==Root.filePath("2.png")&&Current()["lifecycle"]=="ready";},20000));
    QCOMPARE(Surface->Details().documentState_["documents"].toArray().size(),1);QCOMPARE(Current()["documentId"].toString(),Id);
    QVERIFY(!Current()["dirty"].toBool());
    QVERIFY(PostMessageW(Viewer,WM_CLOSE,0,0));
    QVERIFY(Wait([&]{return !IsWindow(Viewer)||!IsWindowVisible(Viewer);},20000));
}
void f3WindowStaysRestoredAfterLoadingDialogHides(){
    QTemporaryDir Root;const auto Path=Root.filePath("visible.txt");QVERIFY(Put(Path,"visible"));
    QWidget Main;Main.resize(1100,800);Main.show();
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtViewerHost Host(&Main,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);
    });
    Host.PreparePlugin(Options());
    QVERIFY(Wait([&]{
        auto* Prepared=Main.findChild<QDialog*>("hc.document.prepared");
        auto* Surface=Prepared?Prepared->findChild<QtPluginViewerSurface*>():nullptr;
        return Surface&&Surface->IsReady();
    },30000));
    bool Finished=false,Success=false;QString Failure;
    const auto Window=Host.OpenPlugin(Options(),{{Content(Path),{}}},"HyperViewer",
        [&](bool Ready,const QString& Error){Finished=true;Success=Ready;Failure=Error;});
    QVERIFY(Window);
    QVERIFY2(Wait([&]{return Finished;},30000),qPrintable(Failure));
    QVERIFY2(Success,qPrintable(Failure));
    QVERIFY(Window->isHidden());
    const auto Surface=Window->findChild<QtPluginViewerSurface*>();QVERIFY(Surface);
    const auto Pid=Surface->Details().host_.processId_;QVERIFY(Pid);
    HWND Viewer=nullptr;
    QVERIFY(Wait([&]{
        struct Finder{DWORD pid_;HWND window_=nullptr;};Finder State{Pid};
        EnumWindows([](HWND Candidate,LPARAM Context)->BOOL{
            auto* Search=reinterpret_cast<Finder*>(Context);DWORD Owner=0;GetWindowThreadProcessId(Candidate,&Owner);
            wchar_t Title[256]{};GetWindowTextW(Candidate,Title,256);
            if(Owner==Search->pid_&&IsWindowVisible(Candidate)&&QString::fromWCharArray(Title).startsWith("HyperViewer"))
                {Search->window_=Candidate;return FALSE;}return TRUE;
        },reinterpret_cast<LPARAM>(&State));Viewer=State.window_;return Viewer!=nullptr;
    }));
    QTest::qWait(1200);
    QVERIFY(IsWindow(Viewer));
    const auto Foreground=GetForegroundWindow();DWORD ForegroundPid=0;
    GetWindowThreadProcessId(Foreground,&ForegroundPid);wchar_t ForegroundTitle[256]{};
    GetWindowTextW(Foreground,ForegroundTitle,256);
    qInfo().noquote()<<QString("F3 viewer=%1 foreground=%2 pid=%3 title=%4 iconic=%5 dialogHidden=%6")
        .arg(quintptr(Viewer),0,16).arg(quintptr(GetForegroundWindow()),0,16)
        .arg(ForegroundPid).arg(QString::fromWCharArray(ForegroundTitle))
        .arg(bool(IsIconic(Viewer))).arg(Window->isHidden());
    if(Foreground)QVERIFY2(Foreground!=reinterpret_cast<HWND>(Main.winId()),
        "HyperCommander regained the foreground after presenting the F3 viewer");
    QVERIFY2(!IsIconic(Viewer),"F3 viewer minimized after the loading dialog was hidden");
    QVERIFY(IsWindowVisible(Viewer));
    Host.CloseAll();QVERIFY(Wait([&]{return Host.IsIdle();}));
}
void f3TextAcceptsKeyboardWithoutClick_data(){
    QTest::addColumn<bool>("Prepared");
    QTest::newRow("cold")<<false; QTest::newRow("prepared")<<true;
}
void f3TextAcceptsKeyboardWithoutClick(){
    QFETCH(bool,Prepared);
    QTemporaryDir Root; const auto Path=Root.filePath("keyboard.txt"); QVERIFY(Put(Path,"keyboard fixture"));
    QWidget Main; QVBoxLayout Layout(&Main); QLineEdit Input; Layout.addWidget(&Input);
    Main.resize(800,600); Main.show(); Main.activateWindow();
    Foreground(reinterpret_cast<HWND>(Main.winId()));QTRY_COMPARE(GetForegroundWindow(),reinterpret_cast<HWND>(Main.winId()));
    QVERIFY(QTest::qWaitForWindowActive(&Main)); Input.setFocus();
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtViewerHost Host(&Main,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);
    });
    const auto Drain=qScopeGuard([&]{Host.CloseAll();Wait([&]{return Host.IsIdle();});});
    if(Prepared){
        Host.PreparePlugin(Options());
        QVERIFY(Wait([&]{auto* Window=Main.findChild<QDialog*>("hc.document.prepared");
            auto* Surface=Window?Window->findChild<QtPluginViewerSurface*>():nullptr;return Surface&&Surface->IsReady();},30000));
        QCOMPARE(GetForegroundWindow(),reinterpret_cast<HWND>(Main.winId()));
        QVERIFY(Input.hasFocus());
    }
    // Real input to HC after prewarming revokes the helper's foreground grant.
    // A direct OpenPlugin call can leave that grant in place and hide this race.
    INPUT Keys[2]{}; Keys[0].type=Keys[1].type=INPUT_KEYBOARD;
    Keys[0].ki.wVk=Keys[1].ki.wVk='X'; Keys[1].ki.dwFlags=KEYEVENTF_KEYUP;
    QCOMPARE(SendInput(2,Keys,sizeof(INPUT)),UINT(2)); QVERIFY(Wait([&]{return !Input.text().isEmpty();}));
    const auto MainText=Input.text();
    bool Finished=false,Success=false; QString Failure; QDialog* Window=nullptr;
    QShortcut Open(QKeySequence(Qt::Key_F3),&Main);
    connect(&Open,&QShortcut::activated,&Main,[&]{Window=Host.OpenPlugin(Options(),{{Content(Path),{}}},"Keyboard F3",
        [&](bool Ready,const QString& Error){Finished=true;Success=Ready;Failure=Error;});});
    Keys[0].ki.wVk=Keys[1].ki.wVk=VK_F3;
    QCOMPARE(SendInput(2,Keys,sizeof(INPUT)),UINT(2)); QVERIFY(Wait([&]{return Window!=nullptr;}));
    QVERIFY2(Wait([&]{return Finished;},30000),qPrintable(Failure)); QVERIFY2(Success,qPrintable(Failure));
    auto* Surface=Window->findChild<QtPluginViewerSurface*>(); QVERIFY(Surface);
    HWND Viewer=nullptr; const auto Pid=Surface->Details().host_.processId_; QVERIFY(Pid);
    QVERIFY(Wait([&]{
        struct Finder{DWORD pid_;HWND window_=nullptr;};Finder State{Pid};
        EnumWindows([](HWND Candidate,LPARAM Context)->BOOL{
            auto* Search=reinterpret_cast<Finder*>(Context);DWORD Owner=0;GetWindowThreadProcessId(Candidate,&Owner);
            wchar_t Title[256]{};GetWindowTextW(Candidate,Title,256);
            if(Owner==Search->pid_&&IsWindowVisible(Candidate)&&QString::fromWCharArray(Title).startsWith("HyperViewer"))
                {Search->window_=Candidate;return FALSE;}return TRUE;
        },reinterpret_cast<LPARAM>(&State));Viewer=State.window_;return Viewer!=nullptr;
    }));
    QVERIFY(Wait([&]{return GetForegroundWindow()==Viewer;}));
    GUITHREADINFO Thread{sizeof(GUITHREADINFO)};
    QVERIFY(GetGUIThreadInfo(GetWindowThreadProcessId(Viewer,nullptr),&Thread));
    qInfo()<<"F3 native foreground/focus"<<Viewer<<Thread.hwndFocus;
    const auto State=Surface->Details().documentState_; const auto Id=State["activeDocumentId"].toString(); QVERIFY(!Id.isEmpty());
    const auto Revision=Doc(State,Id)["revision"].toString();
    // Do not repair focus or click the viewer: input must work on presentation.
    Keys[0].ki.wVk=Keys[1].ki.wVk='Z'; Keys[1].ki.dwFlags=KEYEVENTF_KEYUP;
    QCOMPARE(SendInput(2,Keys,sizeof(INPUT)),UINT(2));
    QVERIFY2(Wait([&]{return Doc(Surface->Details().documentState_,Id)["revision"].toString()!=Revision;},1500),
        "The newly presented F3 text viewer must accept keyboard input without a click");
    QVERIFY(Doc(Surface->Details().documentState_,Id)["dirty"].toBool()); QCOMPARE(Input.text(),MainText);
}
void twoF3WindowsSwitchKeyboardInput(){
    QTemporaryDir Root;
    const auto FirstPath=Root.filePath("first.txt"), SecondPath=Root.filePath("second.txt");
    QVERIFY(Put(FirstPath,"first"));QVERIFY(Put(SecondPath,"second"));
    QWidget Main;Main.resize(1100,800);Main.show();
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtPluginViewerController Controller(&Main,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);
    });
    QDialog FirstDialog(&Main),SecondDialog(&Main);
    FirstDialog.resize(950,700);SecondDialog.resize(950,700);
    auto* FirstSurface=new QtPluginViewerSurface(&Controller,&FirstDialog);
    auto* SecondSurface=new QtPluginViewerSurface(&Controller,&SecondDialog);
    (new QVBoxLayout(&FirstDialog))->addWidget(FirstSurface);
    (new QVBoxLayout(&SecondDialog))->addWidget(SecondSurface);
    FirstDialog.show();SecondDialog.show();
    QSignalSpy FirstFailed(FirstSurface,&QtPluginViewerSurface::Failed);
    QSignalSpy SecondFailed(SecondSurface,&QtPluginViewerSurface::Failed);
    FirstSurface->Open(Options(),Content(FirstPath));
    SecondSurface->Open(Options(),Content(SecondPath));
    const auto Loaded=Wait([&]{return (FirstSurface->IsReady()&&SecondSurface->IsReady()
        && FirstSurface->Details().documentState_["idle"].toBool()
        && SecondSurface->Details().documentState_["idle"].toBool())
        || !FirstFailed.isEmpty() || !SecondFailed.isEmpty();},30000);
    QVERIFY2(Loaded && FirstFailed.isEmpty() && SecondFailed.isEmpty()
        && FirstSurface->IsReady() && SecondSurface->IsReady(),
        qPrintable(QString("F3 open: first=%1 second=%2 snapshot=%3/%4")
            .arg(FirstFailed.isEmpty()?QString():FirstFailed.first().first().toString(),
                SecondFailed.isEmpty()?QString():SecondFailed.first().first().toString(),
                FirstSurface->Snapshot().error_?QString::fromStdString(FirstSurface->Snapshot().error_->code_):QString(),
                SecondSurface->Snapshot().error_?QString::fromStdString(SecondSurface->Snapshot().error_->code_):QString())));
    const auto FindViewer=[](DWORD Pid){
        struct Finder{DWORD pid_;HWND window_=nullptr;};
        Finder State{Pid};
        EnumWindows([](HWND Window,LPARAM Context)->BOOL{
            auto* Search=reinterpret_cast<Finder*>(Context);DWORD Owner=0;GetWindowThreadProcessId(Window,&Owner);
            if(Owner!=Search->pid_||!IsWindowVisible(Window))return TRUE;
            wchar_t Title[256]{};GetWindowTextW(Window,Title,256);
            if(QString::fromWCharArray(Title).startsWith("HyperViewer")){Search->window_=Window;return FALSE;}
            return TRUE;
        },reinterpret_cast<LPARAM>(&State));
        return State.window_;
    };
    auto Present=[&](QtPluginViewerSurface* Surface){
        const auto Sequence=Surface->SendDocument({{"action","present"}});QVERIFY(Sequence.HasValue());
        QVERIFY(Wait([&]{return Surface->Details().commandSequence_>=Sequence.Value();}));
        QVERIFY(!Surface->Details().commandError_);
        const auto Pid=Surface->Details().host_.processId_;QVERIFY(Pid&&Pid!=GetCurrentProcessId());
        QVERIFY(Wait([&]{return FindViewer(Pid)!=nullptr;}));
    };
    Present(FirstSurface);Present(SecondSurface);
    FirstDialog.hide();SecondDialog.hide();
    // SetWindowPos와 SetCursorPos는 물리 좌표를 쓴다. 논리 화면을 반으로 나누면
    // 2배에서 뷰어의 최소 폭 때문에 두 창이 겹쳐 다른 창으로 클릭이 간다.
    RECT Work{};QVERIFY(SystemParametersInfoW(SPI_GETWORKAREA,0,&Work,0));
    const QRect Screen(Work.left,Work.top,Work.right-Work.left,Work.bottom-Work.top);
    const auto Scale=QGuiApplication::primaryScreen()->devicePixelRatio();
    const auto Width=std::max(400,Screen.width()/2-20);
    const auto Height=std::min(qRound(700*Scale),Screen.height()-20);
    QVERIFY(SetWindowPos(FindViewer(FirstSurface->Details().host_.processId_),HWND_TOP,
        Screen.left()+10,Screen.top()+10,Width,Height,SWP_SHOWWINDOW));
    QVERIFY(SetWindowPos(FindViewer(SecondSurface->Details().host_.processId_),HWND_TOP,
        Screen.left()+Screen.width()/2+10,Screen.top()+10,Width,Height,SWP_SHOWWINDOW));
    POINT Cursor{};
    if(!GetCursorPos(&Cursor)||!SetCursorPos(Cursor.x,Cursor.y))
        QSKIP("Interactive input desktop is unavailable to the test runner");
    auto FocusAndType=[&](QtPluginViewerSurface* Target,QtPluginViewerSurface* Other){
        const auto Pid=Target->Details().host_.processId_;
        const auto Viewer=FindViewer(Pid);QVERIFY(Viewer);
        RECT Bounds{};QVERIFY(GetWindowRect(Viewer,&Bounds));
        const POINT Click{Bounds.left+qRound(180*Scale),Bounds.top+qRound(240*Scale)};
        QTRY_VERIFY_WITH_TIMEOUT(GetAncestor(WindowFromPoint(Click),GA_ROOT)==Viewer,1500);
        QVERIFY(SetCursorPos(Click.x,Click.y));
        INPUT Mouse[2]{};Mouse[0].type=Mouse[1].type=INPUT_MOUSE;
        Mouse[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;Mouse[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
        QCOMPARE(SendInput(2,Mouse,sizeof(INPUT)),UINT(2));
        const auto Focused=Wait([&]{return GetForegroundWindow()==Viewer;});
        if(!Focused){
            wchar_t ForegroundTitle[256]{};DWORD ForegroundPid=0;
            const auto Foreground=GetForegroundWindow();GetWindowTextW(Foreground,ForegroundTitle,256);
            GetWindowThreadProcessId(Foreground,&ForegroundPid);
            qWarning().noquote()<<QString("F3 focus target=%1 pid=%2 bounds=%3,%4,%5,%6 hit=%7 foreground=%8 pid=%9 title=%10")
                .arg(quintptr(Viewer),0,16).arg(Pid).arg(Bounds.left).arg(Bounds.top).arg(Bounds.right).arg(Bounds.bottom)
                .arg(quintptr(WindowFromPoint(Click)),0,16).arg(quintptr(Foreground),0,16).arg(ForegroundPid)
                .arg(QString::fromWCharArray(ForegroundTitle));
        }
        QVERIFY(Focused);
        const auto Before=Target->Details().documentState_;
        const auto Id=Before["activeDocumentId"].toString();QVERIFY(!Id.isEmpty());
        const auto Revision=Doc(Before,Id)["revision"].toString();
        const auto OtherBefore=Other->Details().documentState_;
        const auto OtherId=OtherBefore["activeDocumentId"].toString();QVERIFY(!OtherId.isEmpty());
        const auto OtherRevision=Doc(OtherBefore,OtherId)["revision"].toString();
        INPUT Keys[2]{};Keys[0].type=Keys[1].type=INPUT_KEYBOARD;
        Keys[0].ki.wVk=Keys[1].ki.wVk='Z';Keys[1].ki.dwFlags=KEYEVENTF_KEYUP;
        QCOMPARE(SendInput(2,Keys,sizeof(INPUT)),UINT(2));
        QVERIFY2(Wait([&]{return Doc(Target->Details().documentState_,Id)["revision"].toString()!=Revision;},1500),
            "Active F3 window did not accept keyboard input promptly");
        QCOMPARE(Doc(Other->Details().documentState_,OtherId)["revision"].toString(),OtherRevision);
    };
    FocusAndType(FirstSurface,SecondSurface);
    FocusAndType(SecondSurface,FirstSurface);
    FocusAndType(FirstSurface,SecondSurface);
    FirstSurface->Close();SecondSurface->Close();
    QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void hcSurfaceBrokerSaveClipboardAndPerTabLeases_data(){
    QTest::addColumn<bool>("Direct");
    QTest::newRow("local-direct")<<true;QTest::newRow("materialized")<<false;
}
void hcSurfaceBrokerSaveClipboardAndPerTabLeases(){
    QFETCH(bool,Direct);
    QTemporaryDir Root;const auto Large=Root.filePath("large.txt");QByteArray Bytes(2*1024*1024,'x');Bytes.replace(0,3,"old");QVERIFY(Put(Large,Bytes));
    auto Live=std::make_shared<std::atomic<int>>(0);QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);Surface.setWindowTitle("F3 input verification");Surface.resize(1000,700);Surface.show();Surface.Open(Options(),Content(Large));
    auto* LoadingLabel=Surface.findChild<QLabel*>("viewerPreparationStatus");QVERIFY(LoadingLabel);
    auto* Loading=LoadingLabel->parentWidget();QVERIFY(Loading);QCoreApplication::processEvents();
    auto* Stack=qobject_cast<QStackedLayout*>(Surface.layout());QVERIFY(Stack);
    QCOMPARE(Stack->currentWidget(),Loading);QCOMPARE(Loading->geometry(),Surface.rect());
    auto* Anchor=Surface.findChild<QWidget*>("hc.wlx.native-parent");QVERIFY(Anchor);QVERIFY(Anchor->isHidden());
    QVERIFY2(Wait([&]{return Surface.IsReady()&&!Surface.Details().documentState_["documents"].toArray().isEmpty();},30000),Surface.Snapshot().error_?Surface.Snapshot().error_->code_.c_str():"document-not-ready");
    QCOMPARE(Stack->currentWidget(),Anchor);QVERIFY(Loading->isHidden());QVERIFY(Anchor->isVisible());
    auto Initial=Surface.Details().documentState_;auto Id=Initial["documents"].toArray()[0].toObject()["documentId"].toString();
    QCOMPARE(Initial["documents"].toArray().size(),1);QVERIFY(!Doc(Initial,Id)["sourceToken"].toString().isEmpty());
    QCOMPARE(Doc(Initial,Id)["displayName"].toString(),QFileInfo(Large).fileName());
    QVERIFY(Wait([&]{return Doc(Surface.Details().documentState_,Id)["lifecycle"].toString()=="ready";}));
    auto Send=[&](QJsonObject Request){auto Result=Surface.SendDocument(Request);if(!Result.HasValue())return false;const auto Sequence=Result.Value();return Wait([&]{return Surface.Details().commandSequence_>=Sequence;})&&!Surface.Details().commandError_;};
    QVERIFY(Send({{"action","text.replaceAll"},{"documentId",Id},{"text","old"},{"replacement","new"}}));QVERIFY(Send({{"action","save"},{"documentId",Id}}));
    Bytes.replace(0,3,"new");QVERIFY2(Wait([&]{const auto State=Doc(Surface.Details().documentState_,Id);return !State["dirty"].toBool()&&!State["saving"].toBool();}),qPrintable(QJsonDocument(Surface.Details().documentState_).toJson(QJsonDocument::Compact)+" viewerError="+QString::fromStdString(Surface.Snapshot().error_?Surface.Snapshot().error_->code_:std::string{}).toUtf8()));QCOMPARE(Read(Large),Bytes);
    // The SDK anchor stays local to the isolated host; the viewer is a top-level window there.
    QVERIFY(Send({{"action","present"}}));
    const auto HostPid=Surface.Details().host_.processId_;QVERIFY(HostPid&&HostPid!=GetCurrentProcessId());
    QVERIFY(Send({{"action","replaceText"},{"documentId",Id},{"text","clipboard text"}}));QVERIFY(Send({{"action","selectAll"},{"documentId",Id}}));
    QVERIFY(Send({{"action","clipboard"},{"documentId",Id},{"mode","copy"}}));QVERIFY(Wait([&]{return QApplication::clipboard()->text()=="clipboard text";}));
    QApplication::clipboard()->setText("pasted text");QVERIFY(Send({{"action","clipboard"},{"documentId",Id},{"mode","paste"}}));
    QVERIFY(Wait([&]{return Surface.Details().documentState_["clipboard"].toObject().isEmpty();}));
    QVERIFY(Send({{"action","save"},{"documentId",Id}}));QVERIFY(Wait([&]{return !Doc(Surface.Details().documentState_,Id)["dirty"].toBool()&&!Doc(Surface.Details().documentState_,Id)["saving"].toBool();}));QCOMPARE(Read(Large),QByteArray("pasted text"));
    const auto Pdf=Root.filePath("doc.pdf"),Image=Root.filePath("image.png");QVERIFY(QFile::copy(Fixture("basic.pdf"),Pdf));QVERIFY(QFile::copy(Fixture("alpha.png"),Image));
    auto ImageSource=Content(Image);QVERIFY(ImageSource);
    if(!Direct)ImageSource->entry_.locator_.kind_=LocatorKind::Archive;
    auto Added=Surface.OpenDocuments({{Content(Pdf),{}},{ImageSource,{}}});QVERIFY(Added.HasValue());
    QVERIFY(Wait([&]{return Surface.Details().documentState_["documents"].toArray().size()==3&&Surface.Details().documentState_["idle"].toBool();}));
    QCOMPARE(Live->load(),Direct?0:1);
    for(const auto& Item:Surface.Details().documentState_["documents"].toArray()) {
        const auto Record=Item.toObject();const auto View=Record["view"].toObject()["viewId"].toString();
        if(View=="pdf")QCOMPARE(Record["displayName"].toString(),QString("doc.pdf"));
        if(View=="image")QCOMPARE(Record["displayName"].toString(),QString("image.png"));
    }
    auto State=Surface.Details().documentState_;QString ImageId;for(const auto& Item:State["documents"].toArray())if(Item.toObject()["view"].toObject()["viewId"].toString()=="image")ImageId=Item.toObject()["documentId"].toString();
    QVERIFY(Send({{"action","clipboard"},{"documentId",ImageId},{"mode","copy"}}));QVERIFY(Wait([&]{return !QApplication::clipboard()->image().isNull();}));
    QVERIFY(Send({{"action","close"},{"documentId",ImageId},{"discard",true}}));QVERIFY(Wait([&]{return Live->load()==0;}));
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));QCOMPARE(Live->load(),0);
}
void pluginHostCrashAndTimeout_data(){QTest::addColumn<bool>("Hang");QTest::newRow("crash")<<false;QTest::newRow("timeout")<<true;}
void pluginHostCrashAndTimeout(){
    QFETCH(bool,Hang);QTemporaryDir Root;const auto Path=Root.filePath("crash.txt");QVERIFY(Put(Path,"crash test"));
    auto Live=std::make_shared<std::atomic<int>>(0);
    QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{
        auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
    QtPluginViewerSurface Surface(&Controller);QSignalSpy Failed(&Surface,&QtPluginViewerSurface::Failed);
    Surface.Open(Options(),Content(Path));
    QVERIFY(Wait([&]{return Surface.IsReady()&&Surface.Details().documentState_["idle"].toBool();},30000));
    const auto Pid=Surface.Details().host_.processId_;QVERIFY(Pid&&Pid!=GetCurrentProcessId());
    auto Process=OpenProcess(PROCESS_TERMINATE|SYNCHRONIZE|PROCESS_SUSPEND_RESUME,FALSE,Pid);QVERIFY(Process);auto Cleanup=qScopeGuard([&]{CloseHandle(Process);});
    if(Hang){using Fn=LONG(WINAPI*)(HANDLE);auto Suspend=reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtSuspendProcess"));QVERIFY(Suspend);QCOMPARE(Suspend(Process),LONG(0));}
    else QVERIFY(TerminateProcess(Process,0xe0000300));
    QElapsedTimer Timer;Timer.start();QVERIFY(Wait([&]{return !Failed.isEmpty();},16000));QVERIFY(Timer.elapsed()<17000);
    if(Hang&&WaitForSingleObject(Process,0)==WAIT_TIMEOUT)
        QVERIFY(TerminateProcess(Process,0xe0000301));
    QVERIFY(Wait([&]{return WaitForSingleObject(Process,0)==WAIT_OBJECT_0;},6000));
    Surface.Close();QVERIFY(Wait([&]{return Controller.IsIdle();}));
}
void sdkReplacementAndForcedParentExit(){
    QTemporaryDir Root;const auto Report=Root.filePath("parent.json");QProcess Parent;Parent.start(QCoreApplication::applicationFilePath(),{"--parent-probe",Report});
    QVERIFY(Wait([&]{return QFile::exists(Report);},20000));auto State=QJsonDocument::fromJson(Read(Report)).object();const auto Pid=State["hostPid"].toInt();QVERIFY(Pid);
    auto Helper=OpenProcess(SYNCHRONIZE,FALSE,Pid);QVERIFY(Helper);auto Cleanup=qScopeGuard([&]{CloseHandle(Helper);});
    Parent.kill();QVERIFY(Parent.waitForFinished(5000));QVERIFY(Wait([&]{return WaitForSingleObject(Helper,0)==WAIT_OBJECT_0;},5000));
    const auto RecoveryRoot=State["recoveryRoot"].toString(),Id=State["documentId"].toString();
    QVERIFY(QFile::exists(RecoveryRoot+"/"+Id+".json"));DocumentRecoveryStore Recovery(RecoveryRoot);QVERIFY(Recovery.Remove(Id.toStdString(),UINT64_MAX).HasValue());
}
void memoryByDocumentSizeAndTabCount(){
    QTemporaryDir Root;for(const auto& Scenario:QList<QPair<int,int>>{{16*1024,1},{256*1024,8},{1024*1024,4},{4*1024*1024,1}}){
        Native Dll;QVERIFY(Wait([&]{return Dll.Call({{"action","state"}}).contains("documents");}));
        for(int Index=0;Index<Scenario.second;++Index){const auto Path=Root.filePath(QString("text-%1-%2.txt").arg(Scenario.first).arg(Index));QByteArray Text;while(Text.size()<Scenario.first)Text+="measured text line 0123456789\r\n";Text.truncate(Scenario.first);QVERIFY(Put(Path,Text));QVERIFY(!Dll.Call({{"action","open"},{"path",Path}}).contains("error"));}
        QJsonObject State;QVERIFY(Wait([&]{State=Dll.Call({{"action","state"}});return State["idle"].toBool() || State.contains("error");},30000));QVERIFY2(!State.contains("error"),qPrintable(QJsonDocument(State).toJson(QJsonDocument::Compact)));
        const auto Private=State["memoryPrivateBytes"].toString().toULongLong();QVERIFY(Private>0&&Private<ViewerMemoryLimit);
        qInfo().noquote()<<QString("P3_MEMORY bytes=%1 tabs=%2 private=%3 peak_working_set=%4 limit=%5").arg(Scenario.first).arg(Scenario.second).arg(Private).arg(State["memoryPeakWorkingSetBytes"].toString()).arg(ViewerMemoryLimit);
    }
    for(const auto& Scenario:QList<QPair<QSize,int>>{{QSize(512,512),4},{QSize(2048,2048),1}}){
        Native Dll;QVERIFY(Wait([&]{return Dll.Call({{"action","state"}}).contains("documents");}));
        QImage Image(Scenario.first,QImage::Format_RGBA8888);Image.fill(QColor(150,80,170,180));
        for(int Index=0;Index<Scenario.second;++Index){const auto Path=Root.filePath(QString("image-%1-%2.png").arg(Image.width()).arg(Index));QVERIFY(Image.save(Path,"PNG"));QVERIFY(!Dll.Call({{"action","open"},{"path",Path}}).contains("error"));}
        QJsonObject State;QVERIFY(Wait([&]{State=Dll.Call({{"action","state"}});return State["idle"].toBool()||State.contains("error");},90000));QVERIFY2(!State.contains("error"),qPrintable(QJsonDocument(State).toJson(QJsonDocument::Compact)));
        const auto Peak=State["memoryPeakPrivateBytes"].toString().toULongLong();QVERIFY(Peak>0&&Peak<ViewerMemoryLimit);
        qInfo().noquote()<<QString("P3_MEMORY image=%1x%2 tabs=%3 private=%4 peak_private=%5 limit=%6").arg(Image.width()).arg(Image.height()).arg(Scenario.second).arg(State["memoryPrivateBytes"].toString()).arg(Peak).arg(ViewerMemoryLimit);
    }
}
};
int main(int Argc,char** Argv){
    for(int I=1;I<Argc;++I)if(QByteArray(Argv[I])=="--focus-peer"){
        WNDCLASSW Class{};Class.hInstance=GetModuleHandleW(nullptr);Class.lpszClassName=L"HC.DocumentFocusPeer";Class.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        Class.lpfnWndProc=[](HWND Window,UINT Message,WPARAM W,LPARAM L)->LRESULT{
            if(Message==WM_APP+117)return SetForegroundWindow(reinterpret_cast<HWND>(W));
            if(Message==WM_DESTROY){PostQuitMessage(0);return 0;}return DefWindowProcW(Window,Message,W,L);
        };
        if(!RegisterClassW(&Class))return 20;
        const auto Window=CreateWindowExW(0,Class.lpszClassName,L"Document focus peer",WS_OVERLAPPEDWINDOW,GetSystemMetrics(SM_CXSCREEN)-440,80,400,200,nullptr,nullptr,Class.hInstance,nullptr);
        if(!Window)return 21;ShowWindow(Window,SW_SHOWNOACTIVATE);std::cout<<quintptr(Window)<<std::endl;
        MSG Message{};while(GetMessageW(&Message,nullptr,0,0)>0){TranslateMessage(&Message);DispatchMessageW(&Message);}return 0;
    }
    // 플러그인 호스트가 받는 설정 경로는 QApplication의 명령줄에서 읽는다.
    QTemporaryDir Config;
    if (!Config.isValid()) return 1;
    QByteArray Directory = "--config-dir=" + Config.path().toLocal8Bit();
    std::vector<char*> Arguments(Argv, Argv + Argc);
    Arguments.insert(Arguments.begin() + 1, Directory.data());
    Arguments.push_back(nullptr);
    int Count = Argc + 1;
    QApplication App(Count, Arguments.data());
    App.setProperty("documentViewsConfigDir", Config.path());
    if(App.arguments().contains("--probe-dpr")){std::cout<<App.primaryScreen()->devicePixelRatio()<<std::endl;return 0;}
    if(App.arguments().contains("--parent-probe")){
        QTemporaryDir Root;const auto Path=Root.filePath("parent.txt");Put(Path,"parent");
        auto Live=std::make_shared<std::atomic<int>>(0);
        QtPluginViewerController Controller(nullptr,[Live]()->Result<std::shared_ptr<IMaterializer>>{
            auto Item=std::make_shared<Materializer>();Item->live_=Live;return std::shared_ptr<IMaterializer>(Item);});
        QtPluginViewerSurface Surface(&Controller);Surface.Open(Options(),Content(Path));
        if(!Wait([&]{return Surface.IsReady()&&Surface.Details().documentState_["idle"].toBool();},30000))return 2;
        auto State=Surface.Details().documentState_;
        const auto Id=State["activeDocumentId"].toString();if(Id.isEmpty())return 3;
        auto Send=[&](QJsonObject Request){const auto Result=Surface.SendDocument(Request);
            return Result.HasValue()&&Wait([&]{return Surface.Details().commandSequence_>=Result.Value();})
                &&!Surface.Details().commandError_;};
        if(!Send({{"action","replaceText"},{"documentId",Id},{"text","parent crash recovery"}})
            ||!Send({{"action","checkpoint"}}))return 4;
        State=Surface.Details().documentState_;
        if(!Wait([&]{return QFile::exists(State["recoveryRoot"].toString()+"/"+Id+".json");}))return 4;
        State["hostPid"]=int(Surface.Details().host_.processId_);State["documentId"]=Id;
        if(!Put(App.arguments().last(),QJsonDocument(State).toJson(QJsonDocument::Compact)))return 5;
        return App.exec();
    }
    DocumentP3Tests Tests;return QTest::qExec(&Tests,Argc,Argv);
}
#include "tstDocumentP3.moc"
