#include "stdafx.h"
#include "UniqueLibs/document/videoDocument.hpp"

/// 모듈
#include "UniqueLibs/document/documentShortcutRegistry.hpp"
#include "UniqueLibs/document/remoteDocument.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentThemeAdapter.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include "UniqueLibs/settings/openReceiver.hpp"
#include "UniqueLibs/video/ui/videoControls.hpp"
#include "UniqueLibs/video/ui/subtitleDialog.hpp"
#include "UniqueLibs/video/ui/videoSettingsPage.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/video/ui/videoChapters.hpp"
#include "UniqueLibs/video/service/videoClient.hpp"
#include "UniqueLibs/video/contract/fakeVideoSession.hpp"
#include "UniqueLibs/video/ui/videoSurface.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include <QProxyStyle>
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/video/ui/videoPlayerWidget.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCheckBox>
#include <QScrollArea>
#include <fmdock/DockManager.h>
#include <QPushButton>
#include <QSlider>
#include <QFontInfo>
#include <QPainter>
#include <QToolButton>
#include <QUuid>
#include <QMenu>
#include <QLabel>
#include <QJsonArray>
#include <QScopeGuard>
#include <QDialog>
#include <QMenuBar>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QJsonDocument>
#include <QtTest>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

using namespace hc::document;
using namespace hc::video;

namespace hc::document
{
    // 실제 문서와 도크에 재현 가능한 영상·트랙을 공급한다. 오프스크린에서는 DXGI 표면만 대체한다.
    class VideoDocumentFixture final : public QObject
    {
    public:
        static IVideoSession* Session(VideoDocument* Document) { return Document->session_; }
        static VideoClient* Client(VideoDocument* Document) { return Document->client_.get(); }
        static void PendStep(VideoDocument* Document)
        {
            Document->scanned_ = false;
            Document->step(1, true);
        }
        static void ReplacePip(VideoDocument* Document, const QString& Path) { Document->open(Path, true); }
        static bool Pending(VideoDocument* Document) { return Document->pendingStep_ != 0; }
        static void Transfer(VideoDocument* Document, IVideoSession* Session, const QJsonObject& Handoff)
        {
            Document->attach(Session);
            Document->play(Handoff);
        }
        static void SetCommander(VideoDocument* Document, settings::OpenSender::Target Target)
        {
            Document->commander_ = std::move(Target);
        }

        VideoDocumentFixture(VideoDocument* Document)
        {
            auto* Session = new FakeVideoSession;
            Document->attach(Session);
            player_ = Document->player_;
            player_->show();
            MediaInfo Media;
            Media.durationMs_ = 504000;
            Media.fps_ = 23.976;
            Media.codec_ = "HEVC";
            Media.size_ = {3840, 2160};
            Media.bitDepth_ = 10;
            Media.subtitles_ = {{1, "ko", "SRT", {}, {}, false, true},
                {2, "ko", "ASS", "한국어 (청각 장애인용)"}, {3, "en", "PGS", {}, {}, true},
                {4, "ja", "SMI", {}, "산의 하루.ja.smi", false, false, false, Source::Sidecar}};
            Media.audio_ = {{5, "ko", "E-AC-3", "5.1", {}, true},
                {6, "en", "AAC", "스테레오"}, {7, "ko", "AAC", "스테레오", "화면 해설 (한국어)"}};
            Media.chapters_ = {{0, "새벽"}, {72000, "해돋이"}, {158000, "한낮"}, {310000, "해 질 녘"}, {422000, "밤"}};
            if (scene_.isNull()) {
                scene_ = QImage(640, 360, QImage::Format_RGB32);
                scene_.fill(Qt::darkCyan);
            }
            Session->SetMedia(Media);
            Session->SetThumbnail(scene_);
            Session->SetScene(scene_);
            Session->SetSubtitleEncoding("CP949");
            Session->SetBufferedMs(257000);
            auto Request = Document->request();
            Request.start_ = Start::Still;
            Request.startMs_ = 161000;
            Request.hardware_ = true;
            Session->Open(Request);
            Session->SetVolume(70);
            player_->findChild<VideoSurface*>()->installEventFilter(this);
            session_ = Session;
        }

        void Shot(QWidget* Widget, const QString& Name, QMenu* Menu = nullptr)
        {
            const auto Out = qEnvironmentVariable("HC_VIDEO_UI_SHOTS");
            if (Out.isEmpty()) return;
            QCoreApplication::processEvents();
            QImage Image(Widget->size() * Widget->devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
            Image.setDevicePixelRatio(Widget->devicePixelRatioF());
            Image.fill(Qt::transparent);
            QPainter Painter(&Image);
            Widget->render(&Painter);
            for (auto* Layer : Widget->findChildren<QWidget*>("video.overlay"))
                if (Layer->isVisible()) Painter.drawPixmap(Layer->mapToGlobal(QPoint()) - Widget->mapToGlobal(QPoint()), Layer->grab());
            if (Menu) Menu->render(&Painter, Menu->mapToGlobal(QPoint()) - Widget->mapToGlobal(QPoint()));
            Painter.end();
            QVERIFY(QDir().mkpath(Out));
            QVERIFY(Image.save(QDir(Out).filePath(Name + ".png")));
        }
        VideoPlayerWidget* player_;
        FakeVideoSession* session_;
    private:
        bool eventFilter(QObject* Object, QEvent* Event) override
        {
            if (Event->type() != QEvent::Paint) return false;
            auto* Surface = static_cast<QWidget*>(Object);
            QPainter Draw(Surface);
            Draw.fillRect(Surface->rect(), QColor("#0f0f0d"));
            QRect Rect(QPoint(), scene_.size().scaled(Surface->size(), Qt::KeepAspectRatio));
            Rect.moveCenter(Surface->rect().center());
            Draw.drawImage(Rect, scene_);
            return true;
        }
        QImage scene_ = QImage(qEnvironmentVariable("HC_VIDEO_UI_SCENE"));
    };
}

class DocumentVideoTests final : public QObject
{
    Q_OBJECT
    QTemporaryDir root_;

    QString put(const QString& Name, const QByteArray& Bytes = "movie")
    {
        QFile File(root_.filePath(Name));
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() ? File.fileName() : QString{};
    }
    PlaybackSnapshot snapshot(VideoDocument* Video)
    {
        PlaybackSnapshot Value;
        if (Video) FromJson(Video->State()["video"].toObject(), Value);
        return Value;
    }
    bool hasMenu(QWidget& Window, const QString& Label)
    {
        auto* Bar = Window.findChild<QMenuBar*>("mainMenu");
        if (Bar) for (auto* Action : Bar->actions()) if (Action->text() == Label && Action->isVisible()) return true;
        return false;
    }
    QString open(DocumentWorkspaceWidget& Window, const QString& Path, QJsonObject Transfer = {})
    {
        return Window.Handle({{"action", "open"}, {"path", Path},
            {"readPrefix", QJsonObject{{"video", Transfer}}}})["documentId"].toString();
    }

private slots:
    void initTestCase()
    {
        using Theme = fm::style::ThemeManager;
        Theme::instance().setDesign(hc::theme::ProductDesign);
        Theme::instance().install(*qApp);
        class ProductStyle final : public QProxyStyle
        {
        public:
            using QProxyStyle::QProxyStyle;
            void drawPrimitive(PrimitiveElement Element, const QStyleOption* Option, QPainter* Painter, const QWidget* Widget) const override
            {
                if (Element != PE_FrameFocusRect) QProxyStyle::drawPrimitive(Element, Option, Painter, Widget);
            }
        };
        qApp->setStyle(new ProductStyle(qApp->style()));
        const hc::theme::AreaFonts Fonts({});
        hc::fonts::RegisterBundledFonts(Fonts.screen_.family());
        hc::fonts::RegisterBundledFonts(Fonts.menu_.family());
        QApplication::setFont(Fonts.screen_);
        QApplication::setFont(Fonts.menu_, "QMenu");
        QApplication::setFont(Fonts.menu_, "QMenuBar");
        Theme::instance().setUiFontPx(hc::theme::DisplayFontPx(Fonts.screen_));
        QCOMPARE(Theme::instance().uiFontPx(), 15);
    }

    void conversionProtocol()
    {
        using Request = hc::settings::OpenRequest;
        Request Original;
        Original.mediaFile_ = put("산의 하루.mkv");
        auto Copy = Request::Decode(Original.Encode());
        QVERIFY(Copy);
        QCOMPARE(Copy->mediaFile_, Original.mediaFile_);
        QCOMPARE(Copy->id_, Original.id_);
        QVERIFY(Copy->Paths().isEmpty());
        for (const auto* Path : {"relative.mp4", "C:/x/../y.mp4", "C:/x/a.", "C:/a.mp4:stream",
                "//host/share", "C:/dir/", "hc://peer/c:/a.mp4", "C:/invalid?.mkv"}) {
            Request Bad;
            Bad.mediaFile_ = Path;
            QVERIFY2(!Request::Decode(Bad.Encode()), Path);
        }
        auto Mixed = Original;
        Mixed.folder_ = root_.path();
        QVERIFY(!Request::Decode(Mixed.Encode()));
        Mixed.folder_.clear();
        Mixed.page_ = "theme";
        QVERIFY(!Request::Decode(Mixed.Encode()));
        auto Json = QJsonDocument::fromJson(Original.Encode()).object();
        Json["mediaFile"] = 42;
        QVERIFY(!Request::Decode(QJsonDocument(Json).toJson()));
        hc::settings::OpenReceiver Receiver(nullptr, [] { return 0; }, [](const Request&) {});
        for (const auto& Path : {root_.path(), root_.filePath("missing.mp4")}) {
            Request Missing;
            Missing.mediaFile_ = Path;
            QCOMPARE(Receiver.Accept(Missing), "ERROR\n");
        }
    }

    void conversionMenu_data()
    {
        QTest::addColumn<bool>("Temporary");
        QTest::addColumn<bool>("Installed");
        QTest::addColumn<bool>("Preview");
        QTest::newRow("temporary") << true << true << false;
        QTest::newRow("no-commander") << false << false << false;
        QTest::newRow("viewer") << false << true << false;
        QTest::newRow("search") << false << true << true;
    }

    void conversionMenu()
    {
        QFETCH(bool, Temporary);
        QFETCH(bool, Installed);
        QFETCH(bool, Preview);
        QTemporaryDir App;
        QVERIFY(App.isValid());
        if (Installed) {
            QFile Marker(App.filePath("HyperCommander.exe"));
            QVERIFY(Marker.open(QIODevice::WriteOnly));
        }
        const auto Path = put("convert.mp4");
        QStringList Files;
        hc::settings::OpenReceiver Receiver(nullptr, [] { return 64; },
            [&](const hc::settings::OpenRequest& Request) { Files.append(Request.mediaFile_); });
        QVERIFY(Receiver.Listen(hc::settings::OpenScope(App.path(), App.path())));
        VideoDocument Document(Path, {{"temporary", Temporary}, {"preview", Preview},
            {"config", root_.filePath("HyperCommander.json")}}, nullptr);
        auto Available = std::make_shared<std::atomic_bool>(true);
        VideoDocumentFixture::SetCommander(&Document, {App.path(), App.path(),
            [Available](const QString&) { return Available->load() ? GetCurrentProcessId() : DWORD(0); },
            [](const auto&, const auto&, const auto&) { return false; }});
        VideoDocumentFixture Fixture(&Document);
        Document.resize(720, 540);
        Document.show();
        const auto Convert = [](QMenu* Menu) -> QAction* {
            for (auto* Action : Menu->actions())
                if (Action->text() == "미디어 변환…") return Action;
            return nullptr;
        };
        auto* Player = Fixture.player_;
        auto* Menu = Player->CreateMenu(VideoPlayerWidget::Menu::More, Player);
        auto* Action = Convert(Menu);
        QCOMPARE(bool(Action), Installed && !Temporary);
        if (!Action) {
            Player->ToggleFullscreen();
            auto* Full = Player->findChild<VideoPlayerWidget*>();
            QVERIFY(Full);
            QVERIFY(!Convert(Full->CreateMenu(VideoPlayerWidget::Menu::More, Full)));
            Document.ExitFullscreen();
            return;
        }
        Menu->popup(QPoint(30, 30));
        QTRY_VERIFY(Menu->isVisible());
        QTest::mouseClick(Menu, Qt::LeftButton, {}, Menu->actionGeometry(Action).center());
        QTRY_COMPARE(Files, QStringList{Path});
        Available->store(false);
        Action->trigger();
        auto* Layer = static_cast<VideoOverlay*>(Player->findChild<QWidget*>("video.overlay"));
        QVERIFY(Layer);
        QTRY_COMPARE(Layer->osd_, QString("미디어 변환 창을 열지 못했습니다."));
        QCOMPARE(Files.size(), 1);
    }

    void largeVideoUsesOnlyPath()
    {
        QFile File(root_.filePath("large.mp4"));
        QVERIFY(File.open(QIODevice::WriteOnly));
        QVERIFY(File.resize(512ll * 1024 * 1024));
        File.close();
        const auto Result = ReadDocumentFile(File.fileName());
        QVERIFY(Result.HasValue());
        QCOMPARE(Result.Value().viewId_, "video");
        QVERIFY(Result.Value().bytes_.isEmpty());
        QVERIFY(Result.Value().utf8_.isEmpty());
        QCOMPARE(Result.Value().hash_.size(), 32);
        QVERIFY(File.remove());
    }

    void ambiguousExtensions()
    {
        auto Text = ReadDocumentFile(put("code.ts", "const value = 1;"));
        QVERIFY(Text.HasValue());
        QCOMPARE(Text.Value().viewId_, "text");
        QByteArray Transport(512, '\0');
        Transport[0] = Transport[188] = Transport[376] = 0x47;
        for (const auto& Path : {put("movie.ts", Transport), put("movie.vob", QByteArray::fromHex("000001ba"))}) {
            const auto Input = ReadDocumentFile(Path);
            QVERIFY(Input.HasValue());
            QCOMPARE(Input.Value().viewId_, "video");
        }
        const auto Custom = ReadDocumentFile(put("custom.vid"), {}, true, {}, {}, {},
            {{"videoSettings", QJsonObject{{"extensions", "vid"}}}});
        QVERIFY(Custom.HasValue());
        QCOMPARE(Custom.Value().viewId_, "video");
    }

    void remoteLimitBeforeDownload()
    {
        RemoteDocument Remote;
        Remote.display_ = "clip.mp4";
        Remote.path_ = "sftp://" + QUuid::createUuid().toString(QUuid::WithoutBraces) + "/" + Remote.display_;
        QVERIFY(RemotePath(Remote.path_));
        Remote.prefix_ = {{"remoteUri", Remote.path_}, {"remoteId", QString(32, 'a')},
            {"name", Remote.display_}, {"length", 16 * 1024 * 1024 + 1}};
        Remote.pipe_ = {{"test", true}};
        Remote.videoSettings_ = {{"materializeLimitMiB", 16}};
        const auto Input = Remote.Read({}, true, false, {}, {});
        QVERIFY(!Input.HasValue());
        QCOMPARE(QString::fromStdString(Input.Failure().code_), "document-video-limit");
        QVERIFY(!Remote.local_);
    }

    void shortcutScopes()
    {
        QCOMPARE(DocumentShortcutRegistry::ScopeOf("hc.video.copy"), "videoView");
        QVERIFY(DocumentShortcutRegistry::CoActive("common", "videoView"));
        QVERIFY(!DocumentShortcutRegistry::CoActive("edit", "videoView"));
        QCOMPARE(DocumentShortcutRegistry::Validate({}), QString{});
        QVERIFY(!DocumentShortcutRegistry::Validate({{"hc.video.next", "Ctrl+Tab"}}).isEmpty());
    }

    void editorReadOnlyAndReload()
    {
        DocumentWorkspaceWidget Window(root_.filePath("editor"));
        Window.show();
        const auto Id = open(Window, put("editor.mp4"));
        QVERIFY(!Id.isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Pane = Window.findChild<DocumentViewPane*>();
        QVERIFY(Pane && Pane->IsReadOnly());
        for (auto Id : {"saveDocument", "saveDocumentAs", "undoDocument", "redoDocument", "printDocument", "previewDocument", "text.find"}) {
            const auto Action = Window.findChild<QAction*>(Id);
            QVERIFY2(Action && !Action->isEnabled(), Id);
        }
        for (auto Action : {"save", "saveAs", "prepareSave"})
            QVERIFY(Window.Handle({{"action", Action}, {"documentId", Id}}).contains("error"));
        QPointer<VideoDocument> Before = Pane->Video();
        QVERIFY(Before);
        QVERIFY(Window.Handle({{"action", "reload"}, {"documentId", Id}})["accepted"].toBool());
        QTRY_VERIFY(!Before && Pane->Video());
        QTRY_VERIFY_WITH_TIMEOUT(snapshot(Pane->Video()).state_ == State::Playing ||
                                 snapshot(Pane->Video()).state_ == State::Ready, 15000);
        QTRY_VERIFY(Window.RequestClose());
    }

    void subtitleDialogChanges()
    {
        const QJsonObject Current{{"size", 125}, {"bottom", 10}, {"color", "#FFFF00"}};
        SubtitleDialog Dialog(Current, nullptr, nullptr);
        auto* Size = Dialog.findChild<QSlider*>("video.subtitle.size");
        QVERIFY(Size);
        Size->setValue(140);
        QCOMPARE(Dialog.Values(), QJsonObject({{"size", 140}}));
        Size->setValue(125);
        QVERIFY(Dialog.Values().isEmpty());
        for (auto* Button : Dialog.findChildren<QPushButton*>())
            if (Button->text() == "기본값으로") Button->click();
        QCOMPARE(Dialog.Values(), QJsonObject({{"size", 100}, {"bottom", 6}, {"color", "#FFFFFF"}}));
    }

    void subtitleSettingsPage()
    {
        VideoSettingsPage Page;
        const QJsonObject Initial{{"size", 125}, {"bottom", 10}, {"color", "#FFFFFF"}};
        Page.Load({{"subtitle", Initial}, {"autoSubtitle", true}});
        for (auto* Button : Page.findChildren<QPushButton*>())
            if (Button->text() == "자막 설정…") Button->click();
        auto* Dialog = Page.findChild<SubtitleDialog*>();
        QVERIFY(Dialog);
        auto* Size = Dialog->findChild<QSlider*>("video.subtitle.size");
        auto* Auto = Page.findChild<QCheckBox*>("hc.settings.video.autoSubtitle");
        QVERIFY(Size && Auto);
        Size->setValue(140);
        Auto->setChecked(false);
        Dialog->accept();
        auto Latest = Initial;
        Latest["color"] = "#F8E08E";
        const auto Saved = Page.Save({{"subtitle", Latest}});
        QVERIFY(!Saved["autoSubtitle"].toBool(true));
        Latest["size"] = 140;
        QCOMPARE(Saved["subtitle"].toObject(), Latest);
    }

    void subtitleFromFullscreen()
    {
        FakeVideoSession Session;
        VideoPlayerWidget Player(&Session, VideoPlayerWidget::Mode::Viewer);
        Player.SetSettings({{"subtitle", QJsonObject{{"size", 125}, {"bottom", 10}}}});
        Player.show();
        Player.ToggleFullscreen();
        auto* Full = Player.findChild<VideoPlayerWidget*>();
        QVERIFY(Full);
        QSignalSpy Changes(&Player, &VideoPlayerWidget::SubtitleChanged);
        auto OpenDialog = [](VideoPlayerWidget* Owner) {
            auto* Menu = Owner->CreateMenu(VideoPlayerWidget::Menu::Subtitle, Owner);
            for (auto* Item : Menu->actions())
                if (Item->text() == "자막 설정…") Item->trigger();
            return Owner->findChild<SubtitleDialog*>(Qt::FindDirectChildrenOnly);
        };
        auto* Dialog = OpenDialog(Full);
        QVERIFY(Dialog);
        auto* Size = Dialog->findChild<QSlider*>("video.subtitle.size");
        QVERIFY(Size);
        Size->setValue(140);
        Dialog->accept();
        QCOMPARE(Changes.size(), 1);
        QCOMPARE(Changes.first().first().toJsonObject(), QJsonObject({{"size", 140}}));
        Player.ToggleFullscreen();
        QTRY_VERIFY(!Player.Fullscreen());
        auto* Reopened = OpenDialog(&Player);
        QVERIFY(Reopened);
        auto* ReopenedSize = Reopened->findChild<QSlider*>("video.subtitle.size");
        auto* Bottom = Reopened->findChild<QSlider*>("video.subtitle.bottom");
        QVERIFY(ReopenedSize && Bottom);
        QCOMPARE(ReopenedSize->value(), 140);
        QCOMPARE(Bottom->value(), 10);
    }

    void subtitleConcurrentSave()
    {
        using namespace hc::settings;
        const QDir Config(qApp->property("documentViewsConfigDir").toString());
        const QJsonObject Options{{"config", Config.filePath("HyperCommander.json")}};
        VideoDocument First(put("first.mp4"), Options, nullptr);
        VideoDocument Second(put("second.mp4"), Options, nullptr);
        emit First.findChild<VideoPlayerWidget*>()->SubtitleChanged({{"color", "#FFFF00"}});
        emit Second.findChild<VideoPlayerWidget*>()->SubtitleChanged({{"size", 140}});
        Repository Read(Config.path());
        auto Subtitle = Read.Read(Section::General).toObject()["videoPlayer"].toObject()["subtitle"].toObject();
        QCOMPARE(Subtitle["size"].toInt(), 140);
        QCOMPARE(Subtitle["color"].toString(), "#FFFF00");
    }

    void viewerExternalSubtitles()
    {
        class TransferSession final : public IVideoSession
        {
        public:
            void Submit(const Command& C) override { commands_.append(C); }
            void Ready()
            {
                MediaInfo Media;
                Media.size_ = {1280, 720};
                publishInfo(Media);
                PlaybackSnapshot StateNow;
                StateNow.state_ = State::Ready;
                StateNow.subtitle_ = 1;
                publishSnapshot(StateNow);
            }
            void Add(QString Path, Source Kind, int Id)
            {
                auto Media = Info();
                Media.subtitles_.append({Id, "ko", "SRT", {}, Path, false, false, false, Kind});
                publishInfo(Media);
            }
            QList<Command> commands_;
        };
        const auto Primary = put("manual.srt"), Other = put("later.srt");
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        VideoDocument Document(put("external.mkv"), {{"config", QDir(Config).filePath("HyperCommander.json")}}, nullptr);
        auto* Session = new TransferSession;
        PlaybackSnapshot Previous;
        Previous.state_ = State::Paused;
        Previous.subtitle_ = 768;
        Previous.secondary_ = 512;
        Previous.audio_ = -1;
        const QJsonObject Handoff{{"snapshot", ToJson(Previous)},
            {"subtitle", QJsonObject{{"source", int(Source::Manual)}, {"path", Primary}}},
            {"secondary", QJsonObject{{"source", int(Source::Sidecar)}, {"path", Other}}}};
        VideoDocumentFixture::Transfer(&Document, Session, Handoff);
        Session->Ready();
        const auto Count = [&](Action Type, int Id) {
            return std::count_if(Session->commands_.cbegin(), Session->commands_.cend(),
                [&](const Command& C) { return C.action_ == Type && C.value_ == Id; });
        };
        QCOMPARE(Count(Action::SelectSubtitle, 768), 0);
        QCOMPARE(Count(Action::SelectSecondarySubtitle, 512), 0);
        QCOMPARE(Count(Action::SelectAudio, -1), 1);
        auto Add = std::find_if(Session->commands_.cbegin(), Session->commands_.cend(), [&](const Command& C) {
            return C.action_ == Action::AddSubtitleFile && C.text_ == Primary;
        });
        QVERIFY(Add != Session->commands_.cend());
        QCOMPARE(Add->value_, 1);
        Command Received;
        QVERIFY(FromJson(ToJson(*Add), Received));
        QCOMPARE(Received.value_, 1);
        QCOMPARE(Received.text_, Primary);
        Session->Add(put("different.srt"), Source::Sidecar, 512);
        QCOMPARE(Count(Action::SelectSecondarySubtitle, 512), 0);
        Session->Add(Other, Source::Sidecar, 515);
        Session->Add(Primary, Source::Manual, 770);
        QCOMPARE(Count(Action::SelectSubtitle, 770), 1);
        QCOMPARE(Count(Action::SelectSecondarySubtitle, 515), 1);
    }

    void viewerTransferAndNavigation()
    {
        DocumentWorkspaceWidget Window(root_.filePath("transfer"), true);
        Window.resize(1200, 750);
        Window.show();
        PlaybackSnapshot Previous;
        Previous.state_ = State::Paused;
        Previous.positionMs_ = 161000;
        Previous.rate_ = 1.5;
        Previous.volume_ = 127;
        Previous.muted_ = true;
        Previous.audio_ = 2;
        Previous.subtitle_ = 3;
        Previous.secondary_ = 4;
        Previous.subtitleDelayMs_ = 500;
        Previous.audioDelayMs_ = -250;
        const auto A = put("one.mkv");
        const auto B = put("two.mp4");
        const auto Id = open(Window, B, {{"snapshot", ToJson(Previous)}, {"order", QJsonArray{"two.mp4", "code.ts", "one.mkv"}}});
        QVERIFY(!Id.isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Ready, 15000);
        QTRY_COMPARE(snapshot(Video).audioDelayMs_, -250);
        QCOMPARE(snapshot(Video).subtitleDelayMs_, 500);
        QCOMPARE(snapshot(Video).positionMs_, 161000);
        QCOMPARE(snapshot(Video).volume_, 127);
        QVERIFY(snapshot(Video).muted_);
        QCOMPARE(snapshot(Video).rate_, 1.5);
        QCOMPARE(snapshot(Video).audio_, 2);
        QCOMPARE(snapshot(Video).subtitle_, 3);
        QCOMPARE(snapshot(Video).secondary_, 4);
        QVERIFY(hasMenu(Window, tr("재생(&P)")));
        QVERIFY(hasMenu(Window, tr("자막 · 오디오(&S)")));
        QVERIFY(Window.findChild<VideoChapters*>());
        QTRY_COMPARE(Video->State()["count"].toInt(), 2);
        QCOMPARE(Video->StatusFields().last().text_, "1 / 2");
        QVERIFY(Video->Execute("hc.video.next"));
        QTRY_COMPARE(Window.Snapshot()["documents"].toArray().first().toObject()["path"].toString(), A);
        QTRY_COMPARE(snapshot(Video).state_, State::Playing);
        QCOMPARE(Video->StatusFields().last().text_, "2 / 2");
        QVERIFY(Video->Execute("hc.video.previous"));
        QTRY_COMPARE(Window.Snapshot()["documents"].toArray().first().toObject()["path"].toString(), B);
        QTRY_VERIFY(Window.RequestClose());
    }

    void previewPosterAndPlayback()
    {
        DocumentWorkspaceWidget Window(root_.filePath("preview"), true, nullptr, true);
        Window.setProperty("hc.compactPreview", true);
        Window.show();
        QVERIFY(!open(Window, put("poster.mp4")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video && !Video->Toolbar());
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Ready, 15000);
        QCOMPARE(snapshot(Video).positionMs_, 50400);
        QVERIFY(Window.findChild<VideoPlayerWidget*>());
        QVERIFY(!Window.findChild<QWidget*>("documentWindowChrome"));
        QVERIFY(Video->Execute("hc.video.playPause"));
        QTRY_COMPARE(snapshot(Video).state_, State::Playing);
        if (qEnvironmentVariableIsSet("HC_VIDEO_UI_SHOTS")) {
            Window.resize(712, 546);
            VideoDocumentFixture Fixture(Video);
            QTRY_COMPARE(snapshot(Video).state_, State::Ready);
            QTest::qWait(120);
            Fixture.Shot(&Window, "Preview");
        }
        QTRY_VERIFY(Window.RequestClose());
    }

    void viewerKeysAndTabs()
    {
        DocumentWorkspaceWidget Window(root_.filePath("keys"), true);
        Window.show();
        const auto CheckTabs = [&](int Px) {
            int Visible = 0;
            for (auto* Tab : Window.findChildren<QWidget*>()) {
                if (!Tab->isVisible() || !Tab->property("fmDockTab").toBool()) continue;
                QCOMPARE(QFontInfo(Tab->font()).pixelSize(), Px);
                ++Visible;
            }
            QVERIFY(Visible > 0);
        };
        const auto Id = open(Window, put("keys.mkv"));
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        auto* Player = Window.findChild<VideoPlayerWidget*>();
        QVERIFY(Video && Player);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        QTest::keyClick(Player, Qt::Key_F11);
        QTRY_VERIFY(Video->Fullscreen());
        auto* Full = Player->findChild<VideoPlayerWidget*>();
        QVERIFY(Full);
        QTest::keyClick(Full, Qt::Key_Escape);
        QTRY_VERIFY(!Video->Fullscreen());
        QVERIFY(!Window.Snapshot()["closeRequested"].toBool());
        CheckTabs(15);
        QVERIFY(!open(Window, put("notes.txt", "notes")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Text);
        QTRY_COMPARE(snapshot(Video).state_, State::Paused);
        CheckTabs(12);
        QVERIFY(!hasMenu(Window, tr("재생(&P)")));
        QVERIFY(!hasMenu(Window, tr("자막 · 오디오(&S)")));
        auto* Focus = QApplication::focusWidget();
        QVERIFY(Focus);
        QTest::keyClick(Focus, Qt::Key_Tab, Qt::ControlModifier);
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        CheckTabs(15);
        auto* Common = Window.findChild<QToolBar*>("mainToolbar");
        auto* Side = Window.findChild<QWidget*>("fmDockSideBarLeft");
        QVERIFY(Common && Side);
        const QSize VideoChrome(Side->width(), Common->height());
        const auto ImagePath = root_.filePath("switch.png");
        QImage Sample(48, 32, QImage::Format_RGB32);
        Sample.fill(Qt::blue);
        QVERIFY(Sample.save(ImagePath));
        QVERIFY(!open(Window, ImagePath).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Image);
        QTest::qWait(100);
        QCOMPARE(QSize(Side->width(), Common->height()), VideoChrome);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab, Qt::ControlModifier);
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        QTest::keyClick(Player, Qt::Key_Escape);
        QTRY_VERIFY(Window.Snapshot()["closeRequested"].toBool());
    }

    void viewerDesign_data()
    {
        QTest::addColumn<bool>("Dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    void viewerDesign()
    {
        QFETCH(bool, Dark);
        if (QGuiApplication::platformName() != "offscreen") QSKIP("Pixel comparisons require the controlled offscreen display.");
        using Theme = fm::style::ThemeManager;
        // Keep the product family. Offscreen's system font may resolve to an arbitrary installed family.
        const auto Previous = QApplication::font();
        const auto PreviousMenu = QApplication::font("QMenu");
        const auto PreviousBar = QApplication::font("QMenuBar");
        const auto Restore = qScopeGuard([=] {
            QApplication::setFont(Previous);
            QApplication::setFont(PreviousMenu, "QMenu");
            QApplication::setFont(PreviousBar, "QMenuBar");
        });
        auto Platform = Previous;
        Platform.setPixelSize(12);
        QApplication::setFont(Platform);
        DocumentWorkspaceWidget Window(root_.filePath("design"), true);
        const QJsonObject Fonts{{"areas", QJsonObject{{"documentChrome", "viewer"}}}};
        const QJsonObject Product{{"appearance", QJsonObject{{"fonts", Fonts}}}};
        QVERIFY(DocumentThemeAdapter::ApplyProductTheme(Product, &Window));
        auto& Frame = Window;
        Frame.setFixedSize(1440, 900);
        Frame.show();
        const auto Path = put("산의 하루.mkv");
        QVERIFY(!open(Window, Path, {{"order", QJsonArray{"산의 하루.mkv", "둘.mkv", "셋.mp4", "넷.webm"}}}).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        Theme::instance().setScheme(Dark ? Theme::Scheme::Dark : Theme::Scheme::Light);
        VideoDocumentFixture Fixture(Video);
        QTRY_COMPARE(snapshot(Video).state_, State::Ready);
        auto* Player = Fixture.player_;
        auto* Chapters = Window.findChild<VideoChapters*>();
        QVERIFY(Chapters);
        QTRY_COMPARE(Chapters->count(), 5);
        QTRY_VERIFY(Chapters->item(4)->data(Qt::DecorationRole).isValid());
        QTRY_VERIFY(Chapters->isVisible());
        Frame.activateWindow();
        Player->setFocus();
        auto* Menu = Window.findChild<QMenuBar*>("mainMenu");
        auto* Common = Window.findChild<QToolBar*>("mainToolbar");
        auto* Status = Window.findChild<QWidget*>("documentStatusRow");
        QVERIFY(Menu && Common && Status);
        // 이미지와 함께 열 때 움직이지 않게 왼쪽 열과 공통 도구 줄은 제품 문서 규격을 따른다.
        QTest::qWait(200);
        Player->ShowOsd("2:41부터 이어 봅니다 · 처음부터 Home", 3500);
        const auto CheckFonts = [&] {
            auto* Bar = Player->findChild<QWidget*>("video.subtitle");
            auto* Field = Window.findChild<QLabel*>("status.video.0");
            QVERIFY(Bar && Field);
            auto Pixels = [](QWidget* W) { return QFontInfo(W->font()).pixelSize(); };
            int Tabs = 0, Labels = 0;
            for (auto* W : Window.findChildren<QWidget*>()) {
                if (W->isVisible() && W->property("fmDockTab").toBool()) {
                    QCOMPARE(Pixels(W), 15);
                    QVERIFY(W->width() >= W->sizeHint().width());
                    ++Tabs;
                }
            }
            QVERIFY(Tabs > 0);
            QCOMPARE(Pixels(Bar), 15);
            QCOMPARE(Pixels(Field), 12);
            QCOMPARE(Pixels(Video->Toolbar()), 15);
            for (auto* Button : Video->Toolbar()->findChildren<QToolButton*>()) {
                if (Button->isVisible() && Button->toolButtonStyle() == Qt::ToolButtonTextBesideIcon) {
                    QCOMPARE(Pixels(Button), 15);
                    ++Labels;
                }
            }
            QCOMPARE(Labels, 3);
            QCOMPARE(Pixels(Chapters), 15);
        };
        CheckFonts();
        const QJsonObject ScreenFonts{{"areas", QJsonObject{{"documentChrome", "screen"}}}};
        QVERIFY(DocumentThemeAdapter::ApplyProductTheme({{"appearance", QJsonObject{{"fonts", ScreenFonts}}}}, &Window));
        Theme::instance().setScheme(Dark ? Theme::Scheme::Light : Theme::Scheme::Dark);
        QCoreApplication::processEvents();
        CheckFonts();
        QVERIFY(DocumentThemeAdapter::ApplyProductTheme(Product, &Window));
        Theme::instance().setScheme(Dark ? Theme::Scheme::Dark : Theme::Scheme::Light);
        QCoreApplication::processEvents();
        CheckFonts();
        // The shared dock uses an 8px splitter after the outline. Check content against its actual edge.
        const int Left = Chapters->mapTo(&Frame, QPoint(Chapters->width(), 0)).x() + 8 - 288;
        const int Top = Common->height() - 39;
        const auto Name = QString(Dark ? "ViewerDark" : "Viewer");
        Fixture.Shot(&Frame, Name);
        const auto Capture = Frame.grab().toImage();
        const auto Pixel = [&](int X, int Y) {
            return Capture.pixelColor(qRound(X * Capture.devicePixelRatio()), qRound(Y * Capture.devicePixelRatio()));
        };
        const QColor Chrome(Dark ? "#2b2b27" : "#ecebe3");
        const QColor Selected(Dark ? "#2a3a55" : "#dce6f7");
        qInfo() << "video.colors" << Pixel(3, 45) << Pixel(1333, 73) << Pixel(1200, 150 + Top)
            << Pixel(251, 478) << Pixel(230, 324) << Pixel(700, 889);
        const auto Rect = [&Frame](QWidget* Widget) { return QRect(Widget->mapTo(&Frame, QPoint()), Widget->size()); };
        for (QWidget* Widget : QList<QWidget*>{Menu, Common, Video->Toolbar(), Chapters, Player, Status})
            qInfo() << Widget->objectName() << Rect(Widget) << Widget->font().pixelSize() << Widget->palette().color(QPalette::Window);
        for (auto* Button : Video->Toolbar()->findChildren<QToolButton*>())
            if (Button->isVisible()) qInfo() << Button->toolTip() << Rect(Button) << Button->font().pixelSize();
        QStringList Fields;
        for (const auto& Field : Video->StatusFields()) Fields << Field.text_;
        qInfo() << Fields;
        for (auto* Entry : Menu->actions()) {
            const auto Box = Menu->actionGeometry(Entry);
            qInfo() << Entry->text() << Box;
            if (!Entry->menu() || (!Entry->text().startsWith("재생") && !Entry->text().startsWith("자막"))) continue;
            auto* Popup = Entry->menu();
            Popup->popup(Menu->mapToGlobal(Box.bottomLeft()) + QPoint(0, 1));
            QTRY_VERIFY(Popup->isVisible());
            QVERIFY(!Popup->actions().isEmpty());
            const auto Origin = Menu->mapToGlobal(Box.bottomLeft()) + QPoint(0, 1);
            QVERIFY((Popup->pos() - Origin).manhattanLength() <= 1);
            Fixture.Shot(&Frame, Name + (Entry->text().startsWith("재생") ? "Play" : "Tracks"), Popup);
            Popup->close();
        }
        Fixture.session_->SeekTo(396000);
        Fixture.session_->Play();
        Player->ToggleFullscreen();
        QTRY_VERIFY(Player->Fullscreen());
        auto* Full = Player->findChild<VideoPlayerWidget*>();
        QVERIFY(Full);
        Full->findChild<VideoSurface*>()->installEventFilter(&Fixture);
        // 문서 시안은 900px 높이이고 전체 화면 시안은 810px이다. 실제 전체 화면 진입을
        // 확인한 뒤 오프스크린 QPA가 다음 리사이즈 때 화면 전체를 다시 채우지 않게 한다.
        QVERIFY(Full->isFullScreen());
        Full->setWindowState(Qt::WindowNoState);
        Full->move(0, 0);
        Full->setFixedSize(1440, 810);
        QTest::qWait(120);
        const auto Screen = QString(Dark ? "FullscreenDark" : "Fullscreen");
        Fixture.Shot(Full, Screen);
        Fixture.session_->Pause();
        Fixture.session_->SeekTo(450000);
        Fixture.session_->SelectSecondarySubtitle(3);
        QTRY_COMPARE(Fixture.session_->Snapshot().positionMs_, 450000);
        QTRY_COMPARE(Fixture.session_->Snapshot().secondary_, 3);
        auto* Button = Full->findChild<QAbstractButton*>("video.subtitle");
        QVERIFY(Button);
        QTest::mouseClick(Button, Qt::LeftButton);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        auto* Subtitle = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        Fixture.Shot(Full, Screen + "Menu", Subtitle);
        QCOMPARE(Full->size(), QSize(1440, 810));
        const auto Panel = Subtitle->geometry().marginsRemoved(Subtitle->contentsMargins());
        qInfo() << "video.subtitle" << Panel << Button->mapToGlobal(QPoint());
        QCOMPARE(Panel.size(), QSize(320, 372));
        QCOMPARE(Panel.bottom() + 9, Button->mapToGlobal(QPoint()).y());
        Subtitle->close();
        Video->ExitFullscreen();
        QTRY_VERIFY(!Player->Fullscreen());
        QCOMPARE(Fields, QStringList({"3840 × 2160 px", "23.976 fps", "HEVC 10-bit", "하드웨어 디코딩",
            "오디오: 한국어 5.1", "자막: 한국어", "1.0×", "1 / 4"}));
        QCOMPARE(Frame.size(), QSize(1440, 900));
        const auto Near = [](QRect A, QRect B) {
            return qAbs(A.x() - B.x()) <= 1 && qAbs(A.y() - B.y()) <= 1
                && qAbs(A.width() - B.width()) <= 1 && qAbs(A.height() - B.height()) <= 1;
        };
        QVERIFY(Near(Rect(Menu), {0, 32, 1440, 32}));
        QVERIFY(Near(Rect(Common), {0, 64, 1440, 32}));
        QVERIFY(Near(Rect(Video->Toolbar()), {288 + Left, 136 + Top, 1152 - Left, 40}));
        for (auto* Action : Common->actions()) {
            const auto Id = Action->property("documentProxyOf").toString();
            if (!Action->isVisible() || Id.isEmpty()) continue;
            qInfo() << Id << Action->isEnabled() << Rect(Common->widgetForAction(Action));
            if (Id == "openDocument") {
                QVERIFY(Action->isEnabled());
                QVERIFY(Near(Rect(Common->widgetForAction(Action)), {8, 64, 32, 32}));
            } else if (Id == "saveDocument" || Id == "undoDocument" || Id == "redoDocument") {
                QVERIFY(!Action->isEnabled());
            }
        }
        const auto Buttons = Video->Toolbar()->actions();
        for (int I = 0; I < 3; ++I) {
            auto* Tool = Video->Toolbar()->widgetForAction(Buttons.at(I + 1));
            QVERIFY(Tool && Near(Rect(Tool), {296 + Left + 36 * I, 140 + Top, 32, 32}));
        }
        for (auto* Tool : Video->Toolbar()->findChildren<QToolButton*>()) {
            if (!Tool->isVisible() || !Tool->defaultAction()) continue;
            const auto Id = Tool->defaultAction()->objectName();
            const auto Body = Rect(Tool).marginsRemoved(Tool->contentsMargins());
            if (Id == "hc.video.save" || Id == "hc.video.loop" || Id == "hc.video.info") {
                qInfo() << Id << Body;
                const int TextX = Id == "hc.video.save" ? 458 + Left : Id == "hc.video.loop" ? 586 + Left : 1350;
                QVERIFY(qAbs(Body.left() + 24 - TextX) <= 1);
            }
        }
        QVERIFY(Near(Rect(Player), {288 + Left, 176 + Top, 1152 - Left, 700 - Top}));
        QVERIFY(Near(Rect(Status), {0, 876, 1440, 24}));
        QCOMPARE(QFontInfo(Menu->font()).pixelSize(), 15);
        QCOMPARE(QFontInfo(Video->Toolbar()->font()).pixelSize(), 15);
        const auto* StatusItem = Window.findChild<QLabel*>("status.video.0");
        QVERIFY(StatusItem);
        QCOMPARE(QFontInfo(StatusItem->font()).pixelSize(), 12);
        QCOMPARE(Chapters->item(2)->text(), "한낮");
        QVERIFY(Chapters->height() >= 352);
        QCOMPARE(Pixel(3, 45), Chrome);
        QCOMPARE(Pixel(1333, 73), Chrome);
        QCOMPARE(Pixel(1200, 150 + Top), Chrome);
        QCOMPARE(Pixel(230, 324), Selected);
        QCOMPARE(Pixel(700, 889), Chrome);
        QVERIFY(qAbs(Chapters->visualItemRect(Chapters->item(0)).height() - 64) <= 1);
        QTRY_VERIFY(Window.RequestClose());
    }

    void externalVideoChanges()
    {
        DocumentWorkspaceWidget Window(root_.filePath("changes"));
        Window.show();
        const auto Path = put("changed.mp4");
        QVERIFY(!open(Window, Path).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        QPointer<VideoDocument> Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        QVERIFY(!put("changed.mp4", "replacement video").isEmpty());
        const auto Error = [&] { return Window.Snapshot()["documents"].toArray().first().toObject()["error"].toString(); };
        QTRY_VERIFY_WITH_TIMEOUT(!Video || Error() == "document-external-changed", 10000);
        if (auto* Prompt = Window.findChild<QDialog*>("externalChangePrompt")) Prompt->reject();
        QTRY_VERIFY(Window.findChild<VideoDocument*>());
        QVERIFY(QFile::remove(Path));
        QTRY_COMPARE_WITH_TIMEOUT(Error(), "document-external-missing", 10000);
        QTRY_VERIFY(Window.RequestClose());
    }

    void externalVideoReplay_data()
    {
        QTest::addColumn<QString>("Mode");
        for (const auto* Name : {"rename", "delete", "restore", "pip", "external", "external-restore", "cancel", "retry-playing", "retry-paused"})
            QTest::newRow(Name) << QString(Name);
    }

    void externalVideoReplay()
    {
        QFETCH(QString, Mode);
        // Use a private host and a real silent stream. The test pattern can
        // open nonexistent files and cannot verify the player's error page.
        QTemporaryDir Config;
        QVERIFY(Config.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
        const auto Reset = qScopeGuard([&] {
            qApp->setProperty("documentViewsConfigDir", Previous);
            qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
        });
        qApp->setProperty("documentViewsConfigDir", Config.path());
        qunsetenv("HC_VIDEO_PATTERN_TEST");
        DocumentWorkspaceWidget Window(Config.filePath("workspace"));
        Window.resize(960, 680);
        Window.show();
        const auto Name = "watched-" + Mode + ".mp4";
        const QByteArray Stream = QByteArray("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n")
            + (QByteArray("FRAME\n") + QByteArray(64 * 54, char(128))).repeated(625);
        const auto Path = put(Name, Stream);
        const auto Id = open(Window, Path);
        QVERIFY(!Id.isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        QPointer<VideoDocument> Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        auto* Session = VideoDocumentFixture::Session(Video);
        auto* Client = VideoDocumentFixture::Client(Video);
        auto* Player = Video->findChild<VideoPlayerWidget*>();
        QVERIFY(Player);
        const auto Error = [&] { return Window.Snapshot()["documents"].toArray().first().toObject()["error"].toString(); };
        const auto Marked = [&] {
            for (const auto* Dock : Window.findChildren<fm::dock::DockWidget*>())
                if (Dock->isAncestorOf(Video)) return !Dock->errorText().isEmpty();
            return false;
        };
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        const bool Retry = Mode.startsWith("retry-");
        const bool Moving = Mode == "retry-playing";
        Session->SeekTo(14000);
        QTRY_VERIFY(snapshot(Video).positionMs_ >= 14000);
        if (!Moving) {
            Session->Pause();
            QTRY_COMPARE(snapshot(Video).state_, State::Paused);
        }
        const auto Position = snapshot(Video).positionMs_;
        if (Mode == "pip") {
            QVERIFY(Video->Execute("hc.video.pip"));
            QTRY_VERIFY(Video->State()["away"].toBool() && Client->OwnsPip());
        }
        QSignalSpy Released(Session, &IVideoSession::FileReleased);
        if (!Mode.startsWith("external")) {
            Client->ReleaseIfTarget({Path}, 83);
            QTRY_COMPARE(Released.size(), 1);
        }
        if (Mode == "rename") QVERIFY(QFile::rename(Path, Path + ".moved"));
        else QVERIFY(QFile::remove(Path));
        QTRY_COMPARE_WITH_TIMEOUT(Error(), "document-external-missing", 10000);
        QTRY_COMPARE(Released.size(), 1);
        QVERIFY(Video && Marked());
        const auto StatusError = [&] {
            auto* Field = Window.findChild<QWidget*>("status.state");
            return Field && Field->isVisible() ? Field->toolTip() : QString{};
        };
        const auto Missing = StatusError();
        QVERIFY(!Missing.isEmpty());
        QCOMPARE(snapshot(Video).state_, State::Idle);
        const bool Restore = Mode.endsWith("restore");
        if (Restore) {
            QCOMPARE(put(Name, Stream), Path);
            QTest::qWait(500);
            QVERIFY(Video && !Window.findChild<QDialog*>("externalChangePrompt"));
            QCOMPARE(snapshot(Video).state_, State::Idle);
        }
        if (Mode == "cancel") {
            QVERIFY(Window.Handle({{"action", "cancel"}, {"documentId", Id}})["accepted"].toBool());
            Session->Play();
            QCOMPARE(snapshot(Video).state_, State::Idle);
        } else {
            auto* Play = Player->findChild<QAbstractButton*>("video.playPause");
            QVERIFY(Play && Play->isEnabled());
            Play->click();
            QCOMPARE(snapshot(Video).state_, State::Opening);
            if (Moving) QVERIFY(snapshot(Video).positionMs_ >= Position);
            else QCOMPARE(snapshot(Video).positionMs_, Position);
            if (Restore) {
                QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 10000);
                QTRY_VERIFY(Error().isEmpty() && !Marked() && StatusError() != Missing);
                QVERIFY(snapshot(Video).positionMs_ >= Position);
            } else {
                QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Failed, 10000);
                auto* ErrorPage = Player->findChild<QScrollArea*>();
                QTRY_VERIFY(ErrorPage && ErrorPage->isVisible() && ErrorPage->widget());
                QVERIFY(Marked());
                if (Retry) {
                    QCOMPARE(put(Name, Stream), Path);
                    auto* Button = ErrorPage->widget()->findChild<QAbstractButton*>("errorAction.retry");
                    QVERIFY(Button && Button->isEnabled());
                    Button->click();
                    QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 10000);
                    QVERIFY(snapshot(Video).positionMs_ >= Position);
                    QTRY_VERIFY(Error().isEmpty() && !Marked() && StatusError() != Missing);
                    QVERIFY(QFile::remove(Path));
                    QTRY_COMPARE_WITH_TIMEOUT(Error(), "document-external-missing", 10000);
                    QTRY_COMPARE(Released.size(), 2);
                }
            }
        }
        QTRY_VERIFY(Window.RequestClose());
    }

    void videoSettingsReload()
    {
        using namespace hc::settings;
        Repository Profile(qApp->property("documentViewsConfigDir").toString());
        const auto Before = Profile.Read(Section::General).toObject();
        const auto Keys = Profile.Read(Section::Shortcuts).toObject();
        auto General = Before;
        auto Shortcuts = Keys;
        const auto Restore = qScopeGuard([&] {
            Profile.Put(Section::General, Before);
            Profile.Put(Section::Shortcuts, Keys);
        });
        General["videoPlayer"] = QJsonObject{{"viewerStart", "still"}, {"volume", 41}, {"posterPercent", 20}};
        QVERIFY(Profile.Put(Section::General, General));
        DocumentWorkspaceWidget Window(root_.filePath("preferences"), true);
        Window.show();
        QVERIFY(!open(Window, put("settings.mp4")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Ready, 15000);
        QCOMPARE(snapshot(Video).positionMs_, 100800);
        QCOMPARE(snapshot(Video).volume_, 41);
        General["videoPlayer"] = QJsonObject{{"volume", 97}};
        Shortcuts["videoView"] = QJsonObject{{"Space", QJsonValue::Null}, {"K", "hc.video.playPause"}};
        QVERIFY(Profile.Put(Section::Shortcuts, Shortcuts));
        QVERIFY(Profile.Put(Section::General, General));
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).volume_, 97, 10000);
        auto* Player = Video->findChild<VideoPlayerWidget*>();
        QVERIFY(Player);
        QTest::keyClick(Player, Qt::Key_K);
        QTRY_COMPARE(snapshot(Video).state_, State::Playing);
        QTRY_VERIFY(Window.RequestClose());
    }

    void viewerPlayingTransfer()
    {
        DocumentWorkspaceWidget Window(root_.filePath("playing-transfer"), true);
        Window.show();
        PlaybackSnapshot Previous;
        Previous.state_ = State::Playing;
        Previous.positionMs_ = 13000;
        Previous.muted_ = true;
        QVERIFY(!open(Window, put("playing-transfer.mp4"), {{"snapshot", ToJson(Previous)}}).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        QTRY_VERIFY(snapshot(Video).positionMs_ > Previous.positionMs_);
        QVERIFY(snapshot(Video).muted_);
        QTRY_VERIFY(Window.RequestClose());
    }

    void viewerStartsHidden()
    {
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        VideoDocument Video(put("background-start.mkv"), {{"config", QDir(Config).filePath("HyperCommander.json")}}, nullptr);
        Video.SetHiddenTab(true);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(&Video).state_, State::Paused, 15000);
    }

    void pipViewerPlayback_data()
    {
        QTest::addColumn<QString>("Target");
        QTest::addColumn<bool>("Paused");
        for (auto Name : {"new", "existing", "return", "layout"})
            for (bool Pause : {false, true})
                QTest::newRow(qPrintable(QString(Name) + (Pause ? "-paused" : "-playing"))) << QString(Name) << Pause;
    }

    void pipViewerPlayback()
    {
        QFETCH(QString, Target);
        QFETCH(bool, Paused);
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        const auto Path = put("playing-pip.mkv");
        DocumentWorkspaceWidget Window(root_.filePath("play-" + Target), true);
        Window.show();
        VideoClient Owner(Config);
        Owner.SetRole(ClientRole::Standalone);
        auto* S = Owner.CreateSession();
        const bool Returning = Target == "return";
        VideoDocument* Video = nullptr;
        if (Returning) {
            QVERIFY(!open(Window, Path).isEmpty());
            QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
            Video = Window.findChild<VideoDocument*>();
            QVERIFY(Video);
            S = VideoDocumentFixture::Session(Video);
        } else {
            if (Target == "existing") {
                QVERIFY(!open(Window, put("first.txt", "first")).isEmpty());
                QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Text);
            }
            OpenRequest Request;
            Request.path_ = Request.itemKey_ = Path;
            Request.start_ = Start::MutedPlay;
            S->Open(Request);
        }
        QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 10000);
        if (Paused) {
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
        }
        if (Returning) {
            QVERIFY(Video->Execute("hc.video.pip"));
            QTRY_VERIFY(Video->State()["away"].toBool());
            QVERIFY(!open(Window, put("away.txt", "away")).isEmpty());
            QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Text);
            auto* Player = Video->findChild<VideoPlayerWidget*>();
            QVERIFY(Player);
            emit Player->ReturnRequested();
        } else {
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            QVERIFY(!open(Window, Path, {{"takePip", S->Snapshot().positionMs_}, {"pipKey", Owner.PipId()}}).isEmpty());
        }
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_VERIFY(!Video->State()["away"].toBool() && snapshot(Video).place_ == Place::Viewer);
        QTRY_VERIFY(snapshot(Video).state_ == State::Playing || snapshot(Video).state_ == State::Paused);
        QTRY_VERIFY(Owner.PipId().isEmpty());
        if (Target == "layout") {
            // Simulate one synchronous layout pass in the active workspace.
            Video->hide();
            Video->show();
        }
        const auto Before = snapshot(Video).positionMs_;
        QTest::qWait(600);
        qInfo() << Target << "paused input" << Paused << "visible" << Video->isVisible()
                << "state" << int(snapshot(Video).state_) << "position" << Before << snapshot(Video).positionMs_;
        QCOMPARE(snapshot(Video).state_, Paused ? State::Paused : State::Playing);
        if (Paused) QCOMPARE(snapshot(Video).positionMs_, Before);
        else QVERIFY(snapshot(Video).positionMs_ > Before);
        QVERIFY(!open(Window, put("leave.txt", "leave")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Text);
        QTRY_COMPARE(snapshot(Video).state_, State::Paused);
        QTRY_VERIFY(Window.RequestClose());
    }

    void pipBeforeKey_data()
    {
        QTest::addColumn<QString>("Action");
        for (auto Name : {"return", "close", "release"}) QTest::newRow(Name) << QString(Name);
    }

    void pipBeforeKey()
    {
        QFETCH(QString, Action);
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        const auto Path = put("pending-" + Action + ".mkv");
        VideoDocument Document(Path, {{"config", QDir(Config).filePath("HyperCommander.json")}}, nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(&Document).state_, State::Playing, 15000);
        auto* Owner = VideoDocumentFixture::Client(&Document);
        auto* Player = Document.findChild<VideoPlayerWidget*>();
        QVERIFY(Player);
        QSignalSpy Returned(&Document, &VideoDocument::Returned);
        // Deliver the away snapshot but hold the ownership notification until
        // the clicks and their queued handlers have all run.
        QSignalBlocker Delay(Owner);
        QVERIFY(Document.Execute("hc.video.pip"));
        QTRY_VERIFY(Document.State()["away"].toBool() && Owner->OwnsPip());
        const auto Id = Owner->PipId();
        emit Player->ClosePipRequested();
        emit Player->ReturnRequested();
        if (Action == "close") emit Player->ClosePipRequested();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(Document.State()["away"].toBool());
        Delay.unblock();
        if (Action == "release") {
            Owner->ReleaseIfTarget({Path}, 80);
            QTRY_VERIFY(Owner->PipId().isEmpty());
        }
        emit Owner->PipChanged(Id);
        QTRY_VERIFY(!Document.State()["away"].toBool());
        if (Action != "release") {
            QTRY_COMPARE(snapshot(&Document).place_, Place::Viewer);
            QTRY_COMPARE(snapshot(&Document).state_, Action == "close" ? State::Paused : State::Playing);
        }
        QCOMPARE(Returned.size(), Action == "return" ? 1 : 0);
    }

    void releasedPlayback_data()
    {
        QTest::addColumn<QString>("Mode");
        for (auto Name : {"play", "toggle", "pip", "pip-next"}) QTest::newRow(Name) << QString(Name);
    }

    void releasedPlayback()
    {
        QFETCH(QString, Mode);
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        auto Path = put("released-" + Mode + ".mkv");
        VideoDocument Document(Path, {{"config", QDir(Config).filePath("HyperCommander.json")}}, nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(&Document).state_, State::Playing, 15000);
        auto* Session = VideoDocumentFixture::Session(&Document);
        auto* Owner = VideoDocumentFixture::Client(&Document);
        QSignalSpy Released(Session, &IVideoSession::FileReleased);
        QSignalSpy Navigated(&Document, &VideoDocument::Navigated);
        if (Mode.startsWith("pip")) {
            QVERIFY(Document.Execute("hc.video.pip"));
            QTRY_VERIFY(Document.State()["away"].toBool() && Owner->OwnsPip());
            if (Mode == "pip-next") {
                const auto Key = Owner->PipId();
                const auto Before = Owner->LastSequence();
                Path = put("released-last.mkv");
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                VideoDocumentFixture::ReplacePip(&Document, Path);
                QTRY_VERIFY(Owner->OwnsPip() && Owner->PipId() != Key && Owner->LastSequence() > Before);
            }
            // Seek and pause are asynchronous even in the pattern engine. Wait
            // for its next play acknowledgement before releasing this file.
            const auto Before = Owner->LastSequence();
            Command Seek{Action::SeekTo};
            Seek.positionMs_ = 87000;
            QVERIFY(Owner->ControlPip({Action::Pause}));
            QVERIFY(Owner->ControlPip(Seek));
            QVERIFY(Owner->ControlPip({Action::Play}));
            QTRY_VERIFY(Owner->LastSequence() > Before);
        } else {
            Session->SeekTo(87000);
            Session->Pause();
            QTRY_COMPARE(snapshot(&Document).state_, State::Paused);
        }
        Owner->ReleaseIfTarget({Path}, 81);
        QTRY_COMPARE(Released.size(), 1);
        QVERIFY(!Document.State()["away"].toBool());
        QSignalSpy States(Session, &IVideoSession::SnapshotChanged);
        Session->SeekTo(1000);
        Session->SetVolume(30);
        Session->Retry();
        Owner->ControlLast({Action::Toggle});
        QSignalSpy Fence(Owner, &VideoClient::TargetsReleased);
        Owner->ReleaseIfTarget({}, 82);
        QTRY_COMPARE(Fence.size(), 1);
        QVERIFY(States.isEmpty());
        QCOMPARE(snapshot(&Document).state_, State::Idle);
        if (Mode == "play") Session->Play();
        else QVERIFY(Document.Execute("hc.video.playPause"));
        QCOMPARE(snapshot(&Document).state_, State::Opening);
        QTRY_COMPARE(snapshot(&Document).state_, State::Playing);
        QVERIFY(snapshot(&Document).positionMs_ >= 87000 && snapshot(&Document).positionMs_ < 91000);
        if (Mode == "pip-next") {
            QVERIFY(!Navigated.isEmpty());
            QCOMPARE(Navigated.last().first().toString(), Path);
        }
    }

    void pipMutation_data()
    {
        QTest::addColumn<QString>("Operation");
        for (auto Name : {"move", "delete", "rename"}) QTest::newRow(Name) << QString(Name);
    }

    void pipMutation()
    {
        QFETCH(QString, Operation);
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        const auto Path = put(Operation + ".mkv");
        QVERIFY(!Path.isEmpty());
        VideoDocument Document(Path, {{"config", QDir(Config).filePath("HyperCommander.json")}}, nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(&Document).state_, State::Playing, 15000);
        auto* Session = VideoDocumentFixture::Session(&Document);
        auto* Owner = VideoDocumentFixture::Client(&Document);
        VideoClient Files(Config);
        Files.SetRole(ClientRole::Standalone);
        QVERIFY(Document.Execute("hc.video.pip"));
        QTRY_VERIFY(Document.State()["away"].toBool() && Owner->OwnsPip() && !Files.PipId().isEmpty());
        QSignalSpy Confirmed(&Files, &VideoClient::TargetsReleased);
        QSignalSpy Released(Session, &IVideoSession::FileReleased);
        QSignalSpy States(Session, &IVideoSession::SnapshotChanged);
        QSignalSpy Info(Session, &IVideoSession::InfoChanged);
        QTRY_VERIFY(Document.State()["count"].toInt() > 0);
        VideoDocumentFixture::PendStep(&Document);
        Files.ReleaseIfTarget({Path}, 71);
        QTRY_COMPARE(Confirmed.size(), 1);
        QTRY_VERIFY(!Document.State()["away"].toBool());
        if (Operation == "delete") {
            QVERIFY(QFile::remove(Path));
        } else if (Operation == "move") {
            QVERIFY(root_.isValid() && QDir(root_.path()).mkpath("target"));
            QVERIFY(QFile::rename(Path, root_.filePath("target/move.mkv")));
        } else {
            QVERIFY(QFile::rename(Path, root_.filePath("new-name.mkv")));
        }
        Session->Retry();
        // Drain the viewer pipe too. A new Open has both an immediate Opening
        // snapshot and a host reply before this session can be released again.
        QSignalSpy Fence(Owner, &VideoClient::TargetsReleased);
        Owner->ReleaseIfTarget({Path}, 72);
        QTRY_COMPARE(Fence.size(), 1);
        for (const auto& Row : States)
            QVERIFY(Row.first().value<PlaybackSnapshot>().state_ != State::Opening);
        QCOMPARE(Info.size(), 0);
        QVERIFY(!VideoDocumentFixture::Pending(&Document));
        QCOMPARE(Released.size(), 1);
        QCOMPARE(snapshot(&Document).state_, State::Idle);
        QVERIFY(!Session->CurrentSurface());
    }

    void pipSurvivesOwnerClose()
    {
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        DocumentWorkspaceWidget Window(root_.filePath("detach"), true);
        Window.show();
        QVERIFY(!open(Window, put("background.mp4")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Background = Window.findChild<VideoDocument*>();
        QVERIFY(Background);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Background).state_, State::Playing, 15000);
        const auto Id = open(Window, put("detached.mkv"));
        QVERIFY(!Id.isEmpty());
        QTRY_COMPARE(Window.findChildren<VideoDocument*>().size(), 2);
        QPointer<VideoDocument> Video;
        for (auto* Item : Window.findChildren<VideoDocument*>()) if (Item != Background) Video = Item;
        QVERIFY(Video);
        QTRY_COMPARE(snapshot(Video).state_, State::Playing);
        QTRY_COMPARE(snapshot(Background).state_, State::Paused);
        const auto Sequence = snapshot(Video).playSequence_;
        QVERIFY(Video->Execute("hc.video.pip"));
        QTRY_VERIFY(Video->State()["away"].toBool());
        // 이미 떠 있는 서비스에 새 뷰어가 연결된 상황을 재현한다.
        VideoClient NewViewer(Config);
        NewViewer.SetRole(ClientRole::Standalone);
        QTRY_VERIFY(!NewViewer.PipId().isEmpty());
        const auto PipId = NewViewer.PipId();
        Window.Handle({{"action", "close"}, {"documentId", Id}});
        QTRY_VERIFY(!Video);
        QCOMPARE(NewViewer.PipId(), PipId);
        QTRY_VERIFY(Window.RequestClose());
        const QJsonObject Handoff{{"takePip", 1000}, {"pipKey", PipId}};
        const auto Path = root_.filePath("detached.mkv");
        VideoDocument Returned(Path, {{"config", QDir(Config).filePath("HyperCommander.json")}, {"handoff", Handoff}}, nullptr);
        QTRY_COMPARE(snapshot(&Returned).state_, State::Playing);
        QCOMPARE(snapshot(&Returned).playSequence_, Sequence);
        QTRY_VERIFY(!Returned.Temporary());
        auto* Session = VideoDocumentFixture::Session(&Returned);
        QSignalSpy Released(Session, &IVideoSession::FileReleased);
        Session->ReleaseFile();
        QTRY_COMPARE(Released.count(), 1);
        QTest::qWait(400);
        QCOMPARE(snapshot(&Returned).state_, State::Idle);
    }

    void pipAfterTemporarySourceRemoved()
    {
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        VideoClient Owner(Config);
        Owner.SetRole(ClientRole::Standalone);
        auto* Session = Owner.CreateSession();
        OpenRequest Request;
        Request.path_ = Request.itemKey_ = put("temporary.mkv");
        Request.temporary_ = true;
        Request.start_ = Start::Play;
        Session->Open(Request);
        QTRY_COMPARE_WITH_TIMEOUT(Session->Snapshot().state_, State::Playing, 15000);
        const auto Sequence = Session->Snapshot().playSequence_;
        Owner.SendToPip(Session);
        QTRY_VERIFY(!Owner.PipId().isEmpty());
        QVERIFY(QFile::remove(Request.path_));
        DocumentWorkspaceWidget Window(root_.filePath("temporary-return"), true);
        Window.show();
        QVERIFY(!open(Window, Request.path_, {{"takePip", 2000}, {"pipKey", Owner.PipId()}}).isEmpty());
        QTRY_VERIFY(Window.CurrentKind() == DocumentViewKind::Video || Window.IsIdle());
        QCOMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Viewer = Window.findChild<VideoDocument*>();
        QVERIFY(Viewer);
        QTRY_COMPARE(snapshot(Viewer).state_, State::Playing);
        QCOMPARE(snapshot(Viewer).playSequence_, Sequence);
        QVERIFY(Viewer->Temporary());
        QTRY_VERIFY(Owner.PipId().isEmpty());
        QTRY_VERIFY(Window.RequestClose());
    }

    void stalePipKeepsReplacement()
    {
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        VideoClient Owner(Config);
        Owner.SetRole(ClientRole::Standalone);
        auto* Session = Owner.CreateSession();
        OpenRequest Request;
        Request.path_ = Request.itemKey_ = put("replacement.mkv");
        Request.start_ = Start::Play;
        Session->Open(Request);
        QTRY_COMPARE_WITH_TIMEOUT(Session->Snapshot().state_, State::Playing, 15000);
        Owner.SendToPip(Session);
        QTRY_VERIFY(!Owner.PipId().isEmpty());
        const auto Replacement = Owner.PipId();
        // 유효한 과거 키로 호스트까지 요청해야 교체한 PIP를 가로채지 않는지 검증된다.
        const auto Earlier = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(Earlier != Replacement);
        const QJsonObject Handoff{{"takePip", 32000}, {"pipKey", Earlier}};
        VideoDocument Viewer(put("previous.mkv"),
            {{"config", QDir(Config).filePath("HyperCommander.json")}, {"handoff", Handoff}}, nullptr);
        QTRY_COMPARE(snapshot(&Viewer).state_, State::Playing);
        QCOMPARE(Owner.PipId(), Replacement);
        QVERIFY(!Viewer.Temporary());
        QVERIFY(snapshot(&Viewer).positionMs_ >= 32000);
        Viewer.Cancel();
        auto* Remaining = Owner.TakePip(Place::Viewer, Replacement);
        QTRY_COMPARE(Remaining->Snapshot().state_, State::Playing);
        Remaining->Close();
    }

    void pipSurvivesTabAndReturn()
    {
        DocumentWorkspaceWidget Window(root_.filePath("pip"), true);
        Window.show();
        const auto Id = open(Window, put("pip.mkv"));
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        auto* Video = Window.findChild<VideoDocument*>();
        QVERIFY(Video);
        QTRY_COMPARE_WITH_TIMEOUT(snapshot(Video).state_, State::Playing, 15000);
        QVERIFY(Video->Execute("hc.video.pip"));
        QTRY_VERIFY(Video->State()["away"].toBool());
        QVERIFY(!open(Window, put("other.txt", "notes")).isEmpty());
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Text);
        QVERIFY(Video->State()["away"].toBool());
        auto* Player = Video->findChild<VideoPlayerWidget*>();
        QVERIFY(Player);
        emit Player->ReturnRequested();
        QTRY_COMPARE(Window.CurrentKind(), DocumentViewKind::Video);
        QTRY_COMPARE(snapshot(Video).place_, Place::Viewer);
        QVERIFY(!Video->State()["away"].toBool());
        QTRY_VERIFY(Window.RequestClose());
    }
};

int main(int Argc, char** Argv)
{
    qputenv("HC_VIDEO_PATTERN_TEST", "1");
    // 전체 화면의 크기는 QPA가 결정한다. 자식 프로세스에는 상대 경로를 전달하지 않는다.
    QTemporaryFile Screen("hc-video-screen-XXXXXX");
    const bool Offscreen = qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen";
    if (Offscreen) {
        const auto Scale = qMax(1., qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());
        const QJsonObject Display{{"name", "video"}, {"x", 0}, {"y", 0}, {"width", qRound(1440 * Scale)},
            {"height", qRound(900 * Scale)}, {"logicalDpi", 96}, {"logicalBaseDpi", 96}, {"dpr", 1.0}};
        if (!Screen.open()) return 1;
        Screen.write(QJsonDocument(QJsonObject{{"screens", QJsonArray{Display}}}).toJson(QJsonDocument::Compact));
        Screen.close();
        qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QFileInfo(Screen.fileName()).fileName().toUtf8());
    }
    QApplication App(Argc, Argv);
    if (Offscreen) qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir Config;
    App.setProperty("documentViewsConfigDir", Config.path());
    DocumentVideoTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}

#include "tstDocumentVideo.moc"
