#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <QtTest>
#include "commonLibs/layout/productLayout.hpp"
#include <QFile>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QBuffer>
#include <QToolBar>
#include <QElapsedTimer>
#include <QProcess>
#include <QScreen>
#include <QScrollArea>
#include <QLabel>
#include "image/QImageView.h"
#include <iostream>
#include <Windows.h>
#include <fpdfview.h>
#include <fpdf_edit.h>
#include <fpdf_annot.h>
#include <fpdf_save.h>
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "UniqueLibs/document/imageResampler.hpp"
#include "UniqueLibs/document/documentRecoveryStore.hpp"
#include "UniqueLibs/document/archiveDraftDirectory.hpp"
#include "UniqueLibs/document/documentHostBroker.hpp"
#include "UniqueLibs/document/documentStorageAdapter.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/scratchSession.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "commonLibs/document/documentStateProgress.hpp"
#include "commonLibs/storage/progressReporting.hpp"
#include <Psapi.h>
#include <atomic>
#include <thread>
#include "pdf/QPDFView.h"
#include <QScrollBar>
void InitializeDocumentPdfium();
using namespace hc::document;
namespace {
bool Put(const QString& Path,const QByteArray& Bytes){QFile File(Path);return File.open(QIODevice::WriteOnly)&&File.write(Bytes)==Bytes.size();}
QByteArray Read(const QString& Path){QFile File(Path);return File.open(QIODevice::ReadOnly)?File.readAll():QByteArray{};}
QJsonObject Doc(const DocumentWorkspaceWidget& Workspace,const QString& Id){for(auto Item:Workspace.Snapshot()["documents"].toArray())if(Item.toObject()["documentId"]==Id)return Item.toObject();return {};}
bool Ready(const DocumentWorkspaceWidget& Workspace,const QString& Id){return Doc(Workspace,Id)["lifecycle"]=="ready";}
QByteArray PdfFixture(int Pages=2,double Height=400,bool PaintPage=false){
    InitializeDocumentPdfium();auto Document=FPDF_CreateNewDocument();
    for(int At=0;At<Pages;++At){auto Page=FPDFPage_New(Document,At,300,Height);FPDFPage_SetRotation(Page,At?2:0);
        if (PaintPage) {
            auto Background = FPDFPageObj_CreateNewRect(0, 0, 300, float(Height));
            FPDFPageObj_SetFillColor(Background, 210, 61, 37, 255);
            FPDFPath_SetDrawMode(Background, FPDF_FILLMODE_WINDING, false);
            FPDFPage_InsertObject(Page, Background);
            for (const auto Corner : {QPointF(0, 0), QPointF(280, Height - 20)}) {
                auto Marker = FPDFPageObj_CreateNewRect(float(Corner.x()), float(Corner.y()), 20, 20);
                FPDFPageObj_SetFillColor(Marker, 18, 170, 70, 255);
                FPDFPath_SetDrawMode(Marker, FPDF_FILLMODE_WINDING, false);
                FPDFPage_InsertObject(Page, Marker);
            }
        }
        auto Text=FPDFPageObj_NewTextObj(Document,"Helvetica",18);const unsigned short Message[]={'P','2',' ','s','e','a','r','c','h',0};
        FPDFText_SetText(Text,Message);FPDFPageObj_Transform(Text,1,0,0,1,30,250);FPDFPage_InsertObject(Page,Text);FPDFPage_GenerateContent(Page);FPDF_ClosePage(Page);}
    struct Writer:FPDF_FILEWRITE {QByteArray bytes_;static int Write(FPDF_FILEWRITE* Self,const void* Data,unsigned long Size){static_cast<Writer*>(Self)->bytes_.append(static_cast<const char*>(Data),Size);return 1;}} Writer;
    Writer.version=1;Writer.WriteBlock=Writer::Write;FPDF_SaveAsCopy(Document,&Writer,0);FPDF_CloseDocument(Document);return Writer.bytes_;
}
QImage ImageFixture(){QImage Image(24,18,QImage::Format_RGBA8888);for(int Y=0;Y<Image.height();++Y)for(int X=0;X<Image.width();++X)Image.setPixelColor(X,Y,QColor(X*10,Y*14,(X+Y)*6,(X+Y)%5?255:0));return Image;}
QByteArray Png(const QImage& Image){QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);Image.save(&Buffer,"PNG");return Bytes;}
QJsonObject Native(HWND Viewer,HMODULE Module,const QJsonObject& Request){using Call=BOOL(*)(HWND,const char*,UINT,char*,UINT*);auto Fn=reinterpret_cast<Call>(GetProcAddress(Module,"HC_DocumentCommand"));auto Input=QJsonDocument(Request).toJson(QJsonDocument::Compact);QByteArray Output(768*1024,Qt::Uninitialized);UINT Size=Output.size();if(!Fn||!Fn(Viewer,Input.data(),Input.size(),Output.data(),&Size))return {{"error","not-ready"}};Output.resize(Size);return QJsonDocument::fromJson(Output).object();}
}
// The bytes of a save as the helper hands them out, without holding them.
QByteArray SavedBytes(qint64 Offset, qint64 Count) {
    QByteArray Bytes(Count, Qt::Uninitialized);
    for (qint64 At = 0; At < Count; ++At) { const auto Position = Offset + At; Bytes[At] = Position % 80 == 79 ? '\n' : char('a' + (Position / 80 + Position) % 26); }
    return Bytes;
}
QJsonObject PreparedSave(const QString& Source, QChar Save, qint64 Length) {
    hc::crypto::Sha256 Hash;
    for (qint64 At = 0; At < Length; At += 1 << 20) Hash.AddData(SavedBytes(At, std::min<qint64>(1 << 20, Length - At)));
    return {{"sourceToken", Source}, {"saveToken", QString(32, Save)}, {"documentId", "doc"}, {"revision", "2"},
        {"byteLength", QString::number(Length)}, {"sha256", QString::fromLatin1(Hash.Result().toHex())}};
}
DocumentHostBroker::SaveReader SaveChunks(qint64 Length, std::function<void(qint64)> Observe = {}) {
    return [=](qint64 Offset, int Count) -> hc::storage::Result<QJsonObject> {
        if (Observe) Observe(Offset);
        const auto Bytes = SavedBytes(Offset, std::min<qint64>(Count, Length - Offset));
        return QJsonObject{{"bytes", QString::fromLatin1(Bytes.toBase64())}, {"offset", QString::number(Offset)}, {"eof", Offset + Bytes.size() == Length}};
    };
}
QStringList SaveFiles(const QString& Folder) { return QDir(Folder).entryList({".hc-*"}, QDir::Files | QDir::Hidden | QDir::System); }
quint64 PrivateBytes() {
    PROCESS_MEMORY_COUNTERS_EX Memory{}; Memory.cb = sizeof(Memory);
    K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory), sizeof(Memory)); return Memory.PrivateUsage;
}
class DocumentP2Tests final:public QObject {
Q_OBJECT
private slots:
void hostSaveStream_data() {
    QTest::addColumn<bool>("Archive"); QTest::addColumn<bool>("File");
    QTest::newRow("original through memory") << false << false; QTest::newRow("original through a file") << false << true;
    QTest::newRow("archive entry through memory") << true << false; QTest::newRow("archive entry through a file") << true << true;
}
void hostSaveStream() {
    using namespace hc::storage;
    QFETCH(bool, Archive); QFETCH(bool, File);
    QTemporaryDir Root; const auto Path = Root.filePath("source.txt"); QVERIFY(Put(Path, "original"));
    auto Input = ReadDocumentFile(Path); QVERIFY(Input.HasValue());
    const qint64 Length = 700 * 1024 + 3, Limit = File ? 0 : DocumentHostBroker::InMemorySaveLimit;
    DocumentHostBroker Broker; QString Published;
    auto Source = Input.Value().source_; if (Archive) Source.locator_.kind_ = LocatorKind::Archive;
    const auto Bind = [&] {
        return Archive ? Broker.Bind(Source, {}, {}, Input.Value().hash_, [&](const std::string& Draft, OperationContext) -> Result<Unit> { Published = QString::fromStdString(Draft); return Unit{}; })
            : Broker.Bind(Source, MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local)), {}, Input.Value().hash_);
    };
    const auto Token = Bind(); QVERIFY(!Token.isEmpty());
    // Received data lies in the folder of the original, or with the drafts of archive entries.
    const auto Folder = Archive ? ArchiveDraftRoot() : Root.path();
    QStringList During;
    auto Saved = Broker.CommitStream(PreparedSave(Token, 'a', Length), SaveChunks(Length, [&](qint64 Offset) { if (Offset) During = SaveFiles(Folder); }), {}, Limit);
    QVERIFY2(Saved["committed"].toBool(), qPrintable(Saved["error"].toString()));
    QCOMPARE(During.size(), File ? 1 : 0); QVERIFY(SaveFiles(Folder).isEmpty());
    QCOMPARE(Saved["documentId"].toString(), QString("doc")); QCOMPARE(Saved["revision"].toString(), QString("2"));
    if (Archive) {
        QCOMPARE(Read(Path), QByteArray("original")); QVERIFY(Saved["archivePending"].toBool());
        QCOMPARE(Read(Saved["draftPath"].toString()), SavedBytes(0, Length));
        QVERIFY(Broker.CommitArchive(Token, false)["committed"].toBool()); QCOMPARE(Published, Saved["draftPath"].toString());
        // Bytes equal to the entry in the archive need no update.
        const auto Original = Read(Path); hc::crypto::Sha256 Hash; Hash.AddData(Original);
        const QJsonObject Same{{"sourceToken", Token}, {"saveToken", QString(32, 'e')}, {"byteLength", QString::number(Original.size())}, {"sha256", QString::fromLatin1(Hash.Result().toHex())}};
        Saved = Broker.CommitStream(Same, [&](qint64, int) -> Result<QJsonObject> { return QJsonObject{{"bytes", QString::fromLatin1(Original.toBase64())}, {"offset", "0"}, {"eof", true}}; }, {}, Limit);
        QVERIFY(Saved["committed"].toBool()); QVERIFY(!Saved["archivePending"].toBool());
        return;
    }
    QCOMPARE(Read(Path), SavedBytes(0, Length));
    QVERIFY(!Broker.CommitStream(PreparedSave(Token, 'a', Length), SaveChunks(Length), {}, Limit)["committed"].toBool());
    // The next save expects the bytes just written.
    Saved = Broker.CommitStream(PreparedSave(Token, 'b', Length - 100), SaveChunks(Length - 100), {}, Limit);
    QVERIFY2(Saved["committed"].toBool(), qPrintable(Saved["error"].toString())); QCOMPARE(Read(Path), SavedBytes(0, Length - 100));
    // Another program changes the original while the data arrives.
    Saved = Broker.CommitStream(PreparedSave(Token, 'c', Length), SaveChunks(Length, [&](qint64 Offset) { if (Offset) Put(Path, "external"); }), {}, Limit);
    QVERIFY(!Saved["committed"].toBool()); QCOMPARE(Saved["error"].toString(), QString("document-external-content-change"));
    QCOMPARE(Saved["errorCategory"].toInt(), int(ErrorCategory::StaleRevision));
    QCOMPARE(Read(Path), QByteArray("external")); QVERIFY(SaveFiles(Root.path()).isEmpty());
}
void hostSaveStreamChoosesVolumeWithRoom_data() {
    // The destination's volume holds the received bytes and the writer's copy.
    QTest::addColumn<qint64>("Destination"); QTest::addColumn<qint64>("Scratch"); QTest::addColumn<bool>("Beside");
    const qint64 Twice = 2 * 700 * 1024, Large = Twice * 100;
    QTest::newRow("room for both") << Twice << Large << true;
    QTest::newRow("room for one") << Twice - 2 << Large << false;
    QTest::newRow("no room anywhere") << qint64(0) << qint64(0) << true;
    QTest::newRow("unknown") << qint64(-1) << Large << true;
}
void hostSaveStreamChoosesVolumeWithRoom() {
    using namespace hc::storage;
    QFETCH(qint64, Destination); QFETCH(qint64, Scratch); QFETCH(bool, Beside);
    QTemporaryDir Root; const auto Path = Root.filePath("source.txt"); QVERIFY(Put(Path, "original"));
    auto Input = ReadDocumentFile(Path); QVERIFY(Input.HasValue());
    const qint64 Length = 700 * 1024; const auto Temporary = hc::scratch::Session::Current().Folder("document-save");
    DocumentHostBroker Broker([&](const QString& Folder) { return QDir(Folder) == QDir(Temporary) ? Scratch : Destination; });
    const auto Token = Broker.Bind(Input.Value().source_, MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local)), {}, Input.Value().hash_);
    qsizetype InRoot = 0, InTemporary = 0;
    const auto Saved = Broker.CommitStream(PreparedSave(Token, 'a', Length), SaveChunks(Length, [&](qint64 Offset) {
        if (Offset) { InRoot = SaveFiles(Root.path()).size(); InTemporary = SaveFiles(Temporary).size(); }
    }), {}, 0);
    QVERIFY2(Saved["committed"].toBool(), qPrintable(Saved["error"].toString())); QCOMPARE(Read(Path), SavedBytes(0, Length));
    QCOMPARE(InRoot, Beside ? 1 : 0); QCOMPARE(InTemporary, Beside ? 0 : 1);
    QVERIFY(SaveFiles(Root.path()).isEmpty()); QVERIFY(SaveFiles(Temporary).isEmpty());
}
void hostSaveStreamRejectsDamage() {
    using namespace hc::storage;
    QTemporaryDir Root; const auto Path = Root.filePath("source.txt"); QVERIFY(Put(Path, "original"));
    auto Input = ReadDocumentFile(Path); QVERIFY(Input.HasValue());
    DocumentHostBroker Broker;
    const auto Token = Broker.Bind(Input.Value().source_, MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local)), {}, Input.Value().hash_);
    const qint64 Length = 700 * 1024; QChar Save = 'a';
    const auto Refuses = [&](const char* Code, const DocumentHostBroker::SaveReader& Reader, QJsonObject Changes = {}, OperationContext Context = {}) {
        for (const qint64 Limit : {qint64(0), DocumentHostBroker::InMemorySaveLimit}) {
            auto Prepared = PreparedSave(Token, Save, Length); Save = QChar(Save.unicode() + 1);
            for (auto At = Changes.begin(); At != Changes.end(); ++At) Prepared[At.key()] = At.value();
            const auto Saved = Broker.CommitStream(Prepared, Reader, Context, Limit);
            if (Saved["committed"].toBool() || Saved["error"].toString() != Code) { qWarning() << Code << Limit << Saved; return false; }
            if (Read(Path) != "original" || !SaveFiles(Root.path()).isEmpty()) return false;
        }
        return true;
    };
    const auto Change = [&](const char* Key, QJsonValue Value) -> DocumentHostBroker::SaveReader {
        return [=, Reader = SaveChunks(Length)](qint64 Offset, int Count) { auto Reply = Reader(Offset, Count); if (Offset) Reply.Value()[Key] = Value; return Reply; };
    };
    QVERIFY(Refuses("document-save-stream-corrupt", Change("bytes", "***")));
    QVERIFY(Refuses("document-save-stream-corrupt", Change("bytes", "")));
    QVERIFY(Refuses("document-save-stream-corrupt", Change("offset", "1")));
    QVERIFY(Refuses("document-save-stream-corrupt", Change("eof", true)));
    QVERIFY(Refuses("document-save-stream-chunk", Change("bytes", QString(400 * 1024, 'A'))));
    QVERIFY(Refuses("host-exited", [Reader = SaveChunks(Length)](qint64 Offset, int Count) -> Result<QJsonObject> { return Offset ? Result<QJsonObject>(Error{ErrorCategory::Unavailable, "host-exited"}) : Reader(Offset, Count); }));
    QVERIFY(Refuses("document-save-checksum", SaveChunks(Length), {{"sha256", QString(64, '0')}}));
    QVERIFY(Refuses("document-save-stream-length", SaveChunks(Length), {{"byteLength", "many"}}));
    QVERIFY(Refuses("document-stale-source-or-save-token", SaveChunks(Length), {{"sourceToken", QString(32, 'x')}}));
    std::stop_source Stop; OperationContext Cancelled; Cancelled.stopToken_ = Stop.get_token();
    QVERIFY(Refuses("cancelled", SaveChunks(Length, [&](qint64 Offset) { if (Offset) Stop.request_stop(); }), {}, Cancelled));
    // A file that no longer holds the received bytes is not published.
    DocumentSaveFile File({Root.path()}); QVERIFY(File.IsOpen()); QVERIFY(File.Append(SavedBytes(0, Length)));
    { const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(File.Path().utf16()), FILE_WRITE_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
      QVERIFY(Handle == INVALID_HANDLE_VALUE); } // and no other program can write it
    const auto Saved = Broker.CommitFile(PreparedSave(Token, 'z', Length), File); QVERIFY2(Saved["committed"].toBool(), qPrintable(Saved["error"].toString()));
    QCOMPARE(Read(Path), SavedBytes(0, Length));
}
void hostSaveMemory_data() { QTest::addColumn<bool>("Archive"); QTest::newRow("original") << false; QTest::newRow("archive entry") << true; }
void hostSaveMemory() {
    using namespace hc::storage;
    if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("Set HC_LARGE_TEXT_TESTS=1 to measure.");
    QFETCH(bool, Archive);
    QTemporaryDir Root; const auto Path = Root.filePath("source.txt"); QVERIFY(Put(Path, "original"));
    auto Input = ReadDocumentFile(Path); QVERIFY(Input.HasValue());
    auto Source = Input.Value().source_; if (Archive) Source.locator_.kind_ = LocatorKind::Archive;
    DocumentHostBroker Broker;
    const auto Token = Archive ? Broker.Bind(Source, {}, {}, Input.Value().hash_, [](const std::string&, OperationContext) -> Result<Unit> { return Unit{}; })
        : Broker.Bind(Source, MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local)), {}, Input.Value().hash_);
    // The first save loads libraries and creates lasting objects.
    QVERIFY(Broker.CommitStream(PreparedSave(Token, 'a', 20 * 1024 * 1024), SaveChunks(20 * 1024 * 1024))["committed"].toBool());
    const qint64 Length = 1024LL * 1024 * 1024 + 5; const auto Prepared = PreparedSave(Token, 'b', Length);
    const auto Base = PrivateBytes(); std::atomic<quint64> Peak = Base; std::atomic<bool> Stop = false;
    std::thread Sampler([&] { while (!Stop) { Peak = std::max<quint64>(Peak, PrivateBytes()); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } });
    QElapsedTimer Timer; Timer.start();
    const auto Saved = Broker.CommitStream(Prepared, SaveChunks(Length)); const auto Elapsed = Timer.elapsed();
    Stop = true; Sampler.join(); const auto After = PrivateBytes();
    const auto Mib = [&](quint64 Value) { return (double(Value) - double(Base)) / (1024 * 1024); };
    qInfo("%lld bytes in %lld ms: private memory peak %+.1f MiB, afterwards %+.1f MiB", Length, Elapsed, Mib(Peak), Mib(After));
    QVERIFY2(Saved["committed"].toBool(), qPrintable(Saved["error"].toString()));
    QCOMPARE(QFileInfo(Archive ? Saved["draftPath"].toString() : Path).size(), Length);
    QVERIFY(Mib(Peak) < 32); QVERIFY(Mib(After) < 4);
    if (Archive) QVERIFY(Broker.CommitArchive(Token, true)["committed"].toBool());
}
void hostWaitsForProgressAndAnswers() {
    using namespace std::chrono_literals;
    const auto State = [](int Bytes, QJsonObject More = {}) {
        QJsonObject Document{{"documentId", "a"}, {"loading", true}, {"preparation", QJsonObject{{"bytesDone", Bytes}}}};
        for (auto At = More.begin(); At != More.end(); ++At) Document[At.key()] = At.value();
        return QJsonObject{{"documents", QJsonArray{Document}}};
    };
    // Fields of a newer helper are optional.
    QVERIFY(!AwaitingUser({})); QVERIFY(!AwaitingUser(State(0)));
    QVERIFY(AwaitingUser({{"awaitingUser", true}})); QVERIFY(AwaitingUser(State(0, {{"awaitingUser", true}})));
    DocumentProgressWatch Watch(150ms);
    for (int I = 0; I < 6; ++I) { QTest::qSleep(50); QVERIFY(!Watch.Stalled(State(I))); }
    for (int I = 0; I < 6; ++I) { QTest::qSleep(50); QVERIFY(!Watch.Stalled(State(5, {{"awaitingUser", true}}))); }
    for (int I = 0; I < 6; ++I) { QTest::qSleep(50); QVERIFY(!Watch.Stalled(State(5), {{"bytes", I}})); }
    // Time that the helper took to answer has its own limit.
    for (int I = 0; I < 6; ++I) { QTest::qSleep(50); QVERIFY(!Watch.Stalled(State(5), {{"bytes", 5}}, 50ms)); }
    QElapsedTimer Timer; Timer.start();
    while (!Watch.Stalled(State(5), {{"bytes", 5}}) && Timer.elapsed() < 5000) QTest::qSleep(5);
    QVERIFY(Timer.elapsed() < 1000);
    // Reports of a storage operation restart its limit; a hung one ends.
    int Observed = 0;
    hc::storage::OperationContext Context; Context.progress_ = [&](quint64) { ++Observed; };
    Context.progressClock_ = std::make_shared<hc::storage::ProgressClock>(150ms); Context = hc::storage::AdvanceOnProgress(Context);
    for (int I = 0; I < 4; ++I) { QTest::qSleep(50); Context.progress_(I); QTest::qSleep(50); Context.reportProgress_({}); QVERIFY(!Context.Check({"test"})); }
    QCOMPARE(Observed, 4); QTest::qSleep(200); QVERIFY(Context.Check({"test"}));
}
void repeatedPdfSearchTracksDocumentAndTerm() {
    QPDFView View;
    QVERIFY(View.LoadContent(PdfFixture(200), "search.pdf"));
    View.searchText("search");
    QCOMPARE(View.totalSearchResultCount(), 200);
    QElapsedTimer Clock; Clock.start();
    for (int I = 0; I < 20; ++I) View.searchNext();
    qInfo() << "200-page cached next, average ms" << Clock.nsecsElapsed() / 20e6;
    QCOMPARE(View.currentPage(), 20);
    View.searchPrev(); QCOMPARE(View.currentPage(), 19);
    View.searchText("P2"); QCOMPARE(View.totalSearchResultCount(), 200);
    QVERIFY(View.LoadContent(PdfFixture(2), "other.pdf"));
    View.searchText("P2"); QCOMPARE(View.totalSearchResultCount(), 2);
}
void continuousPdfBeyondWidgetLimitReachesLastPage(){
    QPDFView View;View.resize(800,600);View.setSidebarPosition(QPDFView::SidebarHidden);
    QVERIFY(View.LoadContent(PdfFixture(1800,14400),"very-tall.pdf"));
    View.setViewMode(QPDFView::ContinuousScroll);View.setZoomMode(QPDFView::CustomZoom);View.setZoomLevel(100);
    View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));
    View.goToPage(1799);QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),15000);QCOMPARE(View.currentPage(),1799);
    auto* Scroll=View.findChild<QScrollArea*>();QVERIFY(Scroll);QVERIFY(Scroll->widget()->height()<=QWIDGETSIZE_MAX);
    // A grabbed image uses device pixels; the viewport rectangle is logical.
    QTRY_VERIFY(([&]{const auto Frame=Scroll->viewport()->grab().toImage();return !Frame.isNull()&&Frame.pixelColor(Frame.rect().center()).lightness()>230;})());
    Scroll->verticalScrollBar()->setValue(0);QTRY_COMPARE(View.currentPage(),0);
    Scroll->verticalScrollBar()->setValue(Scroll->verticalScrollBar()->maximum());QTRY_COMPARE(View.currentPage(),1799);
    View.goToPage(900);QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),15000);QCOMPARE(View.currentPage(),900);
}

void continuousPdfShowsLastPageWithoutWholeBookBitmap(){
    QPDFView View;View.resize(800,600);View.setSidebarPosition(QPDFView::SidebarHidden);
    QVERIFY(View.LoadContent(PdfFixture(120),"many.pdf"));
    View.setViewMode(QPDFView::ContinuousScroll);View.setZoomMode(QPDFView::FitWidth);
    View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));QTRY_VERIFY(!View.IsRendering());
    auto* Scroll=View.findChild<QScrollArea*>();QVERIFY(Scroll);QVERIFY(Scroll->verticalScrollBar()->maximum()>0);
    View.goToPage(119);QTRY_VERIFY(!View.IsRendering());QCOMPARE(View.currentPage(),119);
    const auto Frame=Scroll->viewport()->grab().toImage();QVERIFY(!Frame.isNull());
    const auto Color=Frame.pixelColor(Frame.width()/2,Frame.height()/2);
    QVERIFY2(Color.red()>230 && Color.green()>230 && Color.blue()>230,"last PDF page must be visible");
    // View rotation re-lays out every page but leaves the document untouched.
    View.setViewRotation(90);QTRY_VERIFY(!View.IsRendering());
    QCOMPARE(View.viewRotation(),90);QVERIFY(!View.isModified());QCOMPARE(View.currentPage(),119);
    View.setViewMode(QPDFView::SinglePage);QTRY_VERIFY(!View.IsRendering());
    QCOMPARE(View.currentPage(),119);
    // Turning the stored page stays an edit.
    View.RotateCurrentPage(QPDFView::Rotate90);QTRY_VERIFY(!View.IsRendering());
    QVERIFY(View.isModified());QCOMPARE(View.currentPageRotation(),QPDFView::Rotate90);QCOMPARE(View.viewRotation(),90);
}
void pdfThumbnailsFitAndCenter(){
    QPDFView View;
    View.resize(900, 650);
    View.setSidebarPosition(QPDFView::SidebarLeft);
    QVERIFY(View.LoadContent(PdfFixture(12, 400, true), "thumbnails.pdf"));
    View.show();
    QVERIFY(QTest::qWaitForWindowExposed(&View));

    auto* List = View.findChild<QListWidget*>("pdfThumbnails");
    auto* Splitter = View.findChild<QSplitter*>();
    QVERIFY(List && Splitter);
    Splitter->setSizes({220, 680});
    auto* Viewport = List->viewport();
    const qreal Dpr = Viewport->devicePixelRatioF();
    const auto Fits = [&](int Page, bool Landscape) {
        const auto Pixmap = Viewport->grab();
        const auto Frame = Pixmap.toImage();
        const auto Row = List->visualItemRect(List->item(Page));
        const QRect Pixels = QRectF(Row.x() * Dpr, Row.y() * Dpr, Row.width() * Dpr, Row.height() * Dpr)
            .toAlignedRect().intersected(Frame.rect());
        QRect Bounds;
        QRect Corners;
        for (int Y = Pixels.top(); Y <= Pixels.bottom(); ++Y) {
            for (int X = Pixels.left(); X <= Pixels.right(); ++X) {
                const auto Color = Frame.pixelColor(X, Y);
                if (Color.red() > 195 && Color.green() < 75 && Color.blue() < 50)
                    Bounds |= QRect(X, Y, 1, 1);
                if (Color.red() < 35 && Color.green() > 150 && Color.blue() < 90)
                    Corners |= QRect(X, Y, 1, 1);
            }
        }
        const qreal Ratio = Landscape ? 4.0 / 3 : 3.0 / 4;
        return Bounds.width() >= 75 * Dpr
            && qAbs(Bounds.width() - Ratio * Bounds.height()) <= 3 * Dpr
            && qAbs(Bounds.center().x() - Frame.rect().center().x()) <= 2 * Dpr
            && qAbs(Corners.width() - Bounds.width()) <= 3 * Dpr
            && qAbs(Corners.height() - Bounds.height()) <= 3 * Dpr;
    };

    QTRY_VERIFY(Fits(0, false));
    QTest::mouseClick(Viewport, Qt::LeftButton, Qt::NoModifier, List->visualItemRect(List->item(1)).center());
    QTRY_COMPARE(View.currentPage(), 1);
    QTest::keyClick(List, Qt::Key_Up);
    QTRY_COMPARE(View.currentPage(), 0);

    View.setViewRotation(90);
    QTRY_VERIFY(Fits(0, true));
    const int WideWidth = Viewport->width();
    Splitter->setSizes({120, 780});
    QTRY_VERIFY(Viewport->width() < WideWidth);
    QTRY_VERIFY(Fits(0, true));
    View.goToPage(11);
    QTRY_COMPARE(List->currentRow(), 11);
    QTRY_VERIFY(Fits(11, true));
}

void imageFitTracksViewportAfterHiddenLoad(){
    QImageView View; View.resize(900,650);
    QImage Source(320,200,QImage::Format_RGB32); Source.fill(Qt::blue);
    View.LoadContent(Source,"fit.png",false);
    View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    auto* Scroll=View.findChild<QScrollArea*>("canvasScrollArea"); QVERIFY(Scroll);
    auto* Label=qobject_cast<QLabel*>(Scroll->widget()); QVERIFY(Label);
    const auto Fits=[&]{return Label->pixmap().deviceIndependentSize().toSize()==Source.size().scaled(Scroll->viewport()->size(),Qt::KeepAspectRatio);};
    QTRY_VERIFY_WITH_TIMEOUT(Fits(),10000);
    QTest::qWait(500); // Let the initial asynchronous render settle.
    const auto Outer=View.size();
    Scroll->viewport()->setFixedSize(300,240);
    QTRY_VERIFY_WITH_TIMEOUT(Fits(),3000);
    QCOMPARE(View.size(),Outer);
    Scroll->viewport()->setFixedSize(700,500);
    QTRY_VERIFY_WITH_TIMEOUT(Fits(),3000);
    View.setZoomLevel(50);
    QTRY_COMPARE(Label->pixmap().size(),QSize(160,100));
    Scroll->viewport()->setFixedSize(400,300);
    QTest::qWait(100);
    QCOMPARE(Label->pixmap().size(),QSize(160,100));
}
void initTestCase(){if(qEnvironmentVariableIsSet("HC_DOCUMENT_EXPECT_DPR"))QVERIFY(std::abs(QApplication::primaryScreen()->devicePixelRatio()-qEnvironmentVariable("HC_DOCUMENT_EXPECT_DPR").toDouble())<.02);}
void codecsPreserveScalarBomAndMixedEol(){
    const auto Text=QString("한글 A\u00a0B\u2028C\u2029D\r\nLF\nCR\rEND");
    for(const auto& Encoding:QStringList{"UTF-8","UTF-16LE","UTF-16BE","CP949"}) {
        const auto Value=Encoding=="CP949"?QString("한글\r\nLF\n"):Text;
        for(bool Bom:{false,true}) {
            auto Encoded=EncodeDocumentText(Value,Encoding,Bom);QVERIFY(Encoded.HasValue());
            auto Decoded=DecodeDocumentText(Encoded.Value(),Encoding);QVERIFY(Decoded.HasValue());QCOMPARE(Decoded.Value().text_,Value);
            auto Again=EncodeDocumentText(Decoded.Value().text_,Encoding,Bom);QVERIFY(Again.HasValue());QCOMPARE(Again.Value(),Encoded.Value());
            const auto Snapshot = MakeDocumentTextSnapshot(Decoded.Value().text_.toUtf8().toStdString(), Encoding, Bom);
            QCOMPARE(QByteArray::fromStdString(Snapshot.SerializedBytes()), Encoded.Value());
        }
    }
    QVERIFY(!EncodeDocumentText(QString::fromUcs4(U"한글🙂"),"CP949",false).HasValue());
    QVERIFY(!DecodeDocumentText(QByteArray("\xff\xfe\x00",3),"UTF-16LE").HasValue());
    QVERIFY(!DecodeDocumentText(QByteArray("\xc0\xaf",2),"UTF-8").HasValue());
}
void largeTextAndCancellation(){
    QTemporaryDir Root;const auto Path=Root.filePath("large.txt");QByteArray Bytes(2*1024*1024,'x');Bytes.append("\r\n한글");QVERIFY(Put(Path,Bytes));
    auto Input=ReadDocumentFile(Path);QVERIFY(Input.HasValue());QCOMPARE(Input.Value().viewId_,QString("text"));QVERIFY(Input.Value().text_.size()>256*1024);
    std::stop_source Stop;Stop.request_stop();hc::storage::OperationContext Context;Context.stopToken_=Stop.get_token();
    QVERIFY(!ReadDocumentFile(Path,Context).HasValue());QCOMPARE(Read(Path),Bytes);
    DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));auto Id=Workspace.Handle({{"action","open"},{"path",Path}})["documentId"].toString();
    Workspace.Handle({{"action","cancel"},{"documentId",Id}});Workspace.Handle({{"action","close"},{"documentId",Id},{"discard",true}});
    QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);QVERIFY(Workspace.Snapshot()["documents"].toArray().isEmpty());
}
void filterKernelsLinearLightAlphaAndTiles(){
    auto Filters=ImageFilterRegistry::Filters();QCOMPARE(Filters.size(),std::size_t(9));
    QVERIFY(!ImageFilterRegistry::Register(Filters.front()));
    for(const auto& Filter:Filters){QVERIFY(Filter.kernel_(0)>0);QCOMPARE(Filter.kernel_(Filter.support_+1),0.0);}
    QVERIFY(Filters[1].kernel_(1.5)<0);QCOMPARE(ImageFilterRegistry::Resolve("auto",QTransform::fromScale(.5,.25)).id_,QString("ewaRobidoux"));
    QImage BW(2,1,QImage::Format_RGBA8888);BW.setPixelColor(0,0,Qt::black);BW.setPixelColor(1,0,Qt::white);
    ImageRenderRequest Average{BW,QSize(1,1),QTransform::fromScale(.5,1),"bilinear"};
    auto Result=ResampleImage(Average);QVERIFY(Result.error_.isEmpty());auto Grey=Result.image_.pixelColor(0,0).red();QVERIFY(Grey>=187&&Grey<=189);
    BW.setPixelColor(0,0,QColor(255,0,0,0));BW.setPixelColor(1,0,QColor(0,0,255,255));
    Average.source_=BW;Result=ResampleImage(Average);QCOMPARE(Result.image_.pixelColor(0,0).red(),0);QVERIFY(Result.image_.pixelColor(0,0).blue()>250);
    auto Source=ImageFixture();
    for(const auto& Filter:Filters) {
        ImageRenderRequest Request{Source,QSize(17,13),QTransform::fromScale(17./24,13./18),Filter.id_};
        auto Full=ResampleImage(Request);QVERIFY2(Full.error_.isEmpty(),qPrintable(Full.error_));
        Request.tile_=QRect(0,0,8,13);auto Left=ResampleImage(Request);Request.tile_=QRect(8,0,9,13);auto Right=ResampleImage(Request);
        for(int Y=0;Y<13;++Y)for(int X=0;X<17;++X)QCOMPARE(Full.image_.pixelColor(X,Y),X<8?Left.image_.pixelColor(X,Y):Right.image_.pixelColor(X-8,Y));
        QImage Solid(1,7,QImage::Format_RGBA8888);Solid.fill(QColor(45,110,220,128));Request={Solid,QSize(5,3),QTransform::fromScale(5,3./7),Filter.id_};
        auto One=ResampleImage(Request);QVERIFY(One.error_.isEmpty());QVERIFY(std::abs(One.image_.pixelColor(4,2).green()-110)<=1);
    }
    std::stop_source Stop;Stop.request_stop();Average.stop_=Stop.get_token();QCOMPARE(ResampleImage(Average).error_,QString("image-render-cancelled"));
    Average.stop_={};Average.sourceToOutput_=QTransform::fromScale(0,1);QCOMPARE(ResampleImage(Average).error_,QString("image-render-singular-transform"));
}
void standaloneLargePdf() {
    QTemporaryDir Root;
    auto Bytes = PdfFixture();
    const auto Offset = Bytes.lastIndexOf("startxref");
    QVERIFY(Offset > 0);
    // Padding after the xref table leaves every PDF object offset valid.
    Bytes.insert(Offset, QByteArray(65 * 1024 * 1024, ' '));
    const auto Path = Root.filePath("large.pdf");
    QVERIFY(Put(Path, Bytes));
    Bytes.clear();
    const auto Share = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
    const bool Smb = Path.mid(1, 2) == ":/" && QFileInfo::exists(Share);
    qInfo() << "Large PDF opened over SMB:" << Smb;
    DocumentWorkspaceWidget Window(Root.filePath("recovery"));
    Window.show();
    const auto Id = Window.Handle({{"action", "open"}, {"path", Smb ? Share : Path}})["documentId"].toString();
    QTRY_VERIFY_WITH_TIMEOUT(Ready(Window, Id), 30000);
    QCOMPARE(Doc(Window, Id)["view"].toObject()["viewId"].toString(), QString("pdf"));
    const auto Copy = Root.filePath("copy.pdf");
    Window.Handle({{"action", "saveAs"}, {"documentId", Id}, {"path", Copy}});
    QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle() && QFileInfo(Copy).size() == QFileInfo(Path).size(), 30000);
    QCOMPARE(Doc(Window, Id)["path"].toString(), Copy);
    Window.Handle({{"action", "pdf.rotate"}, {"documentId", Id}, {"angle", 90}});
    QTRY_VERIFY(Doc(Window, Id)["dirty"].toBool());
    Window.Handle({{"action", "save"}, {"documentId", Id}});
    QTRY_VERIFY_WITH_TIMEOUT(!Doc(Window, Id)["dirty"].toBool(), 30000);
    const auto Saved = Read(Copy);
    auto Document = FPDF_LoadMemDocument64(Saved.constData(), Saved.size(), nullptr);
    QVERIFY(Document);
    auto Page = FPDF_LoadPage(Document, 0);
    QVERIFY(Page);
    QCOMPARE(FPDFPage_GetRotation(Page), 1);
    FPDF_ClosePage(Page);
    FPDF_CloseDocument(Document);
}
void mixedTabsEditSaveReopenAndRecovery(){
    QTemporaryDir Root;QVERIFY(Put(Root.filePath("text.txt"),"find find\r\n한글"));
    QVERIFY(Put(Root.filePath("document.pdf"),PdfFixture()));QVERIFY(Put(Root.filePath("image.png"),Png(ImageFixture())));
    DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));Workspace.show();
    QStringList Ids;
    for(auto Name:{"text.txt","document.pdf","image.png"})Ids<<Workspace.Handle({{"action","open"},{"path",Root.filePath(Name)}})["documentId"].toString();
    QTRY_VERIFY(Ready(Workspace,Ids[0])&&Ready(Workspace,Ids[1])&&Ready(Workspace,Ids[2]));QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);
    QCOMPARE(Doc(Workspace,Ids[0])["view"].toObject()["viewId"].toString(),QString("text"));
    QCOMPARE(Doc(Workspace,Ids[1])["view"].toObject()["viewId"].toString(),QString("pdf"));
    QCOMPARE(Doc(Workspace,Ids[2])["view"].toObject()["viewId"].toString(),QString("image"));
    Workspace.Handle({{"action","text.replaceAll"},{"documentId",Ids[0]},{"text","find"},{"replacement","found"}});
    QVERIFY(Doc(Workspace,Ids[0])["dirty"].toBool());
    Workspace.Handle({{"action","pdf.search"},{"documentId",Ids[1]},{"text","search"}});
    QVERIFY(Doc(Workspace,Ids[1])["view"].toObject()["searchCount"].toInt()>0);
    Workspace.Handle({{"action","pdf.rotate"},{"documentId",Ids[1]},{"angle",90}});
    for(const auto& Kind:QStringList{"ink","highlight","underline","strikeOut","freeText","note"}) {
        auto Reply=Workspace.Handle({{"action","pdf.annotate"},{"documentId",Ids[1]},{"page",0},{"kind",Kind},{"x",35},{"y",80},{"width",80},{"height",35},{"text","P2 한글 주석"}});
        QVERIFY2(!Reply.contains("error"),qPrintable(Kind));
    }
    Workspace.Handle({{"action","image.filter"},{"documentId",Ids[2]},{"filter","lanczos3"}});QVERIFY(!Doc(Workspace,Ids[2])["dirty"].toBool());
    Workspace.Handle({{"action","image.crop"},{"documentId",Ids[2]},{"x",1},{"y",2},{"width",20},{"height",12}});QVERIFY(Doc(Workspace,Ids[2])["dirty"].toBool());
    Workspace.Handle({{"action","undo"},{"documentId",Ids[2]}});QVERIFY(!Doc(Workspace,Ids[2])["dirty"].toBool());
    Workspace.Handle({{"action","redo"},{"documentId",Ids[2]}});QCOMPARE(Doc(Workspace,Ids[2])["view"].toObject()["width"].toInt(),20);
    QImage Overlay(3,3,QImage::Format_RGBA8888);Overlay.fill(QColor(255,0,0,120));
    QVERIFY(!Workspace.Handle({{"action","image.composite"},{"documentId",Ids[2]},{"bytes",QString::fromLatin1(Png(Overlay).toBase64())},{"x",2},{"y",2},{"width",9},{"height",5},{"angle",31}}).contains("error"));
    QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);Workspace.Checkpoint();QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);
    DocumentRecoveryStore Recovery(Root.filePath("recovery"));auto Records=Recovery.List();QVERIFY(Records.HasValue());QCOMPARE(Records.Value().size(),std::size_t(3));
    auto ImageRecord=std::find_if(Records.Value().begin(),Records.Value().end(),[](const auto& Record){return Record.viewId_=="image";});QVERIFY(ImageRecord!=Records.Value().end());
    const auto Restored=Workspace.Handle({{"action","recover"},{"path",QString::fromStdString(ImageRecord->snapshotPath_)}})["documentId"].toString();
    QTRY_VERIFY(Ready(Workspace,Restored));QCOMPARE(Doc(Workspace,Restored)["view"].toObject()["viewId"].toString(),QString("image"));QVERIFY(!Doc(Workspace,Restored)["canSave"].toBool());
    for(auto Id:Ids)Workspace.Handle({{"action","save"},{"documentId",Id}});
    QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);
    for(auto Id:Ids){QVERIFY(!Doc(Workspace,Id)["dirty"].toBool());QCOMPARE(Doc(Workspace,Id)["error"].toString(),QString{});}
    QCOMPARE(Read(Root.filePath("text.txt")),QString("found found\r\n한글").toUtf8());
    auto Pdf=Read(Root.filePath("document.pdf"));auto Document=FPDF_LoadMemDocument64(Pdf.constData(),Pdf.size(),nullptr);QVERIFY(Document);
    auto Page=FPDF_LoadPage(Document,0);QCOMPARE(FPDFPage_GetRotation(Page),1);QCOMPARE(FPDFPage_GetAnnotCount(Page),6);FPDF_ClosePage(Page);
    Page=FPDF_LoadPage(Document,1);QCOMPARE(FPDFPage_GetRotation(Page),2);FPDF_ClosePage(Page);FPDF_CloseDocument(Document);
    QImage Reopened(Root.filePath("image.png"));QCOMPARE(Reopened.size(),QSize(20,12));
    for(auto Id:Ids)Workspace.Handle({{"action","reload"},{"documentId",Id}});
    QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);for(auto Id:Ids)QVERIFY(Ready(Workspace,Id));
}
void textRegexAndCancelledOutputPreserveSource(){
    QTemporaryDir Root;const auto Path=Root.filePath("regex.txt");QVERIFY(Put(Path,"a1 a2\r\nline"));
    DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));auto Id=Workspace.Handle({{"action","open"},{"path",Path}})["documentId"].toString();
    QTRY_VERIFY(Ready(Workspace,Id));
    Workspace.Handle({{"action","text.replaceAll"},{"documentId",Id},{"text","a([0-9])"},{"replacement","b\\1"},{"regex",true}});
    Workspace.Handle({{"action","save"},{"documentId",Id}});QTRY_VERIFY(!Doc(Workspace,Id)["saving"].toBool());QCOMPARE(Read(Path),QByteArray("b1 b2\r\nline"));
    Workspace.Handle({{"action","text.replaceAll"},{"documentId",Id},{"text","^"},{"replacement",">"},{"regex",true}});
    QVERIFY(Doc(Workspace,Id)["dirty"].toBool());Workspace.Handle({{"action","undo"},{"documentId",Id}});QVERIFY(!Doc(Workspace,Id)["dirty"].toBool());
    const auto ImagePath=Root.filePath("cancel.png");const auto Original=Png(ImageFixture());QVERIFY(Put(ImagePath,Original));
    auto ImageId=Workspace.Handle({{"action","open"},{"path",ImagePath}})["documentId"].toString();QTRY_VERIFY(Ready(Workspace,ImageId));QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);
    Workspace.Handle({{"action","image.resize"},{"documentId",ImageId},{"width",4096},{"height",2048},{"filter","lanczos3"}});
    Workspace.Handle({{"action","cancel"},{"documentId",ImageId}});QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),20000);
    QCOMPARE(Doc(Workspace,ImageId)["view"].toObject()["width"].toInt(),24);QVERIFY(!Doc(Workspace,ImageId)["dirty"].toBool());QCOMPARE(Read(ImagePath),Original);
}
void renderCorpusMeasurements(){
    QImage Source(256,192,QImage::Format_RGBA8888);
    for(int Y=0;Y<192;++Y)for(int X=0;X<256;++X)Source.setPixelColor(X,Y,QColor((X*17+Y)%256,(Y*13+X)%256,(X^Y)%256,(X+Y)%7?255:0));
    for(const auto& Filter:ImageFilterRegistry::Filters()){
        QList<qint64> Times;QImage Last;
        for(int Repeat=0;Repeat<5;++Repeat){ImageRenderRequest Request{Source,QSize(512,384),QTransform::fromScale(2,2),Filter.id_};QElapsedTimer Timer;Timer.start();auto Result=ResampleImage(Request);Times<<Timer.elapsed();QVERIFY(Result.error_.isEmpty());Last=Result.image_;}
        std::sort(Times.begin(),Times.end());qInfo().noquote()<<QString("P2_RENDER_METRIC filter=%1 source=256x192 output=512x384 n=5 p95_ms=%2 dpr=%3").arg(Filter.id_).arg(Times.back()).arg(QApplication::primaryScreen()->devicePixelRatio());QVERIFY(!Last.isNull());
    }
}
void nativeDllMixedTabsAndCopyOnlySave(){
    QTemporaryDir Root;QVERIFY(Put(Root.filePath("text.txt"),"native"));
    QVERIFY(Put(Root.filePath("document.pdf"),PdfFixture()));QVERIFY(ImageFixture().save(Root.filePath("image.jpg"),"JPEG"));
    QWidget Parent;Parent.resize(900,600);Parent.show();
    auto Dll=QCoreApplication::applicationDirPath()+'/' + hc::layout::HyperViewerPackage + "/HyperViewer.dll";
    auto Module=LoadLibraryExW(reinterpret_cast<LPCWSTR>(Dll.utf16()),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);QVERIFY(Module);
    using Create=HWND(*)(HWND,LPRECT,DWORD);RECT Rect{0,0,900,600};auto Viewer=reinterpret_cast<Create>(GetProcAddress(Module,"DVP_CreateViewer"))(reinterpret_cast<HWND>(Parent.winId()),&Rect,0);QVERIFY(Viewer);
    auto Cleanup=qScopeGuard([&]{DestroyWindow(Viewer);FreeLibrary(Module);});
    QTRY_VERIFY(Native(Viewer,Module,{{"action","state"}}).contains("documents"));
    QStringList Ids;Ids<<Native(Viewer,Module,{{"action","openHost"},{"path",Root.filePath("document.pdf")}})["documentId"].toString();
    for(auto Name:{"text.txt","image.jpg"})Ids<<Native(Viewer,Module,{{"action","open"},{"path",Root.filePath(Name)}})["documentId"].toString();
    QTRY_VERIFY(Native(Viewer,Module,{{"action","state"}})["idle"].toBool());
    auto State=Native(Viewer,Module,{{"action","state"}});QCOMPARE(State["documents"].toArray().size(),3);
    QVERIFY(!State["documents"].toArray()[0].toObject()["canSave"].toBool());
    QVERIFY(!Native(Viewer,Module,{{"action","pdf.rotate"},{"documentId",Ids[0]},{"angle",90}}).contains("error"));
    const auto Output=Root.filePath("native-saved.pdf");
    Native(Viewer,Module,{{"action","saveAs"},{"documentId",Ids[0]},{"path",Output}});
    QTRY_VERIFY(QFile::exists(Output));QTRY_VERIFY(Native(Viewer,Module,{{"action","state"}})["idle"].toBool());
    auto Bytes=Read(Output);auto Document=FPDF_LoadMemDocument64(Bytes.constData(),Bytes.size(),nullptr);QVERIFY(Document);
    auto Page=FPDF_LoadPage(Document,1);QCOMPARE(FPDFPage_GetRotation(Page),2);FPDF_ClosePage(Page);FPDF_CloseDocument(Document);
}
};
int main(int Argc,char** Argv){

    QApplication App(Argc,Argv);
    if(App.arguments().contains("--probe-dpr")){std::cout<<App.primaryScreen()->devicePixelRatio()<<std::endl;return 0;}
    if(App.arguments().contains("--export-fixtures")){
        const auto Directory=App.arguments().last();QDir().mkpath(Directory);
        return Put(Directory+"/basic.pdf",PdfFixture())&&Put(Directory+"/alpha.png",Png(ImageFixture()))&&ImageFixture().save(Directory+"/photo.jpg","JPEG")&&Put(Directory+"/sample.cpp","// P2 mixed workspace\r\nint main() { return 0; }\r\n")?0:1;
    }
    QTemporaryDir Config;App.setProperty("documentViewsConfigDir",Config.path());DocumentP2Tests Tests;return QTest::qExec(&Tests,Argc,Argv);

}
#include "tstDocumentP2.moc"
