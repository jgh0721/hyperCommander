#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/previewController.hpp"
#include "core/searchText.hpp"
#include "widgets/searchStyle.hpp"
#include "widgets/settingsDialog.hpp"
#include "widgets/previewPane.hpp"
#include "widgets/refineBar.hpp"
#include "widgets/resultView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/inputGate.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/qtViewerSurface.hpp"

/// 외부 라이브러리
#include <fmdock/DockManager.h>
#include <fmdock/DockWidget.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QApplication>
#include <QLabel>
#include <QImageReader>
#include <QDialog>
#include <QCryptographicHash>
#include <QMenu>
#include <QPainter>
#include <QPdfWriter>
#include <QToolButton>
#include <QWheelEvent>
#include <QtCore/private/qzipreader_p.h>
#include "../../tests/document/fixtures/office/officeWorkbook.hpp"

using namespace hc::search;
using namespace fm::dock;

namespace
{
    // 별도 프로세스가 호출자의 실제 HyperViewer 프로필을 읽거나 바꾸지 않게 한다.
    class ViewerProfile
    {
    public:
        explicit ViewerProfile(const QString& Root)
        {
            saved_.insert("HC_VIDEO_PATTERN_TEST", qgetenv("HC_VIDEO_PATTERN_TEST"));
            qputenv("HC_VIDEO_PATTERN_TEST", "1");
            for (const auto* Key : {"LOCALAPPDATA","APPDATA","TEMP","TMP"}) {
                saved_.insert(Key,qgetenv(Key));
                const auto Path = QDir(Root).filePath(Key);
                QDir().mkpath(Path);
                qputenv(Key,QDir::toNativeSeparators(Path).toLocal8Bit());
            }
        }
        ~ViewerProfile()
        {
            for (auto I = saved_.cbegin(); I != saved_.cend(); ++I) {
                if (I.value().isNull()) qunsetenv(I.key().constData());
                else qputenv(I.key().constData(),I.value());
            }
        }
    private:
        QMap<QByteArray,QByteArray> saved_;
    };

    // 실제 OOXML 패키지의 본문을 세 쪽으로 구성하고 발표 자료에는 열두 장을 덧붙인다.
    void makeOfficeSamples(const QDir& Root)
    {
        hc::test::MakeOfficeWorkbook(Root.filePath("2026 1분기 실적.xlsx"));
        QZipReader Word(QFINDTESTDATA("../../tests/document/fixtures/office/sample.docx"));
        QZipWriter Doc(Root.filePath("회의록 2026-12-18.docx"));
        for (const auto& Part : Word.fileInfoList()) {
            if (!Part.isFile) continue;
            auto Data = Word.fileData(Part.filePath);
            if (Part.filePath == "word/document.xml") {
                const auto Begin = Data.indexOf("<w:body>");
                const auto End = Data.lastIndexOf("<w:sectPr");
                QVERIFY(Begin > 0 && End > Begin);
                QByteArray Body("<w:body>");
                for (int I = 1; I <= 3; ++I) {
                    Body += "<w:p>";
                    if (I > 1) Body += "<w:pPr><w:pageBreakBefore/></w:pPr>";
                    Body += QString("<w:r><w:t>2026 회의록 · %1</w:t></w:r></w:p>").arg(I).toUtf8();
                }
                Data.replace(Begin,End-Begin,Body);
            }
            Doc.addFile(Part.filePath,Data);
        }
        Doc.close();
        QCOMPARE(Doc.status(),QZipWriter::NoError);
        QZipReader Slides(QFINDTESTDATA("../../tests/document/fixtures/office/sample.pptx"));
        QZipWriter Deck(Root.filePath("2026 송년회.pptx"));
        QByteArray Types,Ids,Links;
        for (int I = 13; I <= 24; ++I) {
            Types += QString(R"(<Override PartName="/ppt/slides/slide%1.xml" ContentType="application/vnd.openxmlformats-officedocument.presentationml.slide+xml"/>)").arg(I).toUtf8();
            Ids += QString(R"(<p:sldId id="%1" r:id="extra%2"/>)").arg(300+I).arg(I).toUtf8();
            Links += QString(R"(<Relationship Id="extra%1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide" Target="slides/slide%1.xml"/>)").arg(I).toUtf8();
            for (auto Part : {"ppt/slides/slide%1.xml","ppt/slides/_rels/slide%1.xml.rels"})
                Deck.addFile(QString(Part).arg(I),Slides.fileData(QString(Part).arg(I-12)));
        }
        for (const auto& Part : Slides.fileInfoList()) {
            if (!Part.isFile) continue;
            auto Data = Slides.fileData(Part.filePath);
            if (Part.filePath == "[Content_Types].xml") Data.replace("</Types>",Types+"</Types>");
            if (Part.filePath == "ppt/presentation.xml") Data.replace("</p:sldIdLst>",Ids+"</p:sldIdLst>");
            if (Part.filePath == "ppt/_rels/presentation.xml.rels") Data.replace("</Relationships>",Links+"</Relationships>");
            Deck.addFile(Part.filePath,Data);
        }
        Deck.close();
        QCOMPARE(Deck.status(),QZipWriter::NoError);
    }

    void makePdf(const QString& Path)
    {
        QPdfWriter Pdf(Path);
        Pdf.setTitle(QFileInfo(Path).baseName());
        Pdf.setResolution(96);
        QPainter Painter(&Pdf);
        for (int I = 0; I < 12; ++I) {
            if (I) Pdf.newPage();
            Painter.setFont(QFont("Malgun Gothic",28,QFont::Bold));
            Painter.drawText(44,96,QFileInfo(Path).baseName());
            Painter.setFont(QFont("Malgun Gothic",14));
            Painter.drawText(44,145,"HyperCommander · 기획팀 · 2026-12");
            Painter.drawText(44,210,QString("사업 목표와 분기별 추진 계획 · %1").arg(I+1));
            Painter.drawText(44,250,"파일 검색과 문서 미리 보기 개선 과제를 정리했습니다.");
        }
    }

    void verifyCompact(QtViewerSurface* Surface)
    {
        QVERIFY(Surface);
        const auto Info = Surface->CurrentDocument();
        qInfo() << "compact" << Info.kind_ << "visible chrome" << Info.visibleChrome_
            << "DPR" << Info.devicePixelRatio_ << Surface->devicePixelRatioF()
            << Info.current_ << Info.total_ << Info.imageFormat_ << Info.imageSize_ << Info.encoding_;
        QVERIFY(Info.compact_);
        const auto* Plugin = Surface->findChild<QtPluginViewerSurface*>();
        QVERIFY(Plugin);
        const auto Documents = Plugin->Details().documentState_["documents"].toArray();
        QCOMPARE(Documents.size(),1);
        const auto Record = Documents.first().toObject();
        QVERIFY(!Record["canSave"].toBool() && !Record["canSaveAs"].toBool() && !Record["dirty"].toBool());
        if (Info.kind_ == "text") QVERIFY(Record["view"].toObject()["readOnly"].toBool());
        QCOMPARE(Info.visibleChrome_,QStringList{});
        QCOMPARE(Info.devicePixelRatio_,Surface->devicePixelRatioF());
        if (Info.kind_ == "pdf" || Info.kind_ == "image") QVERIFY(Info.fitted_);
    }

    HWND previewChild(QWidget& Window)
    {
        auto* Anchor = Window.findChild<QWidget*>("hc.wlx.native-parent");
        if (!Anchor || !Anchor->isVisible()) return nullptr;
        const auto Parent = reinterpret_cast<HWND>(Anchor->winId());
        for (auto Child = GetWindow(Parent,GW_CHILD); Child; Child = GetWindow(Child,GW_HWNDNEXT))
            if (IsWindowVisible(Child)) return Child;
        return nullptr;
    }

    // QWidget::grab에는 별도 프로세스의 자식 창이 빠진다. 해당 창에만 실제 렌더링을 요청한다.
    QImage captureChild(HWND Child)
    {
        RECT Box{};
        GetClientRect(Child,&Box);
        BITMAPINFO Bitmap{};
        auto& Info = Bitmap.bmiHeader;
        Info.biSize = sizeof(Info);
        Info.biWidth = Box.right;
        Info.biHeight = -Box.bottom;
        Info.biPlanes = 1;
        Info.biBitCount = 32;
        HDC Dc = CreateCompatibleDC(nullptr);
        void* Bits = nullptr;
        auto Dib = CreateDIBSection(Dc,&Bitmap,DIB_RGB_COLORS,&Bits,nullptr,0);
        auto Previous = SelectObject(Dc,Dib);
        QImage Image;
        if (Bits && PrintWindow(Child,Dc,PW_CLIENTONLY | PW_RENDERFULLCONTENT))
            Image = QImage(static_cast<uchar*>(Bits),Box.right,Box.bottom,QImage::Format_RGB32).copy();
        SelectObject(Dc,Previous);
        DeleteObject(Dib);
        DeleteDC(Dc);
        return Image;
    }

}

void WindowTests::viewerModes()
{
    if (QGuiApplication::platformName() != "windows") QSKIP("Native viewer requires a Windows desktop");
    using namespace hc;
    using namespace hc::storage;
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    ViewerProfile Profile(Root.path());
    settings::Repository Settings(Root.path());
    const auto Catalog = document::BuildDocumentHandlerCatalog(Settings,QCoreApplication::applicationDirPath());
    const auto& Target = Catalog.targets_.at("builtin.hyperviewer");
    const QtViewerSurface::PluginViewerChoice Viewer{"builtin.hyperviewer","HyperViewer",Target.plugin_,{}};
    QWidget Window;
    Window.resize(580,680);
    QtViewerHost Host(&Window,[&] { return MakeNativeMaterializer(Root.path().toStdString()); });
    auto* Surface = Host.CreateSurface(&Window);
    Surface->setGeometry(Window.rect());
    Window.show();
    makePdf(Root.filePath("test.pdf"));
    QImage Photo(370,270,QImage::Format_RGB32);
    Photo.fill(Qt::blue);
    QVERIFY(Photo.save(Root.filePath("test.jpg")));
    QFile File(Root.filePath("test.txt"));
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.write("간결 표시 · UTF-8");
    File.close();
    QFile Movie(Root.filePath("test.mp4"));
    QVERIFY(Movie.open(QIODevice::WriteOnly));
    Movie.write("preview test");
    Movie.close();
    QStringList Samples{"pdf","jpg","txt","mp4"};
    if (QFileInfo::exists(QCoreApplication::applicationDirPath()+"/HyperEditorWeb.exe")) {
        hc::test::MakeOfficeWorkbook(Root.filePath("test.xlsx"));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../tests/document/fixtures/office/sample.docx"),Root.filePath("test.docx")));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../tests/document/fixtures/office/sample.pptx"),Root.filePath("test.pptx")));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../HyperEditor/resources/templates/blank.hwpx"),Root.filePath("test.hwpx")));
        Samples << "xlsx" << "docx" << "pptx" << "hwpx";
    }
    auto Provider = MakeNativeReadProvider(LocatorKind::Local);
    QSignalSpy Changed(Surface,&QtViewerSurface::DocumentInfoChanged);
    QSignalSpy Failed(Surface,&QtViewerSurface::Failed);
    for (const auto& Sample : Samples) {
        const auto Path = Root.filePath("test."+Sample);
        for (bool Compact : {false,true}) {
            qInfo() << "opening" << Sample << Compact;
            auto Entry = Provider->Resolve({LocatorKind::Local,Path.toStdString()},{}).get();
            QVERIFY(Entry.HasValue());
            auto Source = std::make_shared<ProviderContentSource>(Provider,Entry.Value());
            if (Compact) Surface->OpenPreview(Source,{Viewer},QtViewerSurface::PreviewMode::Compact);
            else Surface->OpenPreview(Source,{Viewer});
            QTRY_VERIFY_WITH_TIMEOUT(!Failed.isEmpty() || (Surface->IsReady() && previewChild(Window)),20000);
            if (!Failed.isEmpty()) QFAIL(qPrintable(Failed.first().first().toString()));
            QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().compact_,Compact,5000);
            const bool Office = Sample == "xlsx" || Sample == "docx" || Sample == "pptx";
            if (Office && Compact) QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().current_,1,15000);
            const auto Info = Surface->CurrentDocument();
            QVERIFY(!Info.kind_.isEmpty());
            if (Sample == "mp4") QCOMPARE(Info.kind_, "video");
            QCOMPARE(Info.devicePixelRatio_,Window.devicePixelRatioF());
            if (Compact) verifyCompact(Surface);
            if (Sample == "jpg") {
                // Metadata can be ready while the plugin still paints its opening banner.
                const auto Plugin = GetWindow(previewChild(Window),GW_CHILD);
                QVERIFY(Plugin);
                const auto Workspace = GetWindow(Plugin,GW_CHILD);
                QVERIFY(Workspace);
                QTRY_VERIFY_WITH_TIMEOUT(IsWindowVisible(Workspace),5000);
                QVERIFY(GetWindowLongPtrW(Workspace,GWL_STYLE) & WS_CHILD);
                RECT Frame{}, Content{};
                QVERIFY(GetClientRect(GetParent(Workspace),&Frame));
                QVERIFY(GetWindowRect(Workspace,&Content));
                QVERIFY(qAbs(Content.right - Content.left - Frame.right) <= 1);
                QVERIFY(qAbs(Content.bottom - Content.top - Frame.bottom) <= 1);
            }
            if (Office) {
                QCOMPARE(Info.total_,Compact ? (Sample == "xlsx" ? 3 : Sample == "docx" ? 5 : 12) : 0);
                if (Compact) {
                    auto* Anchor = Window.findChild<QWidget*>("hc.wlx.native-parent");
                    QVERIFY(Anchor);
                    const auto Mods = Sample == "xlsx" ? Qt::ControlModifier : Qt::NoModifier;
                    QTest::keyClick(Anchor,Qt::Key_PageDown,Mods);
                    QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().current_,2,5000);
                    QTest::keyClick(Anchor,Qt::Key_PageUp,Mods);
                    QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().current_,1,5000);
                }
            }
            if (Sample == "jpg") {
                QCOMPARE(Info.imageFormat_,"JPEG");
                QCOMPARE(Info.imageSize_,Photo.size());
            }
            if (Sample == "pdf") {
                QCOMPARE(Info.current_,1);
                QCOMPARE(Info.total_,12);
                if (Compact) {
                    auto* Plugin = Surface->findChild<QtPluginViewerSurface*>();
                    const auto Id = Plugin->Details().documentState_["activeDocumentId"].toString();
                    for (auto Action : {"pdf.annotate","saveAs"}) {
                        const auto Sent = Plugin->SendDocument({{"action",Action},{"documentId",Id}});
                        QVERIFY(Sent.HasValue());
                        QTRY_VERIFY(Plugin->Details().commandSequence_ >= Sent.Value());
                        const auto Error = Plugin->Details().commandError_;
                        QVERIFY(Error && Error->code_ == "document-edit-unavailable");
                    }
                }
            }
            if (Sample == "txt") QCOMPARE(Info.encoding_,"UTF-8");
            const auto Folder = qEnvironmentVariable("HC_SRH_CAPTURE");
            if (!Folder.isEmpty()) {
                QTest::qWait(600);
                QVERIFY(captureChild(previewChild(Window)).save(Folder+(Compact ? "/compact-" : "/default-")+Sample+".png"));
            }
        }
    }
    Surface->Close();
    Host.CloseAll();
    QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(),15000);
    QVERIFY(Changed.size() >= Samples.size()*2);
}

void WindowTests::signedViewerRoutes()
{
    using namespace hc;
    using namespace hc::storage;
    const auto Fixtures = qEnvironmentVariable("HC_SRH_IMAGE_FIXTURES");
    if (Fixtures.isEmpty() || QGuiApplication::platformName() != "windows") QSKIP("Signed viewer and image samples required");
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    ViewerProfile Profile(Root.path());
    settings::Repository Settings(Root.path());
    const auto Catalog = document::BuildDocumentHandlerCatalog(Settings,QCoreApplication::applicationDirPath());
    const auto& Target = Catalog.targets_.at("builtin.hyperviewer");
    const QtViewerSurface::PluginViewerChoice Viewer{"builtin.hyperviewer","HyperViewer",Target.plugin_,{}};
    QWidget Window;
    Window.resize(580,680);
    QtViewerHost Host(&Window,[&] { return MakeNativeMaterializer(Root.path().toStdString()); },
        [&]{ return std::vector{Viewer}; },[]{ return QtViewerSurface::PluginViewerSelectionMode::Force; });
    auto* Surface = Host.CreateSurface(&Window);
    Surface->setGeometry(Window.rect());
    Window.show();
    auto Provider = MakeNativeReadProvider(LocatorKind::Local);
    for (const auto Ext : {"dds","jp2","jxl","pcx","psd","qoi","heic","heif","avif"}) {
        const auto Path = Fixtures+"/image."+Ext;
        QImageReader Reader(Path);
        const auto Image = Reader.read().convertToFormat(QImage::Format_RGBA8888);
        QVERIFY2(!Image.isNull(),qPrintable(Reader.errorString()));
        const auto Hash = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(Image.constBits()),
            Image.sizeInBytes()), QCryptographicHash::Sha256).toHex();
        for (const auto Mode : {QtViewerSurface::PreviewMode::Default,QtViewerSurface::PreviewMode::Compact}) {
            auto Entry = Provider->Resolve({LocatorKind::Local,Path.toStdString()},{}).get();
            QVERIFY(Entry.HasValue());
            QSignalSpy Failed(Surface,&QtViewerSurface::Failed);
            Surface->OpenPreview(std::make_shared<ProviderContentSource>(Provider,Entry.Value()),{Viewer},Mode);
            QTRY_VERIFY_WITH_TIMEOUT(!Failed.isEmpty() || (Surface->IsReady() && previewChild(Window)),20000);
            if (!Failed.isEmpty()) QFAIL(qPrintable(Failed.first().first().toString()));
            QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().imageSize_,Image.size(),8000);
            QCOMPARE(Surface->CurrentDocument().kind_,"image");
            QCOMPARE(Surface->CurrentDocument().compact_,Mode == QtViewerSurface::PreviewMode::Compact);
            qInfo() << "decoded" << Ext << Surface->CurrentDocument().imageFormat_ << Surface->CurrentDocument().compact_ << Image.size() << Hash;
        }
    }
    Surface->Close();
    Host.CloseAll();
    QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(),15000);
    for (const auto Ext : {"xlsx","docx","pptx","hwpx","hwp"}) {
        const auto Path = Fixtures+"/document."+Ext;
        auto Entry = Provider->Resolve({LocatorKind::Local,Path.toStdString()},{}).get();
        QVERIFY2(Entry.HasValue(),qPrintable(Path));
        const auto Source = std::make_shared<ProviderContentSource>(Provider,Entry.Value());
        for (const auto Mode : {"quick","full","detached"}) {
            qInfo() << "document" << Mode << Ext;
            QPointer<QDialog> Dialog;
            auto* Active = Surface;
            if (QByteArrayView(Mode) == "quick") Surface->OpenPreview(Source,{Viewer});
            else if (QByteArrayView(Mode) == "full") Surface->Open(Source);
            else {
                Dialog = Host.OpenFull(Source);
                QVERIFY(Dialog);
                Active = Dialog->findChild<QtViewerSurface*>();
            }
            QVERIFY(Active);
            QTRY_VERIFY_WITH_TIMEOUT(Active->IsReady() && Active->CurrentDocument().kind_ == Ext,20000);
            QVERIFY(!Active->CurrentDocument().compact_);
            QCOMPARE(Active->CurrentDocument().current_,0);
            if (Dialog) Dialog->close();
            else Surface->Close();
            Host.CloseAll();
            QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(),15000);
        }
    }
}

void WindowTests::officePositions()
{
    if (QGuiApplication::platformName() != "windows" || !QFileInfo::exists(QCoreApplication::applicationDirPath()+"/HyperEditorWeb.exe"))
        QSKIP("Windows desktop with qualified Office runtime required");
    for (const bool Dark : {false,true}) {
        WindowFixture Fixture;
        ViewerProfile Profile(Fixture.dir_.path());
        auto Services = Fixture.Services(Dark ? "main-dark" : "main-default");
        Services.viewerConfig_ = Fixture.dir_.path();
        makeOfficeSamples(QDir(Fixture.dir_.path()));
        Services.previewSource_ = [&](const auto& File) { return Fixture.dir_.filePath(FileName(File)); };
        SearchWindow Window(Services);
        Window.resize(1440,900);
        Window.move(0,0);
        Window.Present({Launch::Action::Show,"2026 ext:xlsx;docx;pptx"});
        QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
        auto* Pane = Window.findChild<PreviewPane*>();
        auto* Controller = Pane->findChild<PreviewController*>();
        auto* Label = Pane->findChild<QLabel*>("pvFormat");
        const auto& Rows = Window.Session()->Cache().Rows();
        QList<int> Targets;
        for (auto Name : {"2026 1분기 실적.xlsx","회의록 2026-12-18.docx","2026 송년회.pptx"}) {
            const auto Row = std::find_if(Rows.begin(),Rows.end(),[&](const auto& Item){ return FileName(Item.path_) == Name; });
            QVERIFY(Row != Rows.end());
            Targets << int(Row-Rows.begin());
            Window.Select(Targets.last());
            const auto Ext = QFileInfo(Name).suffix();
            const auto Format = Ext == "xlsx" ? QString("시트 %1 / 3 · Excel") :
                Ext == "docx" ? QString("%1 / 3 쪽 · Word 문서") : QString("%1 / 24 슬라이드 · PowerPoint");
            QTRY_COMPARE_WITH_TIMEOUT(Label->text(),Format.arg(1),20000);
            verifyCompact(Pane->findChild<QtViewerSurface*>());
            auto* Anchor = Pane->findChild<QWidget*>("hc.wlx.native-parent");
            QVERIFY(Anchor && previewChild(Window));
            const auto Folder = qEnvironmentVariable("HC_SRH_CAPTURE");
            if (!Folder.isEmpty()) {
                QTest::qWait(650);
                auto Shot = Pane->grab();
                QPainter Painter(&Shot);
                Painter.drawImage(QRect(Anchor->mapTo(Pane,QPoint{}),Anchor->size()),captureChild(previewChild(Window)));
                Painter.end();
                QVERIFY(Shot.save(Folder+(Dark ? "/dark-" : "/light-")+Ext+".png"));
            }
            const auto Mods = Ext == "xlsx" ? Qt::ControlModifier : Qt::NoModifier;
            QTest::keyClick(Anchor,Qt::Key_PageDown,Mods);
            QTRY_COMPARE_WITH_TIMEOUT(Label->text(),Format.arg(2),5000);
            qInfo() << Dark << Window.devicePixelRatioF() << Format.arg(1) << Label->text();
            QTest::keyClick(Anchor,Qt::Key_PageUp,Mods);
            QTRY_COMPARE_WITH_TIMEOUT(Label->text(),Format.arg(1),5000);
        }
        for (int I = 0; I < 6; ++I) {
            Window.Select(Targets[I%Targets.size()]);
            QTest::qWait(120);
        }
        Window.hide();
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),15000);
    }
}

void WindowTests::previews_data()
{
    QTest::addColumn<QString>("id");
    for (auto Id : {"main-default","main-dark","preview-hidden","preview-fly","preview-first","preview-closed","both-hidden",
        "menu-pvmore","refine-open","refine-typing","refine-steps"}) QTest::newRow(Id) << QString(Id);
}

void WindowTests::previews()
{
    QFETCH(QString,id);
    if (QGuiApplication::platformName() != "windows") QSKIP("Native viewer requires a Windows desktop");
    WindowFixture Fixture;
    auto Services = Fixture.Services(id);
    // 상대 날짜 질의는 시험 당일 기준으로 평가하고, 대조 그림에 내보내는 FILETIME은 시안 기준일로 맞춘다.
    Services.open_ = [Open = Services.open_] {
        const auto Offset = QDate::currentDate().daysTo(QDate(2026,12,20))*864000000000LL;
        return [Read = Open(),Offset](Operation Op,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
            auto Reply = Read(Op,Input,Ticket,Stop);
            if (Reply.page_) for (auto& Row : Reply.page_->rows_) Row.modified_ = quint64(qint64(Row.modified_)+Offset);
            return Reply;
        };
    };
    QVERIFY(Fixture.dir_.isValid());
    ViewerProfile Profile(Fixture.dir_.path());
    Services.viewerConfig_ = Fixture.dir_.path();
    const bool Dark = id == "main-dark";
    const auto Name = id == "refine-steps" ? "2026 하반기 보고서.pdf" : id == "refine-typing" ? "2026 상반기 보고서.pdf" :
        Dark ? "2026 1분기 실적.xlsx" : "2026 사업계획서.pdf";
    if (Dark && !QFileInfo::exists(QCoreApplication::applicationDirPath()+"/HyperEditorWeb.exe"))
        QSKIP("XLSX requires a qualified Office runtime");
    const auto Path = Fixture.dir_.filePath(Name);
    if (Dark) hc::test::MakeOfficeWorkbook(Path);
    else makePdf(Path);
    QFile Sample(Path);
    QVERIFY(Sample.open(QIODevice::ReadWrite));
    // 원본 크기도 색인 행과 맞춘다. ZIP 주석과 PDF의 startxref 앞 빈 줄은 문서 내용에 영향을 주지 않는다.
    const auto RowsForSize = Example({}).rows_;
    for (const auto& Row : RowsForSize) {
        if (FileName(Row.path_) != Name) continue;
        auto Data = Sample.readAll();
        const auto Extra = qint64(Row.size_)-Data.size();
        QVERIFY(Extra >= 0);
        if (Dark) {
            QVERIFY(Extra <= 65535 && Data.endsWith(QByteArray(2,0)));
            Data[Data.size()-2] = char(Extra & 255);
            Data[Data.size()-1] = char(Extra >> 8);
            Data.append(QByteArray(Extra,' '));
        } else {
            const auto At = Data.lastIndexOf("startxref");
            QVERIFY(At > 0);
            Data.insert(At,QByteArray(Extra,'\n'));
        }
        QVERIFY(Sample.seek(0));
        QCOMPARE(Sample.write(Data),qint64(Row.size_));
        break;
    }
    QVERIFY(Sample.setFileTime(QDateTime(QDate(2026,11,2),QTime(9,10)),QFile::FileBirthTime));
    Sample.close();
    Services.previewSource_ = [&](const auto& File) { return Fixture.dir_.filePath(FileName(File)); };
    SearchWindow Window(Services);
    Window.resize(1440,900);
    Window.move(0,0);
    if (id == "main-default") {
        Window.Present({Launch::Action::Show,"content:2026"});
        QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
        auto* Model = Window.findChild<ResultView*>()->Model();
        QCOMPARE(Model->Heading(1),QString("일치한 내용"));
        QTest::keyClick(Window.findChild<SearchQueryEdit*>("query"),Qt::Key_1,Qt::AltModifier);
        QTRY_COMPARE(Model->Heading(1),QString("경로"));
    } else Window.Present({Launch::Action::Show,Dark ? "2026 ext:pdf;xlsx" : "2026"});
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
    auto* Manager = Window.findChild<DockManager*>();
    auto* Preview = Manager->findDockWidget("previewFrame");
    auto* Pane = Window.findChild<PreviewPane*>();
    auto* Controller = Pane->findChild<PreviewController*>();
    const bool Steps = id.startsWith("refine-");
    if (Steps) {
        auto* Bar = Window.findChild<RefineBar*>();
        Bar->Toggle();
        for (auto Text : id == "refine-steps" ? QStringList{"보고서","하반기"} : id == "refine-typing" ? QStringList{"보고"} : QStringList{}) {
            QInputMethodEvent Input;
            Input.setCommitString(Text);
            QApplication::sendEvent(Bar->Edit(),&Input);
            if (id == "refine-steps") QTest::keyClick(Bar->Edit(),Qt::Key_Return);
        }
    }
    const auto& Rows = Window.Session()->Cache().Rows();
    for (int I = 0; I < Rows.size(); ++I)
        if (FileName(Rows[I].path_) == Name) Window.Select(I);
    const bool Fly = id == "preview-fly" || id == "preview-first";
    if (id == "preview-fly") {
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
        QTest::qWait(250);
    }
    if (id == "both-hidden") QVERIFY(Manager->setAutoHidden(Manager->findDockWidget("filtersFrame"),true,SideBarLocation::Left));
    if (id == "preview-closed") Preview->toggleView(false);
    if (id == "preview-hidden" || Fly || id == "both-hidden")
        QVERIFY(Manager->setAutoHidden(Preview,true,SideBarLocation::Right));
    if (!Steps) Window.findChild<SearchQueryEdit*>("query")->clearFocus();
    if (Fly) {
        QTRY_VERIFY(!Pane->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),12000);
        QTest::qWait(200);
        Manager->expandAutoHide(Preview);
    }
    const bool Visible = Fly || (!id.startsWith("preview-") && id != "both-hidden");
    QTRY_COMPARE(Pane->isVisible(),Visible);
    QImage Native;
    if (Visible) {
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() || !Window.findChild<QLabel*>("pvEmpty")->isVisible() || !Window.findChild<QLabel*>("pvValue4")->text().isEmpty(),5000);
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() || Window.findChild<QLabel*>("pvEmpty")->isVisible(),16000);
        QVERIFY(Controller->Ready());
        QTRY_VERIFY(previewChild(Window));
        const auto Child = previewChild(Window);
        DWORD Pid = 0;
        GetWindowThreadProcessId(Child,&Pid);
        QVERIFY(Pid && Pid != GetCurrentProcessId());
        QTest::qWait(650);
        if (Fly) {
            // 사용자 데스크톱의 다른 창과 무관하게 도크 관리자 내부의 실제 HWND 순서를 검사한다.
            RECT Box{};
            GetWindowRect(Child,&Box);
            POINT Point{(Box.left+Box.right)/2,(Box.top+Box.bottom)/2};
            const auto Parent = reinterpret_cast<HWND>(Manager->winId());
            ScreenToClient(Parent,&Point);
            const auto Under = ChildWindowFromPointEx(Parent,Point,CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
            QVERIFY(Under && Under != Parent && IsChild(Under,Child));
        }
        const auto Painted = [&] {
            const auto Target = previewChild(Window);
            if (!Target) return false;
            Native = captureChild(Target);
            if (Native.isNull()) return false;
            const auto First = Native.pixel(0,0);
            for (int Y = 1; Y < Native.height(); Y += 4)
                for (int X = 1; X < Native.width(); X += 4)
                    if (Native.pixel(X,Y) != First) return true;
            return false;
        };
        if (!Painted()) {
            QTest::qWait(900);
            QVERIFY(Painted());
        }
        verifyCompact(Pane->findChild<QtViewerSurface*>());
        qInfo() << "viewer pid" << Pid << Native.size() << Pane->Current().path_ << Window.findChild<QLabel*>("pvEngine")->text();
    }
    QMenu* Menu = nullptr;
    if (id == "menu-pvmore") {
        Pane->findChild<QToolButton*>("pvMore")->click();
        Menu = Window.findChild<QMenu*>("popup");
        QTRY_VERIFY(Menu && Menu->isVisible());
    }
    QTest::qWait(80);
    const auto Root = qEnvironmentVariable("HC_SRH_CAPTURE");
    const auto File = qEnvironmentVariable("HC_SRH_DESIGN")+"/states/"+id;
    const auto Rect = [&](QWidget* Widget) { return QRect(Widget->mapToGlobal(QPoint{})-Window.mapToGlobal(QPoint{}),Widget->size()); };
    const auto Shot = Window.grab();
    QJsonArray Geometry;
    const auto Pixels = Shot.toImage();
    const auto Scale = Shot.devicePixelRatio();
    const int X = Fly ? 1042 : 1073, Y = Steps ? 241 : 193, W = Fly ? 353 : 358;
    const auto Check = [&](QString Name,QRect Actual,QRect Expected) {
        const auto Array = [](QRect R) { return QJsonArray{R.x(),R.y(),R.width(),R.height()}; };
        Geometry.append(QJsonObject{{"name",Name},{"actual",Array(Actual)},{"expected",Array(Expected)}});
        const int Gap = std::max({qAbs(Actual.x()-Expected.x()),qAbs(Actual.y()-Expected.y()),
            qAbs(Actual.width()-Expected.width()),qAbs(Actual.height()-Expected.height())});
        if (Gap > 1) qWarning() << Name << Actual << Expected;
        QVERIFY(Gap <= 1);
    };
    const auto Part = [&](QString Name,QRect Expected) {
        auto* Widget = Pane->findChild<QWidget*>(Name);
        QVERIFY(Widget && Widget->isVisible());
        Check(Name,Rect(Widget),Expected);
    };
    const auto Color = [&](QString Name,QPoint At,QColor Expected) {
        const auto Actual = Pixels.pixelColor(At*Scale);
        Geometry.append(QJsonObject{{"color",Name},{"actual",Actual.name()},{"expected",Expected.name()}});
        if (Actual != Expected) qWarning() << Name << At << Actual << Expected;
        QVERIFY(qAbs(Actual.red()-Expected.red()) <= 1 && qAbs(Actual.green()-Expected.green()) <= 1 &&
            qAbs(Actual.blue()-Expected.blue()) <= 1);
    };
    Geometry.append(QJsonObject{{"dpr",Scale},{"visible",Pane->isVisible()},{"grip",Fly ? 6 : 1}});
    if (Visible) {
        Part("pvTop",{X,Y,W,32});
        Part("follow",{X+8,Y+4,94,24});
        Part("pvFile",{X+110,Y,W-118,32});
        Part("pvBody",{X,Y+32,W,642-Y});
        Part("pvViewer",{X+12,Y+44,W-24,594-Y});
        Part("hc.wlx.native-parent",{X+12,Y+44,W-24,594-Y});
        Part("pvInfo",{X+12,646,W-24,16});
        Part("pvProps",{X,674,W,145});
        for (int I = 0; I < 5; ++I) {
            Part("pvLabel"+QString::number(I),{X+16,683+I*26,88,24});
            Part("pvValue"+QString::number(I),{X+112,683+I*26,W-128,24});
        }
        Part("pvActions",{X,819,W,48});
        Part("pvOpen",{X+8,828,107,32});
        Part("pvLocation",{X+123,828,135,32});
        Part("pvMore",{X+W-40,828,32,32});
        QCOMPARE(Pane->findChild<QLabel*>("pvEngine")->text(),"HyperViewer");
        QTRY_COMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),Dark ? "시트 1 / 3 · Excel" : "1 / 12 쪽 · PDF");
        QCOMPARE(Pane->findChild<QLabel*>("pvValue4")->accessibleName(),"파일에서 읽음 · 2026-11-02 09:10");
        QCOMPARE(Pane->findChild<QLabel*>("pvFile")->accessibleName(),Name);
        QCOMPARE(Pane->findChild<QLabel*>("pvFormat")->font().pixelSize(),12);
        QCOMPARE(Pane->findChild<QLabel*>("pvLabel0")->font().pixelSize(),14);
        Color("top",{X+127,Y+7},QColor(Dark ? 0x1f1f1c : 0xfbfbf7));
        Color("follow",{X+14,Y+9},QColor(Dark ? 0x2a3a55 : 0xdce6f7));
        Color("body",{X+4,Y+100},QColor(Dark ? 0x2b2b27 : 0xecebe3));
        Color("info",{X+100,651},QColor(Dark ? 0x2b2b27 : 0xecebe3));
        Color("props",{X+4,697},QColor(Dark ? 0x1f1f1c : 0xfbfbf7));
        Color("actions",{X+4,846},QColor(Dark ? 0x262622 : 0xe4e3da));
        Color("location",{X+131,840},QColor(Dark ? 0x33332f : 0xe3e3db));
        Color("more",{X+W-30,835},QColor(Dark ? 0x33332f : 0xe3e3db));
    } else {
        QVERIFY(!previewChild(Window));
        const bool Closed = id == "preview-closed";
        QCOMPARE(Preview->isClosed(),Closed);
        QCOMPARE(Preview->isAutoHidden(),!Closed);
    }
    if (Menu) {
        Check("menu",Rect(Menu),{1133,670,290,156});
        const auto Items = Menu->actions();
        QCOMPARE(Items.size(),6);
        QVERIFY(Items[0]->isChecked() && Items[1]->isSeparator() && Items[4]->isSeparator());
        int I = 0;
        for (int Index : {0,2,3,5}) {
            const int Top[] = {675,716,748,789};
            Check("menu"+QString::number(Index),Menu->actionGeometry(Items[Index]).translated(Rect(Menu).topLeft()),{1134,Top[I++],288,32});
        }
        QCOMPARE(Menu->grab().toImage().pixelColor(QPoint(7,10)*Scale),QColor(0xfbfbf7));
    }

    if (!Root.isEmpty() && id != "preview-first") {
        QImage Pair(2880,900,QImage::Format_RGB32);
        QPainter P(&Pair);
        P.drawImage(0,0,QImage(File+".png"));
        P.drawPixmap(1440,0,Shot);
        if (!Native.isNull()) P.drawImage(Rect(Pane->findChild<QWidget*>("hc.wlx.native-parent")).translated(1440,0),Native);
        if (Menu) P.drawPixmap(Rect(Menu).topLeft()+QPoint(1440,0),Menu->grab());
        P.end();
        QVERIFY(Pair.save(Root+"/"+id+".png"));
        QFile Out(Root+"/"+id+".json");
        QVERIFY(Out.open(QIODevice::WriteOnly));
        Out.write(QJsonDocument(Geometry).toJson());
    }
    if (Menu) Menu->close();
    if (id == "main-default") {
        // 비활성 네이티브 창 위의 휠 입력은 부모에 도착한다.
        auto* Surface = Pane->findChild<QtViewerSurface*>();
        auto* Anchor = Pane->findChild<QWidget*>("hc.wlx.native-parent");
        QSignalSpy Changed(Surface,&QtViewerSurface::DocumentInfoChanged);
        const auto Center = Anchor->rect().center();
        QWheelEvent Wheel(Center,Anchor->mapToGlobal(Center),{},QPoint(0,-120),Qt::NoButton,
            Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(Anchor,&Wheel);
        QTRY_COMPARE_WITH_TIMEOUT(Surface->CurrentDocument().current_,2,5000);
        QTRY_COMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),QString("2 / 12 쪽 · PDF"));
        QVERIFY(!Changed.isEmpty());
        qInfo() << "wheel" << Surface->CurrentDocument().current_ << "of" << Surface->CurrentDocument().total_;
        QTest::keyClick(Anchor,Qt::Key_PageDown);
        QTRY_COMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),QString("3 / 12 쪽 · PDF"));
        QTest::keyClick(Anchor,Qt::Key_PageUp);
        QTRY_COMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),QString("2 / 12 쪽 · PDF"));
        qInfo() << "PageDown PageUp" << Surface->CurrentDocument().current_ << "of" << Surface->CurrentDocument().total_;
    }
    Window.hide();
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),12000);
}

void WindowTests::verifyContent(const QString& Pipe, const QString& Root)
{
    using namespace hc;
    const QString Phrase = "색인 서비스", Selected = "2026 하반기 보고서.pdf";
    const auto Native = NativeIndex(Pipe);
    const auto Local = [Root](const QString& Path) { return Root+'/'+QString(Path).remove(1,1); };
    for (const bool Dark : {false,true}) {
        WindowFixture Fixture;
        ViewerProfile Profile(Fixture.dir_.path());
        auto Services = Fixture.Services("state-content");
        if (Dark) InstallSearchTheme({{"general",QJsonObject{{"themeMode","dark"}}}},Fixture.settings_.Current().pages_["font"].toObject());
        Services.viewerConfig_ = Fixture.dir_.path();
        Services.previewSource_ = Local;
        // 격리된 한 드라이브의 C/ D/ E/ 폴더만 시안의 드라이브 글자로 표시한다. 요청은 실제 경로로 돌린다.
        Services.open_ = [=] {
            return [=,Read = Native(),Sample = Services.open_()](Operation Op,SearchInput Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
                for (auto& File : Input.snippet_.files_) File.path_ = Local(File.path_);
                auto Reply = Read(Op,Input,Ticket,Stop);
                if (Reply.page_) for (auto& Row : Reply.page_->rows_) {
                    Row.path_ = Row.path_.mid(Root.size()+1);
                    Row.path_.insert(1,':');
                }
                if (Reply.stats_.contains("volumes"))
                    Reply.stats_["volumes"] = Sample(Operation::Stats,Input,{},Stop).stats_["volumes"];
                return Reply;
            };
        };
        SearchWindow Window(Services);
        Window.resize(1440,900);
        Window.move(0,0);
        Window.Present({Launch::Action::Show,Phrase});
        QTRY_COMPARE_WITH_TIMEOUT(Window.Session()->Status(),IndexSession::State::Results,12000);
        const auto& Rows = Window.Session()->Cache().Rows();
        QCOMPARE(Rows.size(),6);
        auto* Results = Window.findChild<ResultView*>();
        auto* Model = Results->Model();
        auto* Pane = Window.findChild<PreviewPane*>();
        for (int I = 0; I < Rows.size(); ++I)
            if (FileName(Rows[I].path_) == Selected) Window.Select(I);
        Window.findChild<SearchQueryEdit*>("query")->clearFocus();
        QTRY_VERIFY_WITH_TIMEOUT(previewChild(Window),15000);
        auto* Surface = Pane->findChild<QtViewerSurface*>();
        QVERIFY(Surface);
        QTRY_VERIFY_WITH_TIMEOUT(Surface->SearchCount().value_or(0) == 2,12000);
        verifyCompact(Surface);
        for (auto Id : {"pvFormat","pvEngine"}) {
            const auto* Label = Pane->findChild<QLabel*>(Id);
            qInfo() << Id << Label->width() << QFontMetricsF(Label->font()).horizontalAdvance(Label->accessibleName());
        }
        QCOMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),QString("‘색인 서비스’ 일치 위치 — 뷰어의 찾기로 표시"));
        QCOMPARE(Pane->findChild<QLabel*>("pvEngine")->text(),QString("내용 미리 보기"));
        auto* Banner = Window.findChild<QWidget*>("banner");
        QCOMPARE(Banner->property("message").toString(),text::ContentBody.arg("3,410"));
        auto* Status = Window.findChild<QWidget*>("status");
        QCOMPARE(Status->property("expression").toString(),QString("content:\"색인 서비스\""));
        QVERIFY(Status->property("left").toString().startsWith("내용 검색 · 선택 1개"));
        auto* Footer = Results->findChild<QWidget*>("resultFooter");
        QCOMPARE(Footer->accessibleName(),QString("내용 · 일치 6개 이름순"));
        QJsonArray Snippets;
        for (int I = 0; I < Rows.size(); ++I) {
            const auto Name = FileName(Rows[I].path_);
            const auto Cell = Model->Snippet(I);
            qInfo() << Name << Cell.text_ << Cell.hits_ << Cell.start_ << Cell.length_;
            QCOMPARE(Cell.hits_,Name == Selected || Name == "README.rst" ? 2u : 1u);
            QCOMPARE(Cell.text_.mid(Cell.start_,Cell.length_),Phrase);
            if (Name == Selected) QVERIFY(Cell.text_.startsWith("하반기에는 색인 서비스") && Cell.text_.endsWith("…"));
            if (Name == "메모.txt") QVERIFY(Cell.text_.startsWith("…"));
            Snippets.append(QJsonObject{{"file",Name},{"snippet",Cell.text_},{"hits",int(Cell.hits_)},
                {"start",int(Cell.start_)},{"length",int(Cell.length_)}});
        }
        for (const bool Two : {false,true}) {
            Results->SetLines(Two ? 2 : 1);
            QTest::qWait(320);
            const auto Id = QString("state-content")+(Two ? "-2line" : "")+(Dark ? "-dark" : "");
            const auto Output = qEnvironmentVariable("HC_SRH_CAPTURE");
            const auto Shot = Window.grab();
            const auto Pixels = Shot.toImage();
            const auto Scale = Shot.devicePixelRatio();
            const auto Rect = [&](QWidget* Widget) { return QRect(Widget->mapTo(&Window,QPoint{}),Widget->size()); };
            const auto& Colors = themeColorsFor(&Window);
            const auto Sample = [&](int X,int Y) { return Pixels.pixelColor(qRound(X*Scale),qRound(Y*Scale)); };
            QJsonArray Geometry;
            const auto Check = [&](QString Name,QRect Actual,QRect Expected) {
                const auto Array = [](QRect R) { return QJsonArray{R.x(),R.y(),R.width(),R.height()}; };
                Geometry.append(QJsonObject{{"name",Name},{"actual",Array(Actual)},{"expected",Array(Expected)}});
                if (qAbs(Actual.x()-Expected.x()) > 1 || qAbs(Actual.y()-Expected.y()) > 1 ||
                    qAbs(Actual.width()-Expected.width()) > 1 || qAbs(Actual.height()-Expected.height()) > 1)
                    QFAIL(qPrintable(Name+" "+QString::number(Actual.x())+","+QString::number(Actual.y())+" "+QString::number(Actual.width())+"x"+QString::number(Actual.height())));
            };
            QJsonArray Items;
            const auto DesignRoot = qEnvironmentVariable("HC_SRH_DESIGN");
            if (!DesignRoot.isEmpty()) {
                QFile File(DesignRoot+"/states/"+QString(Id).remove("-dark")+".json");
                QVERIFY(File.open(QIODevice::ReadOnly));
                Items = QJsonDocument::fromJson(File.readAll()).object()["items"].toArray();
                QVERIFY(!Items.isEmpty());
            }
            const auto Reference = [&](QString Css, QRect Default, int N = 0) {
                for (const auto& Value : std::as_const(Items)) {
                    const auto Item = Value.toObject();
                    if (Item["path"].toString().endsWith(" > "+Css) && !N--)
                        return QRect(Item["x"].toInt(),Item["y"].toInt(),Item["w"].toInt(),Item["h"].toInt());
                }
                return Items.isEmpty() ? Default : QRect{};
            };
            Check("banner",Rect(Banner),Reference("div.bnr.info",{8,160,1424,42}));
            Check("notice",Rect(Window.findChild<QWidget*>("notice")),Reference("button.btn.xs",{1325,169,98,24},2));
            Check("status",Rect(Status),Reference("div.sbar",{0,876,1440,24}));
            Check("footer",Rect(Footer),Reference("div.pstat",{249,843,814,24}));
            Check("pvInfo",Rect(Pane->findChild<QWidget*>("pvInfo")),Reference("div.row.lbl.sec",{1085,646,334,16}));
            const QList<int> Widths = Two ? QList<int>{440,0,114,187,73} : QList<int>{244,204,106,187,73};
            int X = 249, Slot = 0;
            const auto Head = Rect(Results->findChild<QWidget*>("resultHeader"));
            for (int I = 0; I < 5; ++I) {
                const QRect Default(X,211,Widths[I],33);
                const auto Expected = Widths[I] ? Reference("th",Default,Slot++) : Default;
                Check("column"+QString::number(I),Results->Header(I).translated(Head.topLeft()),Expected);
                X += Widths[I];
            }
            QCOMPARE(Results->Pitch(),Two ? 56 : 30);
            const auto Bounds = [&](QRect Area, QColor Color, bool Invert = false) {
                QRect Box;
                for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
                    for (int X = Area.left(); X <= Area.right(); ++X) {
                        const auto Pixel = Sample(X,Y);
                        const auto Difference = std::max({qAbs(Pixel.red()-Color.red()),qAbs(Pixel.green()-Color.green()),
                            qAbs(Pixel.blue()-Color.blue())});
                        if ((Difference <= 2) != Invert) Box |= QRect(X,Y,1,1);
                    }
                return Box;
            };
            const auto Chip = Reference("span.snc",Two ? QRect(313,273,32,18) : QRect(501,251,32,18));
            Check("badge",Bounds(Chip.adjusted(-2,-1,2,1),Colors[T::Surface],true),Chip);
            auto Mark = Reference("span.mk",Two ? QRect(393,275,66,14) : QRect(609,246,110,23));
            Mark = Mark.intersected(Results->Header(Two ? 0 : 1).translated(Head.topLeft()+QPoint(0,33)).adjusted(0,0,0,30));
            const auto Highlight = mix(Colors[T::Surface],Colors[Dark ? T::Warn : T::Shield],42);
            Check("highlight",Bounds(Mark.adjusted(-2,-2,2,2),Highlight),Mark);
            const auto Badge = Sample(Chip.left()+4,Chip.top()+9);
            QCOMPARE(Sample(254,856),Colors[T::Win]);
            QCOMPARE(Sample(64,165),mix(Colors[T::Surface],Colors[T::Accent],9));
            qInfo() << Id << "dpr" << Scale << "badge" << Badge << "highlight" << Highlight << "PDF" << *Surface->SearchCount();
            if (!Output.isEmpty()) {
                QImage Pair(2880,900,QImage::Format_RGB32);
                QPainter Painter(&Pair);
                const auto Board = qEnvironmentVariable("HC_SRH_DESIGN")+"/states/"+QString(Id).remove("-dark")+".png";
                Painter.drawImage(0,0,QImage(Board));
                Painter.drawPixmap(QRect(1440,0,1440,900),Shot);
                Painter.drawImage(Rect(Pane->findChild<QWidget*>("hc.wlx.native-parent")).translated(1440,0),captureChild(previewChild(Window)));
                Painter.end();
                QVERIFY(Pair.save(Output+"/"+Id+".png"));
                QFile Out(Output+"/"+Id+".json");
                QVERIFY(Out.open(QIODevice::WriteOnly));
                Out.write(QJsonDocument(QJsonObject{{"geometry",Geometry},{"snippets",Snippets},{"pdfMatches",*Surface->SearchCount()},
                    {"dpr",Scale},{"badge",Badge.name()},{"highlight",Highlight.name()}}).toJson());
            }
            QCOMPARE(Badge,Colors[T::Alt]);
            QCOMPARE(Sample(300,880),Colors[T::Win]);
        }
        Window.hide();
        QTRY_VERIFY_WITH_TIMEOUT(Pane->findChild<PreviewController*>()->Idle(),12000);
    }
}

void WindowTests::singleStepDoesNotWait()
{
    using Gate = hc::ui::InputGate;
    // 앞선 시험의 입력과 떨어진 첫 이동만 기다리지 않는다.
    (void)Gate::SinceInput();
    QTest::qWait(Gate::RunMs + 50);
    Gate::NoteNavigation();
    QVERIFY(Gate::Busy(120));
    QVERIFY(!Gate::Settling(120));
    QTest::qWait(40);
    Gate::NoteNavigation();
    QVERIFY(Gate::Settling(120));
    QTRY_VERIFY(!Gate::Settling(120));
    // 떨어져서 다시 누른 키는 새로운 첫 이동이다.
    QTest::qWait(Gate::RunMs + 50);
    Gate::NoteNavigation();
    QVERIFY(!Gate::Settling(120));
    // 누르고 있는 키는 첫 반복부터 이어진 이동이다.
    QWidget Target;
    QTest::qWait(Gate::RunMs + 50);
    QKeyEvent Repeat(QEvent::KeyPress,Qt::Key_Down,Qt::NoModifier,QString{},true);
    QCoreApplication::sendEvent(&Target,&Repeat);
    QVERIFY(Gate::Settling(120));
}

void WindowTests::previewBehavior()
{
    if (QGuiApplication::platformName() != "windows") QSKIP("Native viewer requires a Windows desktop");
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    QVERIFY(Fixture.dir_.isValid());
    ViewerProfile Profile(Fixture.dir_.path());
    Services.viewerConfig_ = Fixture.dir_.path();
    QList<hc::index::SearchRow> Rows;
    const auto Add = [&](QString Name) {
        const auto Path = Fixture.dir_.filePath(Name);
        Rows.append({Path,quint64(QFileInfo(Path).size()),0,quint32(QFileInfo(Path).isDir() ?
            FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE)});
    };
    QFile Text(Fixture.dir_.filePath("preview.txt"));
    QVERIFY(Text.open(QIODevice::WriteOnly));
    Text.write("Preview sample\n");
    Text.close();
    Add("preview.txt");
    makePdf(Fixture.dir_.filePath("plan.pdf"));
    Add("plan.pdf");
    QImage Photo(140,180,QImage::Format_RGB32);
    Photo.fill(Qt::blue);
    QVERIFY(Photo.save(Fixture.dir_.filePath("photo.png")));
    Add("photo.png");
    QVERIFY(QDir(Fixture.dir_.path()).mkdir("folder"));
    Add("folder");
    QFile Large(Fixture.dir_.filePath("large.txt"));
    QVERIFY(Large.open(QIODevice::WriteOnly));
    QVERIFY(Large.resize(64*1024*1024+1));
    Large.close();
    Add("large.txt");
    Add("missing.pdf");
    QFile Unsupported(Fixture.dir_.filePath("unsupported.unknown"));
    QVERIFY(Unsupported.open(QIODevice::WriteOnly));
    Unsupported.write(QByteArray(2048,'\0'));
    Unsupported.close();
    Add("unsupported.unknown");
    Services.open_ = [Rows] {
        return [Rows](Operation Action,const SearchInput&,ResultCache::Ticket,std::stop_token) {
            IndexReply Reply;
            if (Action == Operation::Read) Reply.page_ = hc::index::SearchPage{quint64(Rows.size()),Rows,1};
            return Reply;
        };
    };
    QString Opened;
    Services.fileAction_ = [&](QString Action,QStringList Paths) {
        if (Action == "open") Opened = QDir::fromNativeSeparators(Paths.front());
        return true;
    };
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,"preview"});
    QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
    auto* Pane = Window.findChild<PreviewPane*>();
    auto* Controller = Pane->findChild<PreviewController*>();
    auto* Empty = Pane->findChild<QLabel*>("pvEmpty");
    QSignalSpy Opens(Controller,&PreviewController::openedPath);
    QSignalSpy Ready(Controller,&PreviewController::opened);
    Window.Select(0);
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
    auto* Surface = Pane->findChild<QtViewerSurface*>();
    verifyCompact(Surface);
    Window.RequestSettings();
    auto* Dialog = Window.findChild<SettingsDialog*>();
    Dialog->SelectPage("font");
    auto* Mode = Dialog->findChild<QComboBox*>("preview.mode");
    Mode->setCurrentIndex(Mode->findData("screen"));
    Dialog->findChild<QAbstractButton*>("ok")->click();
    QTRY_VERIFY(Controller->Ready() && previewChild(Window));
    const auto PreviewFont = Surface->findChild<QWidget*>("hc.viewer.text")->font();
    QCOMPARE(PreviewFont.pixelSize(),15);
    QCOMPARE(PreviewFont.family(),"Malgun Gothic");
    QCOMPARE(fm::style::ThemeManager::instance().monoFontPx(),PreviewFont.pixelSize());
    qInfo() << "preview" << QFontInfo(PreviewFont).family() << PreviewFont.pixelSize() << QFontMetrics(PreviewFont).height();
    QCOMPARE(Pane->findChild<QLabel*>("pvFormat")->text(),QString("TXT · UTF-8"));
    QVERIFY(Pane->Following());
    QTest::keyClick(&Window,Qt::Key_F11,Qt::ControlModifier | Qt::AltModifier);
    QTRY_VERIFY(!Pane->Following());
    Window.Select(1);
    QTest::qWait(150);
    QCOMPARE(Pane->Current().path_,Rows[0].path_);
    Pane->findChild<QToolButton*>("pvOpen")->click();
    QCOMPARE(Opened,Rows[0].path_);
    Ready.clear();
    Pane->findChild<QToolButton*>("follow")->click();
    QTRY_VERIFY(Pane->Following());
    QTRY_VERIFY_WITH_TIMEOUT(!Ready.isEmpty(),15000);
    QCOMPARE(Pane->Current().path_,Rows[1].path_);
    verifyCompact(Surface);
    QCOMPARE(Ready.last().first().toString(),QString("1 / 12 쪽 · PDF"));

    Opens.clear();
    Ready.clear();
    QElapsedTimer Start;
    Start.start();
    // 연속 이동은 묶어서 마지막 항목만 연다.
    for (int I = 0; I < 3; ++I) { hc::ui::InputGate::NoteNavigation(); QTest::qWait(30); }
    hc::ui::InputGate::NoteNavigation();
    for (int I = 0; I < 18; ++I) Window.Select(I%3);
    QTest::qWait(40);
    QCOMPARE(Opens.size(),0);
    QTRY_COMPARE_WITH_TIMEOUT(Opens.size(),1,5000);
    QCOMPARE(Opens.first().first().toString(),Rows[2].path_);
    QVERIFY(Start.elapsed() >= 80);
    QTRY_VERIFY_WITH_TIMEOUT(!Ready.isEmpty(),15000);
    verifyCompact(Surface);
    QCOMPARE(Ready.last().first().toString(),QString("140 × 180 · PNG · ") + ResultSize(Rows[2].size_));
    QVERIFY(previewChild(Window));
    QVERIFY(!Pane->findChild<QtViewerSurface*>()->FindPhrase("색인 서비스"));
    Ready.clear();
    Pane->Select(&Rows[2],"색인 서비스");
    QTRY_VERIFY_WITH_TIMEOUT(!Ready.isEmpty(),15000);
    QVERIFY(Pane->findChild<QLabel*>("pvFormat")->text().isEmpty());
    QCOMPARE(Pane->findChild<QLabel*>("pvEngine")->text(),QString("내용 미리 보기"));

    auto* Anchor = Pane->findChild<QWidget*>("hc.wlx.native-parent");
    const auto Root = reinterpret_cast<HWND>(Window.winId());
    POINT Point{};
    const auto Center = Anchor->mapToGlobal(Anchor->rect().center())*Window.devicePixelRatioF();
    Point = {Center.x(),Center.y()};
    const auto Under = WindowFromPoint(Point);
    GUITHREADINFO Focus{sizeof(Focus)};
    GetGUIThreadInfo(0,&Focus);
    qInfo() << "native focus" << (Focus.hwndFocus == Root) << "foreground" << (GetAncestor(GetForegroundWindow(),GA_ROOT) == Root)
            << "hit" << IsChild(Root,Under);
    if (Focus.hwndFocus == Root && GetForegroundWindow() == Root) {
        // 클릭한 문서를 보호하는 동안에도 네이티브 자식이 검색 키를 가로채면 안 된다.
        Surface->Pin();
        QVERIFY(Controller->Pinned());
        SetFocus(reinterpret_cast<HWND>(Anchor->winId()));
        QTRY_VERIFY(GetGUIThreadInfo(0,&Focus) && Focus.hwndFocus == Root);
        QVERIFY(Controller->Pinned());
    }
    QTest::keyClick(Anchor,Qt::Key_V,Qt::AltModifier);
    QTRY_VERIFY(QApplication::activePopupWidget());
    QTest::keyClick(QApplication::activePopupWidget(),Qt::Key_Escape);
    QTRY_VERIFY(!QApplication::activePopupWidget());
    QTest::keyClick(Anchor,Qt::Key_Q,Qt::ControlModifier);
    QTRY_VERIFY(!Pane->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),15000);
    QVERIFY(!previewChild(Window));
    // 숨긴 미리 보기는 문서만 닫는다. 다시 켜면 같은 뷰어 프로세스가 연다.
    QTest::keyClick(&Window,Qt::Key_Q,Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
    const auto HelperPid = [&] { DWORD Id = 0; GetWindowThreadProcessId(previewChild(Window),&Id); return Id; };
    const auto Kept = HelperPid();
    QVERIFY(Kept && Kept != GetCurrentProcessId());
    QTest::keyClick(Anchor,Qt::Key_Q,Qt::ControlModifier);
    QTRY_VERIFY(!Pane->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),15000);
    QTest::keyClick(&Window,Qt::Key_Q,Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
    QCOMPARE(HelperPid(),Kept);

    Opens.clear();
    for (const auto& Message : QStringList{"폴더 정보","64 MB 초과 · 파일 정보만 표시","미리 볼 수 없습니다"}) {
        const int I = Message == "폴더 정보" ? 3 : Message.startsWith("64") ? 4 : 5;
        Window.Select(I);
        QTRY_COMPARE(Empty->text(),Message);
        QVERIFY(Empty->isVisible());
        QCOMPARE(Pane->findChild<QLabel*>("pvValue0")->accessibleName(),FileName(Rows[I].path_));
        QVERIFY(!Controller->Ready());
    }
    QCOMPARE(Opens.size(),0);
    QSignalSpy Messages(Controller,&PreviewController::message);
    Window.Select(6);
    QTRY_COMPARE_WITH_TIMEOUT(Messages.size(),1,5000);
    QCOMPARE(Messages.first().first().toString(),"미리 볼 수 없습니다");
    QCOMPARE(Pane->findChild<QLabel*>("pvValue0")->accessibleName(),"unsupported.unknown");
    QVERIFY(!Controller->Ready());
    QCOMPARE(Opens.size(),0);
    // 폴더와 지원하지 않는 파일을 지나도 프로세스를 유지하고, 준비 중에 바뀐 선택은 마지막 것만 남긴다.
    Window.Select(0);
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
    QCOMPARE(HelperPid(),Kept);
    Ready.clear();
    for (const int I : {1,2,0,2,1}) {
        Opens.clear();
        Window.Select(I);
        QTRY_COMPARE_WITH_TIMEOUT(Opens.size(),1,5000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready(),15000);
    QCOMPARE(Ready.last().first().toString(),QString("1 / 12 쪽 · PDF"));
    QCOMPARE(Surface->CurrentDocument().kind_,"pdf");
    QCOMPARE(HelperPid(),Kept);
    Opens.clear();
    Window.Select(0);
    Window.hide();
    QTest::qWait(150);
    QCOMPARE(Opens.size(),0);
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Idle(),15000);
    Window.show();
    QTRY_VERIFY_WITH_TIMEOUT(Controller->Ready() && previewChild(Window),15000);
    DWORD Pid = 0;
    GetWindowThreadProcessId(previewChild(Window),&Pid);
    QVERIFY(Pid && Pid != GetCurrentProcessId());
    HANDLE Process = OpenProcess(SYNCHRONIZE,FALSE,Pid);
    QVERIFY(Process);
    Window.close();
    QTRY_VERIFY(!Window.isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(WaitForSingleObject(Process,0) == WAIT_OBJECT_0,15000);
    CloseHandle(Process);
    QTRY_VERIFY(Controller->Idle());
    qInfo() << "preview helper exited" << Pid;
}
