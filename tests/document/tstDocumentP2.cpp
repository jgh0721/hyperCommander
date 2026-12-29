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
#include <QPrinter>
#include <QPdfWriter>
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
#include "pdf/PDFRenderSession.h"
#include "pdf/QPDFView.h"
#include <QScrollBar>
#include <QSlider>
#include <QAbstractButton>
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/document/bookSession.hpp"
#include "UniqueLibs/document/bookReader.hpp"
#include "UniqueLibs/document/documentShortcutRouter.hpp"
#include "UniqueLibs/document/bookShortcuts.hpp"
#include "UniqueLibs/document/imageReadingView.hpp"
void InitializeDocumentPdfium();
using namespace hc::document;
namespace {
bool Put(const QString& Path,const QByteArray& Bytes){QFile File(Path);return File.open(QIODevice::WriteOnly)&&File.write(Bytes)==Bytes.size();}
QByteArray Read(const QString& Path){QFile File(Path);return File.open(QIODevice::ReadOnly)?File.readAll():QByteArray{};}
QJsonObject Doc(const DocumentWorkspaceWidget& Workspace,const QString& Id){for(auto Item:Workspace.Snapshot()["documents"].toArray())if(Item.toObject()["documentId"]==Id)return Item.toObject();return {};}
bool Ready(const DocumentWorkspaceWidget& Workspace,const QString& Id){return Doc(Workspace,Id)["lifecycle"]=="ready";}
QByteArray PdfFixture(int Pages=2,double Height=400,bool PaintPage=false){
    InitializeDocumentPdfium();PdfiumLock Hold;auto Document=FPDF_CreateNewDocument();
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
// 쪽 어디를 잘라도 다른 그림이 나온다. 조각이 어긋나거나 빠지면 견준 결과가 달라진다.
QByteArray PatternPdf(int Pages, const QSizeF& Size) {
    InitializeDocumentPdfium(); PdfiumLock Hold; auto Document = FPDF_CreateNewDocument();
    for (int At = 0; At < Pages; ++At) {
        auto Page = FPDFPage_New(Document, At, Size.width(), Size.height());
        const double Cell = Size.width() / 24;
        for (int Y = 0; Y * Cell < Size.height(); ++Y) for (int X = 0; X < 24; ++X) {
            auto Block = FPDFPageObj_CreateNewRect(float(X * Cell), float(Y * Cell), float(Cell * (0.3 + (X * 7 + Y) % 6 / 10.0)), float(Cell * (0.3 + (Y * 5 + X) % 6 / 10.0)));
            FPDFPageObj_SetFillColor(Block, (X * 41 + At * 67) % 200, (Y * 29) % 200, (X * Y * 13 + 50) % 200, 255);
            FPDFPath_SetDrawMode(Block, FPDF_FILLMODE_WINDING, false); FPDFPage_InsertObject(Page, Block);
        }
        for (int Line = 1; Line * Cell < Size.height(); ++Line) {
            auto Text = FPDFPageObj_NewTextObj(Document, "Helvetica", float(Cell / 2)); const auto Body = QString("line %1 of page %2 ").arg(Line).arg(At).repeated(5);
            FPDFText_SetText(Text, reinterpret_cast<FPDF_WIDESTRING>(Body.utf16())); FPDFPageObj_Transform(Text, 1, 0, 0, 1, Cell / 3, Line * Cell); FPDFPage_InsertObject(Page, Text);
        }
        FPDFPage_GenerateContent(Page); FPDF_ClosePage(Page);
    }
    struct Writer : FPDF_FILEWRITE { QByteArray bytes_; static int Write(FPDF_FILEWRITE* Self, const void* Data, unsigned long Size) { static_cast<Writer*>(Self)->bytes_.append(static_cast<const char*>(Data), Size); return 1; } } Writer;
    Writer.version = 1; Writer.WriteBlock = Writer::Write; FPDF_SaveAsCopy(Document, &Writer, 0); FPDF_CloseDocument(Document); return Writer.bytes_;
}
// 쪽마다 정한 수만큼 "needle" 이 있는 문서.
QByteArray WordsPdf(const QList<int>& Counts) {
    InitializeDocumentPdfium(); PdfiumLock Hold; auto Document = FPDF_CreateNewDocument();
    for (int At = 0; At < Counts.size(); ++At) {
        auto Page = FPDFPage_New(Document, At, 300, 400);
        for (int Line = 0; Line <= Counts[At]; ++Line) {
            auto Text = FPDFPageObj_NewTextObj(Document, "Helvetica", 12); const QString Body = Line ? "a Needle here" : "plain words";
            FPDFText_SetText(Text, reinterpret_cast<FPDF_WIDESTRING>(Body.utf16())); FPDFPageObj_Transform(Text, 1, 0, 0, 1, 30, 360 - Line * 20); FPDFPage_InsertObject(Page, Text);
        }
        FPDFPage_GenerateContent(Page); FPDF_ClosePage(Page);
    }
    struct Writer : FPDF_FILEWRITE { QByteArray bytes_; static int Write(FPDF_FILEWRITE* Self, const void* Data, unsigned long Size) { static_cast<Writer*>(Self)->bytes_.append(static_cast<const char*>(Data), Size); return 1; } } Writer;
    Writer.version = 1; Writer.WriteBlock = Writer::Write; FPDF_SaveAsCopy(Document, &Writer, 0); FPDF_CloseDocument(Document); return Writer.bytes_;
}
QScrollArea* PdfCanvas(QPDFView& View) { return View.findChild<QScrollArea*>("canvasScrollArea"); }
QImage PdfFrame(QPDFView& View) { return PdfCanvas(View)->viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32); }
// 화면에 보이는 쪽을, 같은 자리를 PDFium 으로 곧장 그린 그림과 견준다. 같으면 빈 문자열이다.
// Top 은 쪽의 왼쪽 위가 놓인 자리(바탕 위젯 좌표)이고 Paper 는 저장된 회전까지 적용한 쪽 크기다.
QString PdfDifference(QPDFView& View, const QByteArray& Bytes, int Page, const QSizeF& Paper, const QPointF& Top = {}) {
    const auto Frame = PdfFrame(View); auto* Canvas = PdfCanvas(View)->widget(); const qreal Dpr = Canvas->devicePixelRatioF();
    const auto Physical = Paper * View.zoomLevel() / 100 * Dpr; const QSize Pixels(int(Physical.width() + 0.001), int(Physical.height() + 0.001));
    const auto Turn = QImage::trueMatrix(QTransform().rotate(View.viewRotation()), Pixels.width(), Pixels.height());
    const QPoint Origin = ((QPointF(Canvas->pos()) + Top) * Dpr).toPoint();
    const QRect Shown = (Frame.rect() & QRect(Origin, Turn.mapRect(QRect(QPoint(), Pixels)).size())).adjusted(2, 2, -2, -2);
    if (Shown.width() < 100 || Shown.height() < 100) return QString("page is off screen: %1x%2").arg(Shown.width()).arg(Shown.height());
    const QRect Seen = Turn.inverted().mapRect(Shown.translated(-Origin));
    // 비트맵 끝에 걸린 글자는 PDFium 이 다르게 다듬으므로 넉넉히 그려 가운데만 견준다.
    const QRect Upright = Seen.adjusted(-80, -80, 80, 80) & QRect(QPoint(), Pixels);
    QImage Expected(Upright.size(), QImage::Format_ARGB32); Expected.fill(Qt::white);
    {
        PdfiumLock Hold; auto Document = FPDF_LoadMemDocument64(Bytes.constData(), Bytes.size(), nullptr); auto Sheet = FPDF_LoadPage(Document, Page);
        auto Bitmap = FPDFBitmap_CreateEx(Expected.width(), Expected.height(), FPDFBitmap_BGRA, Expected.bits(), int(Expected.bytesPerLine()));
        FPDF_RenderPageBitmap(Bitmap, Sheet, -Upright.x(), -Upright.y(), Pixels.width(), Pixels.height(), 0, FPDF_ANNOT | FPDF_PRINTING);
        FPDFBitmap_Destroy(Bitmap); FPDF_ClosePage(Sheet); FPDF_CloseDocument(Document);
    }
    Expected = Expected.copy(Seen.translated(-Upright.topLeft())).transformed(QTransform().rotate(View.viewRotation())).convertToFormat(QImage::Format_RGB32);
    const auto Actual = Frame.copy(Shown); if (Actual == Expected) return {};
    if (Actual.size() != Expected.size()) return "size";
    // 자르는 자리가 다르면 PDFium 의 가장자리 다듬기가 256 단계 중 두셋 달라질 수 있다.
    const auto Far = [](int A, int B) { return std::abs(A - B) > 3; }; qint64 Different = 0;
    for (int Y = 0; Y < Actual.height(); ++Y) for (int X = 0; X < Actual.width(); ++X) { const QRgb A = Actual.pixel(X, Y), B = Expected.pixel(X, Y); Different += Far(qRed(A), qRed(B)) || Far(qGreen(A), qGreen(B)) || Far(qBlue(A), qBlue(B)); }
    if (!Different) return {};
    return QString("%1 of %2 pixels differ at %3,%4 dpr %5").arg(Different).arg(qint64(Actual.width()) * Actual.height()).arg(Upright.x()).arg(Upright.y()).arg(Dpr);
}
// 미리 그리기까지 끝나 더 그릴 것이 없을 때까지 기다린다.
bool PdfSettled(QPDFView& View) {
    QElapsedTimer Limit, Quiet; Limit.start(); Quiet.start(); auto Seen = View.RenderCount();
    while (Limit.elapsed() < 15000) {
        QTest::qWait(10); if (View.IsRendering() || View.RenderCount() != Seen) { Seen = View.RenderCount(); Quiet.restart(); }
        if (Quiet.elapsed() > 300) return true;
    }
    return false;
}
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
    QTRY_COMPARE(View.totalSearchResultCount(), 200);
    QElapsedTimer Clock; Clock.start();
    for (int I = 0; I < 20; ++I) View.searchNext();
    qInfo() << "200-page cached next, average ms" << Clock.nsecsElapsed() / 20e6;
    QCOMPARE(View.currentPage(), 20);
    View.searchPrev(); QCOMPARE(View.currentPage(), 19);
    View.searchText("P2"); QTRY_COMPARE(View.totalSearchResultCount(), 200);
    QVERIFY(View.LoadContent(PdfFixture(2), "other.pdf"));
    View.searchText("P2"); QTRY_COMPARE(View.totalSearchResultCount(), 2);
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

void pdfPixelsMatchReference_data() {
    QTest::addColumn<QSizeF>("Paper"); QTest::addColumn<int>("Zoom"); QTest::addColumn<int>("Rotation");
    QTest::newRow("whole page") << QSizeF(612, 792) << 100 << 0;
    QTest::newRow("turned page") << QSizeF(612, 792) << 130 << 270;
    QTest::newRow("tiles") << QSizeF(612, 792) << 300 << 0;
    // 쪽 전체가 16 Mi 픽셀을 넘는 크기다.
    QTest::newRow("largest zoom") << QSizeF(612, 792) << 800 << 0;
    QTest::newRow("largest zoom, turned 90") << QSizeF(612, 792) << 800 << 90;
    QTest::newRow("largest zoom, turned 180") << QSizeF(612, 792) << 800 << 180;
    QTest::newRow("large paper, turned 270") << QSizeF(2384, 3370) << 200 << 270;
}
void pdfPixelsMatchReference() {
    QFETCH(QSizeF, Paper); QFETCH(int, Zoom); QFETCH(int, Rotation);
    const auto Bytes = PatternPdf(2, Paper);
    QPDFView View; View.resize(800, 600); View.setSidebarPosition(QPDFView::SidebarHidden); View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    QVERIFY(View.LoadContent(Bytes, "pattern.pdf")); View.setViewMode(QPDFView::SinglePage); View.setZoomLevel(Zoom); View.setViewRotation(Rotation);
    QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(), 15000);
    auto* Scroll = PdfCanvas(View);
    for (const auto Spot : {QPointF(0, 0), QPointF(0.5, 0.5), QPointF(1, 1), QPointF(0.13, 0.77)}) {
        Scroll->horizontalScrollBar()->setValue(qRound(Scroll->horizontalScrollBar()->maximum() * Spot.x()));
        Scroll->verticalScrollBar()->setValue(qRound(Scroll->verticalScrollBar()->maximum() * Spot.y()));
        QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, Bytes, 0, Paper), QString(), 15000);
    }
}
void pdfLayoutsMatchReference() {
    const QSizeF Paper(612, 792); const auto Bytes = PatternPdf(6, Paper);
    QPDFView View; View.resize(900, 700); View.setSidebarPosition(QPDFView::SidebarHidden); View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    QVERIFY(View.LoadContent(Bytes, "pattern.pdf"));
    // 두 쪽 사이의 24 px 는 배율을 따르지 않는다.
    View.setViewMode(QPDFView::TwoPageSpread); View.setZoomLevel(500); View.goToPage(2);
    auto* Scroll = PdfCanvas(View); const qreal Dpr = Scroll->widget()->devicePixelRatioF();
    QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, Bytes, 2, Paper), QString(), 15000);
    Scroll->horizontalScrollBar()->setValue(Scroll->horizontalScrollBar()->maximum()); Scroll->verticalScrollBar()->setValue(Scroll->verticalScrollBar()->maximum());
    QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, Bytes, 3, Paper, {int(Paper.width() * 5 * Dpr + 0.001) / Dpr + 24, 0}), QString(), 15000);
    View.setViewMode(QPDFView::ContinuousScroll); View.setZoomLevel(800);
    for (const int Page : {0, 4, 1}) {
        View.goToPage(Page);
        const qreal Top = Scroll->verticalScrollBar()->value();
        QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, Bytes, Page, Paper, {0, Top}), QString(), 15000);
    }
}
void pdfRevisitedPagesAreNotRendered() {
    const QSizeF Paper(612, 792); const auto Bytes = PatternPdf(6, Paper);
    QPDFView View; View.resize(800, 600); View.setSidebarPosition(QPDFView::SidebarHidden); View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    QVERIFY(View.LoadContent(Bytes, "pattern.pdf")); View.setViewMode(QPDFView::SinglePage); View.setZoomLevel(100); QVERIFY(PdfSettled(View));
    // 다음 쪽은 미리 그려 두었으므로 넘기자마자 나온다.
    View.goToPage(1); QCOMPARE(PdfDifference(View, Bytes, 1, Paper), QString());
    QVERIFY(PdfSettled(View)); auto Count = View.RenderCount();
    View.goToPage(0); QCOMPARE(PdfDifference(View, Bytes, 0, Paper), QString()); QVERIFY(PdfSettled(View)); QCOMPARE(View.RenderCount(), Count);
    // 새 배율을 그리는 동안 앞의 그림을 늘려 깐다.
    View.setZoomLevel(160); QVERIFY(View.IsRendering());
    { const auto Frame = PdfFrame(View); qint64 Ink = 0; for (int Y = 0; Y < Frame.height(); ++Y) for (int X = 0; X < Frame.width(); ++X) Ink += qGray(Frame.pixel(X, Y)) < 200; QVERIFY2(Ink > qint64(Frame.width()) * Frame.height() / 8, qPrintable(QString::number(Ink))); }
    QVERIFY(PdfSettled(View)); QCOMPARE(PdfDifference(View, Bytes, 0, Paper), QString()); Count = View.RenderCount();
    View.setZoomLevel(100); QCOMPARE(PdfDifference(View, Bytes, 0, Paper), QString()); QVERIFY(PdfSettled(View)); QCOMPARE(View.RenderCount(), Count);
    // 테마와 선택은 쪽 그림을 바꾸지 않는다.
    View.setTheme(QBaseView::Dark); View.SelectAllText(); QVERIFY(PdfSettled(View)); QCOMPARE(View.RenderCount(), Count);
}
void pdfEditsReplaceRenderedPages() {
    const QSizeF Paper(612, 792);
    QPDFView View; View.resize(800, 600); View.setSidebarPosition(QPDFView::SidebarHidden); View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    QVERIFY(View.LoadContent(PatternPdf(3, Paper), "pattern.pdf")); View.setViewMode(QPDFView::SinglePage); View.setZoomLevel(100); QVERIFY(PdfSettled(View));
    View.RotateCurrentPage(QPDFView::Rotate90);
    // 크기가 달라진 쪽에 옛 그림을 깔면 안 된다.
    { const auto Frame = PdfFrame(View); const auto Row = Frame.height() / 2; bool Blank = true; for (int X = 10; X < Frame.width() / 2; ++X) Blank &= Frame.pixelColor(X, Row) == Qt::white; QVERIFY(Blank); }
    QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, View.SerializeContent(), 0, Paper.transposed()), QString(), 15000);
    View.setViewRotation(90);
    QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, View.SerializeContent(), 0, Paper.transposed()), QString(), 15000);
    View.setViewRotation(0); View.goToPage(1); QVERIFY(PdfSettled(View)); const auto Before = PdfFrame(View);
    QVERIFY(View.AddAnnotation(1, "highlight", QRectF(40, 500, 300, 200), {}));
    QTRY_COMPARE_WITH_TIMEOUT(View.IsRendering() ? QString("rendering") : PdfDifference(View, View.SerializeContent(), 1, Paper), QString(), 15000);
    QVERIFY(PdfFrame(View) != Before);
}
void pdfSearchMatchesWholeScan_data() {
    QTest::addColumn<int>("Start"); QTest::addColumn<int>("Direction");
    for (const int Start : {0, 41, 119}) for (const int Direction : {1, -1}) QTest::newRow(qPrintable(QString("page %1 %2").arg(Start).arg(Direction > 0 ? "next" : "previous"))) << Start << Direction;
}
void pdfSearchMatchesWholeScan() {
    QFETCH(int, Start); QFETCH(int, Direction);
    QList<int> Counts, Pages; for (int Page = 0; Page < 120; ++Page) { Counts << (Page % 5 == 3 ? 2 : Page % 7 == 6 ? 1 : 0); for (int At = 0; At < Counts.last(); ++At) Pages << Page; }
    const auto Bytes = WordsPdf(Counts); const int Total = int(Pages.size());
    QPDFView View; QVERIFY(View.LoadContent(Bytes, "words.pdf")); View.goToPage(Start);
    int Largest = 0; bool Shrunk = false;
    connect(&View, &QPDFView::viewStateChanged, &View, [&] { const int Now = View.totalSearchResultCount(); Shrunk |= Now < Largest; Largest = qMax(Largest, Now); });
    // 다 훑기 전에 누른 '다음'과 '이전'도 차례대로 적용된다. 결과는 문서를 한 번에 훑은 것과 같다.
    View.searchText("needle"); QVERIFY(View.IsSearching());
    auto Expected = int(std::lower_bound(Pages.cbegin(), Pages.cend(), Start) - Pages.cbegin()) % Total;
    for (int Step = 0; Step < 3; ++Step) { if (Direction > 0) View.searchNext(); else View.searchPrev(); Expected = (Expected + Direction + Total) % Total; }
    QTRY_VERIFY_WITH_TIMEOUT(!View.IsSearching(), 15000); QVERIFY(!Shrunk);
    for (int Step = 0; Step <= Total; ++Step) {
        QCOMPARE(View.totalSearchResultCount(), Total); QCOMPARE(View.currentSearchResultIndex(), Expected + 1); QCOMPARE(View.currentPage(), Pages[Expected]);
        if (Direction > 0) View.searchNext(); else View.searchPrev(); Expected = (Expected + Direction + Total) % Total;
    }
    // 새 말로 바꾸면 앞의 찾기는 버려진다.
    View.goToPage(5); View.searchText("needle"); View.searchText("plain"); QTRY_VERIFY(!View.IsSearching()); QCOMPARE(View.totalSearchResultCount(), 120); QCOMPARE(View.currentPage(), 6);
}
void pdfSearchScrollsToResult() {
    QPDFView View; View.resize(700, 400); View.setSidebarPosition(QPDFView::SidebarHidden); View.show(); QVERIFY(QTest::qWaitForWindowExposed(&View));
    QVERIFY(View.LoadContent(WordsPdf({15, 15}), "words.pdf")); auto* Bar = PdfCanvas(View)->verticalScrollBar();
    for (const auto Mode : {QPDFView::SinglePage, QPDFView::ContinuousScroll}) {
        View.setViewMode(Mode); View.setZoomLevel(500); View.goToPage(0); View.searchText("needle"); QTRY_VERIFY(!View.IsSearching());
        // 열다섯째 줄은 쪽 위에서 1700 px 쯤 아래라 처음에는 보이지 않는다.
        for (int Step = 0; Step < 14; ++Step) View.searchNext();
        QCOMPARE(View.currentSearchResultIndex(), 15); QTRY_VERIFY2(Bar->value() < 1690 && Bar->value() + PdfCanvas(View)->viewport()->height() > 1700, qPrintable(QString::number(Bar->value())));
    }
}
void pdfSearchReportsNothingOnce() {
    QPDFView View; QVERIFY(View.LoadContent(WordsPdf(QList<int>(40, 1)), "words.pdf")); View.show();
    int Notices = 0; QTimer Closer; Closer.setInterval(20);
    connect(&Closer, &QTimer::timeout, &View, [&] { if (auto* Dialog = QApplication::activeModalWidget()) { ++Notices; Dialog->close(); } }); Closer.start();
    View.searchText("absent"); View.searchNext(); QTRY_VERIFY(!View.IsSearching()); QTRY_COMPARE(Notices, 1); QTest::qWait(100); QCOMPARE(Notices, 1);
    QCOMPARE(View.totalSearchResultCount(), 0); QVERIFY(!View.hasSearchResults());
}
void pdfCloseStopsBackgroundWork() {
    const auto Words = WordsPdf(QList<int>(300, 1)), Large = PatternPdf(4, {612, 792});
    for (int Round = 0; Round < 12; ++Round) {
        auto View = std::make_unique<QPDFView>(); View->resize(800, 600); View->show();
        QVERIFY(View->LoadContent(Round % 2 ? Words : Large, "round.pdf")); View->setZoomLevel(800); if (Round % 2) View->searchText("needle");
        QElapsedTimer Clock; Clock.start(); while (Clock.elapsed() < Round * 7) QApplication::processEvents();
        if (Round % 3 == 0) { QVERIFY(View->LoadContent(WordsPdf({1, 0, 1}), "next.pdf")); View->searchText("needle"); QTRY_VERIFY(!View->IsSearching()); QCOMPARE(View->totalSearchResultCount(), 2); }
    }
    QTRY_VERIFY_WITH_TIMEOUT(!PDFRenderSession::WorkerActive(), 10000);
}
void pdfPrintsAtHighResolution() {
    QTemporaryDir Root; const auto Path = Root.filePath("printed.pdf");
    QPDFView View; QVERIFY(View.LoadContent(PdfFixture(1, 400, true), "print.pdf"));
    { QPrinter Printer(QPrinter::HighResolution); Printer.setOutputFormat(QPrinter::PdfFormat); Printer.setOutputFileName(Path); View.print(&Printer, {}); }
    const auto Bytes = Read(Path); PdfiumLock Hold; auto Document = FPDF_LoadMemDocument64(Bytes.constData(), Bytes.size(), nullptr); QVERIFY(Document);
    QImage Image(210, 297, QImage::Format_ARGB32); Image.fill(Qt::white); auto Page = FPDF_LoadPage(Document, 0);
    auto Bitmap = FPDFBitmap_CreateEx(210, 297, FPDFBitmap_BGRA, Image.bits(), int(Image.bytesPerLine())); FPDF_RenderPageBitmap(Bitmap, Page, 0, 0, 210, 297, 0, 0);
    FPDFBitmap_Destroy(Bitmap); FPDF_ClosePage(Page); FPDF_CloseDocument(Document);
    // 띠의 이음매에도 흰 줄이 없어야 한다.
    int Painted = 0; for (int Y = 30; Y < 200; ++Y) { const auto Color = Image.pixelColor(150, Y); Painted += qAbs(Color.red() - 210) < 12 && qAbs(Color.green() - 61) < 12 && qAbs(Color.blue() - 37) < 12; }
    QCOMPARE(Painted, 170);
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
    auto Filters=ImageFilterRegistry::Filters();QCOMPARE(Filters.size(),std::size_t(10));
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
    PdfiumLock Hold;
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
    QTRY_COMPARE(Doc(Workspace,Ids[1])["view"].toObject()["searchCount"].toInt(),2);QVERIFY(!Doc(Workspace,Ids[1])["view"].toObject()["searching"].toBool());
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
    auto Pdf=Read(Root.filePath("document.pdf"));{PdfiumLock Hold;auto Document=FPDF_LoadMemDocument64(Pdf.constData(),Pdf.size(),nullptr);QVERIFY(Document);
    auto Page=FPDF_LoadPage(Document,0);QCOMPARE(FPDFPage_GetRotation(Page),1);QCOMPARE(FPDFPage_GetAnnotCount(Page),6);FPDF_ClosePage(Page);
    Page=FPDF_LoadPage(Document,1);QCOMPARE(FPDFPage_GetRotation(Page),2);FPDF_ClosePage(Page);FPDF_CloseDocument(Document);}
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
    auto Bytes=Read(Output);PdfiumLock Hold;auto Document=FPDF_LoadMemDocument64(Bytes.constData(),Bytes.size(),nullptr);QVERIFY(Document);
    auto Page=FPDF_LoadPage(Document,1);QCOMPARE(FPDFPage_GetRotation(Page),2);FPDF_ClosePage(Page);FPDF_CloseDocument(Document);
}
void bookSessionState()
{
    using namespace hc::document::book;
    QCOMPARE(WebtoonStatus({},12,30), "쪽 12 / 30");
    QCOMPARE(WebtoonStatus({{Episodic,true}},23,84), "23 / 84화");
    Session Channel;
    QJsonObject Config{{Version,1},{Kind,"epub"},{Binding,"a"},{VolumeId,"v"}};
    QVERIFY(Channel.Configure(Config));
    auto State = QJsonObject{{"chapterIndex",2},{"chapterCount",9},{"chapterTitle","3. 등 하나"},
        {"locator","epubcfi(/6/2)"},{"progress",.24},{"status","ready"},{"readingStateLoaded",true}};
    QCOMPARE(EpubPosition(State)[Page].toInt(), 2);
    QCOMPARE(EpubPosition(State)[Progress].toDouble(), .24);
    State["readingStateRestoring"] = true;
    QVERIFY(EpubPosition(State).isEmpty());
    State["readingStateRestoring"] = false;
    State["readerAction"] = QJsonObject{{"busy",true}};
    QVERIFY(EpubPosition(State).isEmpty());
    State.remove("readerAction");
    State["annotationsTransient"] = true;
    QVERIFY(EpubPosition(State).isEmpty());
    State.remove("annotationsTransient");
    State["readingProfile"] = QJsonObject{{PrivateReading,true}};
    QVERIFY(EpubPosition(State).isEmpty());
    Channel.Push(StepAction,{{Direction,1}});
    Channel.Push(RateAction,{{Rating,5}});
    const auto Before = Channel.Publish({{book::Ready,true}});
    QCOMPARE(Before, Channel.Publish({{book::Ready,true}}));
    auto AckData = QJsonObject{{Binding,"b"},{VolumeId,"v"},{Ack,Before[Event].toObject()[Seq]}};
    QVERIFY(!Channel.Acknowledge(AckData));
    AckData.insert(Binding,"a");
    QVERIFY(Channel.Acknowledge(AckData));
    QVERIFY(!Channel.Acknowledge(AckData));
    QCOMPARE(Channel.Publish({})[Event].toObject()["action"].toString(), "book.rate");
    const auto Old = Config;
    Config.insert(Binding,"b");
    QVERIFY(Channel.Configure(Config));
    QVERIFY(!Channel.Configure(Old));
    QVERIFY(!Channel.Publish({}).contains(Event));
    // 렌더러가 없는 빌드에서도 같은 도구 줄과 채널을 검증한다.
    DocumentViewPane Pane;
    Pane.resize(810,790);
    Pane.show();
    BookReader Reader(&Pane);
    QVERIFY(Reader.Configure(Config));
    QCoreApplication::processEvents();
    auto* Bar = Pane.findChild<QWidget*>("book.toolbar");
    QVERIFY(Bar && Bar->isVisible());
    QVERIFY(Bar->findChild<QAbstractButton*>("book.notes"));
    QVERIFY(!Reader.Snapshot()["ready"].toBool());
}

void bookReader_data()
{
    QTest::addColumn<QString>("Board");
    for (const auto* Id : {"Main","MainDark","Webtoon","ReadWide","ReadWideComic","VolEnd","Damaged","Pdf","Private","Last","Auto","Manual","Spread","Epub",
             "FinishKey","FinishWheel","FinishEdge","ManualKey","ManualWheel","ManualEdge",
             "Chapters","ChaptersOnly","WebPieces","WebEnd","WebSingle","WebSeries","Keys"})
        QTest::newRow(Id) << QString::fromLatin1(Id);
}
void bookReader()
{
    QFETCH(QString, Board);
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Assets = qEnvironmentVariable("HC_BOOK_ART");
    const auto Shots = qEnvironmentVariable("HC_BOOK_SHOTS");
    const bool Web = Board.startsWith("Web"), Pdf = Board == "Pdf", Damage = Board == "Damaged";
    const bool Chapters = Board.startsWith("Chapters");
    const bool Auto = Board == "Auto", Manual = Board.startsWith("Manual"), Last = Board == "Last";
    const bool End = Board == "VolEnd" || Last || Auto || Manual || Board.startsWith("Finish");
    const bool Private = Board == "Private";
    const int Count = Damage ? 142 : Web ? 84 : Pdf ? 32 : 186;
    const int Start = Web ? 22 : Pdf ? 23 : End ? Count - 1 : Board == "Spread" ? Count - 2 : 35;
    auto& Theme = fm::style::ThemeManager::instance();
    if (!Shots.isEmpty()) {
        // 실제 데스크톱 포인터는 건드리지 않고 offscreen 플랫폼의 가상 포인터만 옮긴다.
        if (QGuiApplication::platformName() == "offscreen") QCursor::setPos(-100, -100);
        Theme.setDesign(hc::theme::ProductDesign);
        Theme.install(*qApp);
        Theme.setUiFontPx(15);
        Theme.setScheme(Board == "MainDark" ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        QFont Font("Malgun Gothic");
        Font.setPixelSize(15);
        qApp->setFont(Font);
    }
    if (Board == "Epub" || Board == "ReadWide") {
        DocumentViewPane Pane;
        Pane.resize(Board == "ReadWide" ? 1574 : 810,790);
        Pane.show();
        BookReader Reader(&Pane);
        QVERIFY(Reader.Configure({{"version",1},{"volumeId","epub1"},{"binding","test"},{"kind","epub"}}));
        QCoreApplication::processEvents();
        auto* Bar = Pane.findChild<QWidget*>("book.toolbar");
        QVERIFY(Bar);
        QCOMPARE(Bar->height(),40);
        Pane.setFocus(Qt::OtherFocusReason);
        if (!Shots.isEmpty()) QVERIFY(Bar->grab().save(Shots + "/" + Board + "-viewer.png"));
        return;
    }
    TextInput Input;
    Input.viewId_ = Pdf ? "pdf" : "image";
    Input.path_ = Pdf ? Root.filePath("sample.pdf") : Root.path();
    if (Pdf) {
        if (Assets.isEmpty()) {
            Input.bytes_ = PdfFixture(Count);
            QVERIFY(Put(Input.path_,Input.bytes_));
        } else {
            const QImage Page(Assets + "/g-d24.png");
            QVERIFY(!Page.isNull());
            QPdfWriter Writer(Input.path_);
            Writer.setResolution(72);
            Writer.setPageSize(QPageSize(Page.size()));
            Writer.setPageMargins(QMarginsF());
            QPainter Painter(&Writer);
            for (int I = 0; I < Count; ++I) {
                if (I > 0) QVERIFY(Writer.newPage());
                if (I == Start || I == Start + 1) Painter.drawImage(QRect(0,0,Writer.width(),Writer.height()),
                    I == Start ? Page : QImage(Assets + "/g-d25.png"));
            }
            Painter.end();
        }
        if (!Assets.isEmpty()) Input.bytes_ = Read(Input.path_);
    } else {
        QImage Sample(480, Web ? 2000 : 680, QImage::Format_RGB32);
        Sample.fill(Qt::white);
        const auto Plain = Png(Sample);
        for (int I = 0; I < Count; ++I) {
            const auto Path = Root.filePath(QString("%1.png").arg(I + 1,3,10,QChar('0')));
            if (!Assets.isEmpty() && !Web && (I == Start || I == Start + 1 || I == 0)) {
                const auto Name = I == 0 ? "c-moon3.png" : QString("g-p%1.png").arg(35 + ((I+1-35)%6+6)%6);
                QVERIFY(QFile::copy(Assets + "/" + Name,Path));
            } else if (!Assets.isEmpty() && Web && (I == Start || I == Start + 1)) {
                QVERIFY(QImage(Assets + (I == Start ? "/w1.jpg" : "/g-w2.png")).save(Path));
            } else QVERIFY(Put(Path,Plain));
        }
        auto Source = OpenImageBook(Root.path());
        QVERIFY(Source.HasValue());
        Input.book_ = Source.Value();
        if (Chapters) Input.book_->chapterStarts_ = {0,30,60,90};
        if (Damage) Input.book_->listingWarning_ = "image-recovery-partial-directory";
        Input.image_ = QImage(Input.book_->pages_[0].file_);
    }
    const bool Default = ComicDirection::Instance().RightToLeft();
    const auto Rtl = Private ? !Default : true;
    DocumentViewPane Pane;
    Pane.setProperty("hc.compactPreview",true);
    Pane.setProperty("hc.documentTab",true);
    Pane.resize(Board == "ReadWideComic" ? 1574 : 810, Damage ? 446 : 790);
    QVERIFY(Pane.Load(Input,false,false));
    Pane.show();
    QJsonObject Position{{"page",Start},{"pageCount",Damage ? 190 : Count},{"relative",Web && Assets.isEmpty() ? .2 : 0.}};
    if (!Web && !Pdf && !Damage) {
        Position["pageId"] = "old";
        Position["pageName"] = Input.book_->pages_[Start].name_;
        Position["page"] = 0;
    }
    QJsonObject Next{{"volumeId","v4"},{"title","달빛 식당 4권"}};
    if (!Assets.isEmpty()) Next["cover"] = QString::fromLatin1(Read(Assets+"/c-moon4.png").toBase64());
    QJsonObject Config{{"kind",Pdf ? "pdf" : Web ? "webtoon" : "comic"},{"binding","b1"},{"version",1},
        {"title","달빛 식당 3권"},{"volumeId","v3"},{"position",Position},{"rtl",Rtl},{"rating",5},
        {"previous",QJsonObject{{"volumeId","v2"}}},{"askNext",!Auto},{"finishOnLastPage",!Manual},{"privateReading",Private}};
    if (Web && Board != "WebPieces") Config["episodic"] = true;
    if (!Last) Config["next"] = Next;
    if (Board == "ChaptersOnly" || Board == "WebSingle") {
        Config.remove("previous");
        Config.remove("next");
    }
    const auto Configure = [&] { return Pane.Execute({{"action","book.configure"},{"book",Config}})["accepted"].toBool(); };
    const auto State = [&] { return Pane.ViewState()["book"].toObject(); };
    const auto Find = [&](QString Name) { return Pane.findChild<QAbstractButton*>("book." + Name); };
    QVERIFY(State().isEmpty());
    Pane.setProperty("hc.documentTab",false);
    QVERIFY(!Configure());
    QVERIFY(!Pane.findChild<QWidget*>("book.toolbar"));
    Pane.setProperty("hc.documentTab",true);
    Config["version"] = 2;
    QVERIFY(!Configure());
    Config["version"] = 1;
    const auto Kind = Config.value("kind");
    Config["kind"] = "epub";
    QVERIFY(!Configure());
    QVERIFY(State().isEmpty());
    Config["kind"] = Kind;
    QVERIFY(Configure());
    if (Private) {
        QTRY_COMPARE(Pane.ViewState()["reading"].toObject()["presentedPage"].toInt(-1),0);
        QVERIFY(!State().contains("position"));
        QVERIFY(State()["privateReading"].toBool());
        QCOMPARE(ComicDirection::Instance().RightToLeft(), Default);
        return;
    }
    if (Damage) {
        QVERIFY(!State()["ready"].toBool());
        QVERIFY(Find("readPartial"));
        auto* Message = Pane.findChild<QLabel*>("book.damageMessage");
        QVERIFY(Message && Message->text().contains("1–142쪽"));
        QTRY_VERIFY(Message->height() >= Message->heightForWidth(Message->width()));
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(State()["ready"].toBool(),15000);
        QCOMPARE(State()["position"].toObject()["page"].toInt(-1),Start);
        if (!Web && !Pdf && !End) QCOMPARE(State()["position"].toObject()["lastPage"].toInt(),Start+1);
        if (Web && Assets.isEmpty()) QVERIFY(qAbs(State()["position"].toObject()["relative"].toDouble()-.2)<.01);
        if (Pdf) QCOMPARE(State()["position"].toObject()["progress"].toDouble(),.75);
        QVERIFY(Find("fullscreen"));
        QVERIFY(Find("fullscreen")->geometry().right() < Pane.width());
    }
    auto* View = Pane.findChild<ImageReadingView*>();
    const auto WheelDown = [&] {
        const QPointF At(100,100);
        QWheelEvent Wheel(At, View->viewport()->mapToGlobal(At), {}, {0,-120},
            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(View->viewport(), &Wheel);
    };
    if (Board == "Keys") {
        using namespace hc::document;
        DocumentShortcutRouter Router(&Pane);
        Router.SetFallback([&](QWidget* Focus, QKeyEvent* Key) { return BookReader::From(&Pane)->HostKey(Focus, Key); });
        Router.SetEligibility([](const QString& Id,QWidget*) { return Id == "epub.next-chapter"; });
        QAction Chapter(&Pane);
        Router.Register("epub.next-chapter",&Chapter);
        QSignalSpy Trigger(&Chapter,&QAction::triggered);
        QVERIFY(Router.Apply({}).isEmpty());
        const auto Mods = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
        Config["hostShortcuts"] = QJsonObject{{"Ctrl+Alt+Shift+Right","hc.panel.focusRight"},
            {"Ctrl+Alt+Right","hc.panel.focusLeft"},{"F4","hc.file.edit"}};
        QVERIFY(Configure());
        QTest::keyClick(View,Qt::Key_Right,Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(Trigger.count(),1);
        QLineEdit Entry(&Pane);
        Entry.show();
        Entry.setFocus();
        QTest::keyClick(&Entry,Qt::Key_F4);
        View->setFocus();
        QKeyEvent Repeat(QEvent::KeyPress,Qt::Key_Right,Mods,{},true);
        QCoreApplication::sendEvent(View,&Repeat);
        QVERIFY(!State().contains("event"));
        QTest::keyClick(View,Qt::Key_Right,Mods);
        const auto First = State()["event"].toObject();
        QCOMPARE(First["action"].toString(),"book.command");
        QCOMPARE(First["commandId"].toString(),"hc.panel.focusRight");
        QCoreApplication::sendEvent(View,&Repeat);
        Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",First["seq"]}}}});
        QVERIFY(!State().contains("event"));
        Config["hostShortcuts"] = QJsonObject{};
        QVERIFY(Configure());
        QTest::keyClick(View,Qt::Key_Right,Mods);
        QVERIFY(!State().contains("event"));
        return;
    }
    if (Board == "WebSingle" || Board == "WebSeries") {
        const auto At = [&] { return State()["position"].toObject()["page"].toInt(-1); };
        QTest::keyClick(View,Qt::Key_BracketRight);
        QTRY_COMPARE(At(),Start+1);
        Find("next")->click();
        QTRY_COMPARE(At(),Start+2);
        QTest::keyClick(View,Qt::Key_BracketLeft);
        QTRY_COMPARE(At(),Start+1);
        Find("previous")->click();
        QTRY_COMPARE(At(),Start);
        QVERIFY(!State().contains("event"));
        for (int Sign : {-1,1}) {
            View->GoTo(Sign < 0 ? 0 : Count-1);
            QTRY_COMPARE(At(),Sign < 0 ? 0 : Count-1);
            const auto Series = Board == "WebSeries";
            QCOMPARE(Find(Sign < 0 ? "previous" : "next")->isEnabled(),Series);
            QTest::keyClick(View,Sign < 0 ? Qt::Key_BracketLeft : Qt::Key_BracketRight);
            QCOMPARE(State().contains("event"),Series);
            if (Series) {
                const auto Event = State()["event"].toObject();
                QCOMPARE(Event["direction"].toInt(),Sign);
                Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",Event["seq"]}}}});
            }
        }
        return;
    }
    if (Chapters) {
        QVERIFY(Find("volumeLeft")->isEnabled());
        QVERIFY(Find("volumeRight")->isEnabled());
        QTest::keyClick(View,Qt::Key_BracketRight);
        QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),60);
        Find("volumeRight")->click();
        QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),30);
        QTest::keyClick(View,Qt::Key_BracketLeft);
        QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),0);
        QCOMPARE(Find("volumeRight")->isEnabled(), Board != "ChaptersOnly");
        View->GoTo(60);
        QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),60);
        Find("volumeLeft")->click();
        QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),90);
        QVERIFY(!State().contains("event"));
        QCOMPARE(Find("volumeLeft")->isEnabled(), Board != "ChaptersOnly");
        QTest::keyClick(View,Qt::Key_BracketRight);
        if (Board == "ChaptersOnly") QVERIFY(!State().contains("event"));
        else QCOMPARE(State()["event"].toObject()["direction"].toInt(),1);
        return;
    }
    if (Web) {
        QCOMPARE(Find("previous")->accessibleName(),Board == "WebPieces" ? "이전 쪽" : "이전 화");
        QCOMPARE(Find("next")->accessibleName(),Board == "WebPieces" ? "다음 쪽" : "다음 화");
        if (Board == "WebEnd") {
            View->GoTo(Count - 1,1.);
            QTRY_VERIFY(State()["finished"].toBool());
            QVERIFY(!Find("shelf"));
            WheelDown();
            QVERIFY(Find("shelf"));
            return;
        }
    }
    if (Board == "Spread") {
        QCOMPARE(State()["position"].toObject()["lastPage"].toInt(), Count - 1);
        QVERIFY(State()["finished"].toBool());
        QCOMPARE(State()["event"].toObject()["action"].toString(), "book.end");
        QVERIFY(!Find("shelf"));
        Find("previous")->click(); // RTL에서 왼쪽이 다음 쪽
        QVERIFY(Find("shelf"));
        QVERIFY(Pane.Execute({{"action","escape"}})["accepted"].toBool());
        QCOMPARE(State()["position"].toObject()["page"].toInt(), Start);
        QVERIFY(!Pane.Execute({{"action","escape"}})["accepted"].toBool());
        return;
    }
    if (End) {
        QCOMPARE(State()["finished"].toBool(), !Manual);
        QVERIFY(!Find("shelf"));
        if (Manual) QVERIFY(!State().contains("event"));
        else QCOMPARE(State()["event"].toObject()["action"].toString(),"book.end");
        if (Auto) {
            const auto Before = State()["event"].toObject();
            Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",Before["seq"]}}}});
            QVERIFY(!State().contains("event"));
        }
        if (Board.endsWith("Wheel")) WheelDown();
        else if (Board.endsWith("Edge")) QTest::mouseClick(View->viewport(),Qt::LeftButton,Qt::NoModifier,QPoint(10,180));
        else if (Board.endsWith("Key")) QTest::keyClick(View,Qt::Key_PageDown);
        else Pane.Execute({{"action","reading.next"}});
        QVERIFY(State()["finished"].toBool());
        if (Auto) {
            QVERIFY(!Find("shelf"));
            QCOMPARE(State()["event"].toObject()["action"].toString(),"book.step");
            return;
        }
        auto* Card = Pane.findChild<QWidget*>("book.end");
        QVERIFY(Card);
        QTRY_VERIFY(Card->hasFocus());
        if (Board.endsWith("Key") || Board.endsWith("Wheel") || Board.endsWith("Edge") || Last) {
            const auto Event = State()["event"].toObject();
            QCOMPARE(Event["action"].toString(),"book.end");
            Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",Event["seq"]}}}});
            if (Board.endsWith("Edge")) Find("next")->click();
            else QTest::keyClick(Card,Board.endsWith("Key") ? Qt::Key_Escape : Qt::Key_PageUp);
            QVERIFY(Card->isHidden());
            QTRY_VERIFY(View->hasFocus());
            QCOMPARE(State()["position"].toObject()["page"].toInt(-1),Count - 1);
            QVERIFY(State()["finished"].toBool());
            QTest::keyClick(View,Qt::Key_Space);
            QVERIFY(!State().contains("event"));
            auto* Current = QApplication::focusWidget();
            QVERIFY(Current && Current->objectName() == "book.end");
            QTest::keyClick(Current,Qt::Key_Return);
            QCOMPARE(State()["event"].toObject()["action"].toString(),Last ? "book.shelf" : "book.step");
            return;
        }
    }
    if (!Shots.isEmpty() && !Manual && Board != "WebPieces") {
        if (!End) Pane.Focus();
        QTest::qWait(200);
        QVERIFY(Pane.grab().save(Shots + "/" + Board + "-viewer.png"));
    }
    if (Damage) {
        auto* Card = Pane.findChild<QWidget*>("book.damaged");
        QVERIFY(Card);
        auto Buttons = Card->findChildren<QAbstractButton*>();
        const auto Request = [&](const QString& Name, const QString& Action) {
            for (auto* Button : Buttons) if (Button->text() == Name) Button->click();
            const auto Event = State()["event"].toObject();
            QCOMPARE(Event["action"].toString(),Action);
            Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"binding","b1"},{"volumeId","v3"},{"ack",Event["seq"]}}}});
        };
        Request("다시 읽기","book.retry");
        Request("책이 있는 폴더 열기","book.folder");
        Find("readPartial")->click();
        QTRY_VERIFY(State()["ready"].toBool());
        QVERIFY(!State()["finished"].toBool());
    } else if (End) {
        QVERIFY(State()["finished"].toBool());
        const auto Event = State()["event"].toObject();
        QCOMPARE(Event["action"].toString(), "book.end");
        QVERIFY(Find("shelf"));
        QVERIFY(Find("readNext"));
        Find("rate3")->setFocus();
        QTRY_VERIFY(Find("rate3")->hasFocus());
        QTest::keyClick(Find("rate3"),Qt::Key_Return);
        Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",Event["seq"]}}}});
        QCOMPARE(State()["event"].toObject()["action"].toString(),"book.rate");
        const auto RateSeq = State()["event"].toObject()["seq"];
        Pane.Execute({{"action","book.ack"},{"book",QJsonObject{{"volumeId","v3"},{"binding","b1"},{"ack",RateSeq}}}});
        Find("shelf")->setFocus();
        QTRY_VERIFY(Find("shelf")->hasFocus());
        QTest::keyClick(Find("shelf"),Qt::Key_Return);
        QCOMPARE(State()["event"].toObject()["action"].toString(),"book.shelf");
    } else if (Pdf || Web) {
        QVERIFY(Pane.findChild<QWidget*>("book.bottom")->isHidden());
        if (Pdf) Find("next")->click();
        else Pane.findChild<ImageReadingView*>()->GoTo(Start + 1,.1);
        QTRY_COMPARE_WITH_TIMEOUT(State()["position"].toObject()["page"].toInt(-1),Start+1,15000);
        QVERIFY(State()["position"].toObject()["progress"].toDouble() > double(Start+1) / Count);
        QVERIFY(Pane.CanRunViewCommand("image.volumePrevious"));
        QVERIFY(Pane.RunViewCommand("image.volumePrevious"));
        if (Config["episodic"].toBool()) {
            QTRY_COMPARE(State()["position"].toObject()["page"].toInt(-1),Start);
            QVERIFY(!State().contains("event"));
        } else QCOMPARE(State()["event"].toObject()["direction"].toInt(),-1);
    } else {
        auto* Slider = Pane.findChild<QSlider*>("book.slider");
        QVERIFY(Slider && Slider->isRightToLeft());
        QCOMPARE(Find("volumeLeft")->text(), "다음 권");
        Find("direction")->click();
        QTRY_VERIFY(!Slider->isRightToLeft());
        QCOMPARE(Find("volumeLeft")->text(), "이전 권");
        QCOMPARE(ComicDirection::Instance().RightToLeft(),Default);
        QCOMPARE(State()["event"].toObject()["action"].toString(),"book.direction");
        Config["position"] = QJsonObject{{"page",3}};
        QVERIFY(Configure());
        QCOMPARE(Pane.ViewState()["reading"].toObject()["page"].toInt(),Start);
        Config["binding"] = "b2";
        QVERIFY(Configure());
        QTRY_VERIFY(State()["ready"].toBool());
        QCOMPARE(State()["position"].toObject()["page"].toInt(),3);
        QVERIFY(!State().contains("event"));
        QVERIFY(View);
        QTest::keyClick(View,Qt::Key_BracketRight);
        QCOMPARE(State()["event"].toObject()["direction"].toInt(),1);
        Config["binding"] = "b1";
        QVERIFY(!Configure());
    }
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
