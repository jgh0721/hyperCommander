#include "stdafx.h"
#include "uiTests.hpp"

/// 모듈
#include "contract/fakeVideoSession.hpp"
#include "ui/videoPlayerWidget.hpp"
#include "ui/videoChapters.hpp"
#include "ui/videoSurface.hpp"
#include "ui/videoControls.hpp"
#include "ui/videoTimeline.hpp"
#include "ui/pipWindow.hpp"
#include "ui/subtitleDialog.hpp"
#include "ui/videoSettingsPage.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/bundledFonts.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Menu.h>
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogHeader.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBackingStore>
#include <qt_windows.h>
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

using namespace hc::video;
using Mode = VideoPlayerWidget::Mode;
using Menu = VideoPlayerWidget::Menu;
using Theme = fm::style::ThemeManager;
namespace
{
    Theme::Scheme TestScheme()
    {
        return qEnvironmentVariable("HC_VIDEO_UI_THEME") == "dark" ? Theme::Scheme::Dark : Theme::Scheme::Light;
    }
    QImage Scene()
    {
        auto Source = qEnvironmentVariable("HC_VIDEO_UI_SCENE");
        if (!Source.isEmpty())
            return QImage(Source);
        QImage Image(640, 360, QImage::Format_RGB32);
        Image.fill(Qt::darkCyan);
        return Image;
    }
    struct Fixture : QObject
    {
        FakeVideoSession session_;
        QImage scene_ = Scene();
        explicit Fixture(QString AudioTitle = {})
        {
            MediaInfo M;
            M.durationMs_ = 504000;
            M.fps_ = 23.976;
            M.codec_ = "HEVC";
            M.size_ = {3840, 2160};
            M.bitDepth_ = 10;
            M.subtitles_ = {{1, "ko", "SRT", {}, {}, false, true},
                            {2, "ko", "ASS", "한국어 (청각 장애인용)"},
                            {3, "en", "PGS", {}, {}, true},
                            {4, "ja", "SMI", {}, "산의 하루.ja.smi", false, false, false, Source::Sidecar}};
            M.audio_ = {{5, "ko", "E-AC-3", "5.1", AudioTitle, true},
                        {6, "en", "AAC", "스테레오"},
                        {7, "ko", "AAC", "스테레오", "화면 해설 (한국어)"}};
            M.chapters_ = {{0, "새벽"}, {72000, "해돋이"}, {158000, "한낮"}, {310000, "해 질 녘"}, {422000, "밤"}};
            session_.SetMedia(M);
            session_.SetSubtitleEncoding("CP949");
            session_.SetBufferedMs(257000);
            session_.SetScene(scene_);
            session_.SetThumbnail(scene_);
            OpenRequest R;
            R.startMs_ = 161000;
            session_.Open(R);
            QCoreApplication::processEvents();
        }
        void show(VideoPlayerWidget &P, int W = 712, int H = 546)
        {
            P.SetMedia("산의 하루.mkv");
            P.findChild<VideoSurface *>()->installEventFilter(this);
            P.resize(W, H);
            P.show();
            QCoreApplication::processEvents();
        }
        bool eventFilter(QObject *O, QEvent *E) override
        {
            if (E->type() != QEvent::Paint)
                return false;
            auto W = static_cast<QWidget *>(O);
            QPainter P(W);
            P.fillRect(W->rect(), QColor("#0F0F0D"));
            QRect R(QPoint(), scene_.size().scaled(W->size(), Qt::KeepAspectRatio));
            R.moveCenter(W->rect().center());
            P.drawImage(R, scene_);
            return true;
        }
    };
    void Shot(QWidget &W, QString Name, QMenu *M = nullptr)
    {
        auto Out = qEnvironmentVariable("HC_VIDEO_UI_SHOTS");
        const auto Filter = qEnvironmentVariable("HC_VIDEO_UI_CAPTURE_ONLY").split(',', Qt::SkipEmptyParts);
        if (Out.isEmpty() || (!Filter.isEmpty() && !Filter.contains(Name)))
            return;
        QCoreApplication::processEvents();
        QImage Picture(W.size() * W.devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
        Picture.setDevicePixelRatio(W.devicePixelRatioF());
        Picture.fill(Qt::transparent);
        const auto MenuId = Name.contains("Subtitle") || Name.contains("Fullscreen") ? "subtitle"
                            : Name.contains("Speed")                                 ? "speed"
                            : Name.contains("Audio")                                 ? "audio"
                                                                                     : "more";
        auto Trigger = M ? W.findChild<QAbstractButton *>("video." + QString(MenuId)) : nullptr;
        if (Trigger)
            Trigger->setChecked(true);
        QPainter P(&Picture);
        W.render(&P);
        for (auto Id : {"video.overlay", "video.thumbnail"})
        {
            for (auto Layer : W.findChildren<QWidget *>(Id))
                if (Layer->isVisible() && (!M || Name.contains("Fullscreen")))
                    P.drawPixmap(Layer->mapToGlobal(QPoint()) - W.mapToGlobal(QPoint()), Layer->grab());
        }
        if (M)
        {
            M->ensurePolished();
            M->resize(M->sizeHint());
            QVERIFY(Trigger);
            const auto At = VideoMenuOrigin(M, Trigger, QString(MenuId) == "more") - W.mapToGlobal(QPoint()) -
                            QPoint(M->contentsMargins().left(), M->contentsMargins().top());
            M->render(&P, At);
            Trigger->setChecked(false);
        }
        P.end();
        QVERIFY(QDir().mkpath(Out));
        QVERIFY(Picture.save(QDir(Out).filePath(Name + ".png")));
    }
    // CSS coordinates are logical pixels. The native child layers have their own window origins.
    void CheckRect(QWidget *Child, QWidget *Host, QRect Expected)
    {
        QVERIFY(Child);
        QRect Actual(Child->mapTo(Host, QPoint()), Child->size());
        if (qAbs(Actual.x() - Expected.x()) > 1 || qAbs(Actual.y() - Expected.y()) > 1 ||
            qAbs(Actual.width() - Expected.width()) > 1 || qAbs(Actual.height() - Expected.height()) > 1)
        {
            qWarning() << Child->objectName() << Actual << "expected" << Expected;
            QCOMPARE(Actual, Expected);
        }
    }
    QColor Sample(QWidget *Widget, int X, int Y)
    {
        auto Image = Widget->grab().toImage();
        return Image.pixelColor(qFloor((X + .5) * Image.devicePixelRatio()),
                                qFloor((Y + .5) * Image.devicePixelRatio()));
    }
    void CheckInk(QWidget *W, QRect Region, QColor Expected)
    {
        const auto Image = W->grab(Region).toImage();
        // Compare the most opaque text pixel, allowing for font antialiasing.
        const bool Dark = fm::style::themeColorsFor(W).isDark();
        int Contrast = -1;
        int Distance = 255;
        for (int Y = 0; Y < Image.height(); ++Y)
            for (int X = 0; X < Image.width(); ++X)
            {
                const auto C = Image.pixelColor(X, Y);
                if (C.alpha() < 200)
                    continue;
                const int Value = Dark ? qGray(C.rgb()) : 255 - qGray(C.rgb());
                if (Value > Contrast)
                {
                    Contrast = Value;
                    Distance = std::max({qAbs(C.red() - Expected.red()), qAbs(C.green() - Expected.green()),
                                         qAbs(C.blue() - Expected.blue())});
                }
            }
        QVERIFY2(Distance <= 15, qPrintable(W->objectName() + " RGB delta " + QString::number(Distance)));
    }
    void CheckClocks(QWidget &Player)
    {
        for (auto Name : {"video.current", "video.duration"})
        {
            auto L = Player.findChild<QLabel *>(Name);
            QVERIFY(L);
            CheckInk(L, L->rect(), fm::style::themeColorsFor(L)[fm::style::Token::Fg2]);
        }
    }
    void CheckGlyph(QAbstractButton *B, QSize Expected)
    {
        QVERIFY(B);
        QCOMPARE(B->iconSize(), QSize(16, 16));
        const auto Icon = B->icon().pixmap({16, 16}, 1.).toImage();
        QRect Bounds;
        for (int X = 0; X < Icon.width(); ++X)
            for (int Y = 0; Y < Icon.height(); ++Y)
                if (Icon.pixelColor(X, Y).alpha() > 24)
                    Bounds |= QRect(X, Y, 1, 1);
        QCOMPARE(Bounds.size(), Expected);
    }
    void CheckSync(QMenu *M, int Width)
    {
        auto Minus = M->findChild<QPushButton *>("video.minus");
        auto Plus = M->findChild<QPushButton *>("video.plus");
        QVERIFY(Minus && Plus);
        QCOMPARE(Minus->size(), QSize(Width, 24));
        QCOMPARE(Plus->size(), QSize(Width, 24));
        CheckGlyph(Minus, {8, 2});
        CheckGlyph(Plus, {8, 8});
    }
    void CheckShadow(QWidget *W, QRect Panel)
    {
        const bool Dark = fm::style::themeColorsFor(W).isDark();
        const auto X = Panel.center().x();
        const auto Upper = Sample(W, X, Panel.top() - 2).alpha(), Lower = Sample(W, X, Panel.bottom() + 2).alpha();
        // CSS sigma 6, sample two pixels beyond both edges. The shadow center moves down 4px.
        QVERIFY2(qAbs(Upper - (Dark ? 25 : 7)) < 7, qPrintable(QString::number(Upper)));
        QVERIFY2(qAbs(Lower - (Dark ? 93 : 27)) < 8, qPrintable(QString::number(Lower)));
        QVERIFY(Lower > Upper);
    }
    class Probe final : public IVideoSession
    {
      public:
        QList<Command> commands_;
        void Submit(const Command &C) override { commands_ << C; }
        using IVideoSession::publishInfo;
        using IVideoSession::publishSnapshot;
        void Opening()
        {
            MediaInfo M;
            M.durationMs_ = 504000;
            publishInfo(M);
            PlaybackSnapshot S;
            S.state_ = State::Opening;
            publishSnapshot(S);
        }
    };
} // namespace
void VideoUiTests::initTestCase()
{
    // Native input and cursor positioning are reserved for the isolated VM.
    if (qgetenv("HC_VIDEO_UI_REAL_WINDOW") != "1" || QGuiApplication::platformName() != "windows")
        QCOMPARE(QGuiApplication::platformName(), "offscreen");
    Theme::instance().setDesign(hc::theme::ProductDesign);
    Theme::instance().install(*qApp);
    // The product proxy routes standard controls to PaperFluent and suppresses the dotted frame.
    class ProductStyle final : public QProxyStyle
    {
      public:
        using QProxyStyle::QProxyStyle;
        void drawPrimitive(PrimitiveElement E, const QStyleOption *O, QPainter *P, const QWidget *W) const override
        {
            if (E != PE_FrameFocusRect)
                QProxyStyle::drawPrimitive(E, O, P, W);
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
    Theme::instance().setScheme(TestScheme());
}
void VideoUiTests::player_data()
{
    QTest::addColumn<int>("width");
    QTest::addColumn<bool>("dark");
    for (int W : {400, 712, 1440})
        for (bool Dark : {false, true})
            QTest::addRow("%d-%d", W, int(Dark)) << W << Dark;
}
void VideoUiTests::player()
{
    QFETCH(int, width);
    QFETCH(bool, dark);
    Theme::instance().setScheme(dark ? Theme::Scheme::Dark : Theme::Scheme::Light);
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S, width == 1440 ? Mode::Viewer : Mode::Panel);
    F.show(P, width, width == 400 ? 612 : width == 712 ? 546 : 810);
    QCOMPARE(P.Narrow(), width == 400);
    auto Bar = P.findChild<QWidget *>("video.bar");
    QVERIFY(Bar);
    QCOMPARE(Bar->height(), 73);
    CheckClocks(P);
    auto Sub = P.findChild<QAbstractButton *>("video.subtitle");
    QVERIFY(Sub);
    QCOMPARE(QFontInfo(Sub->font()).pixelSize(), 15);
    if (width == 712)
    {
        CheckRect(Bar, &P, {0, 473, 712, 73});
        CheckRect(P.findChild<VideoTimeline *>(), Bar, {32, 5, 648, 24});
        CheckRect(P.findChild<QWidget *>("video.previous"), Bar, {8, 33, 32, 32});
        CheckRect(P.findChild<QWidget *>("video.forward10"), Bar, {165, 33, 32, 32});
        CheckRect(Sub, Bar, {229, 33, 85, 32});
        CheckRect(P.findChild<QWidget *>("video.audio"), Bar, {318, 33, 110, 32});
        CheckRect(P.findChild<QWidget *>("video.more"), Bar, {672, 33, 32, 32});
        using fm::style::Token;
        const auto &T = fm::style::themeColorsFor(Sub);
        Sub->setAttribute(Qt::WA_UnderMouse, true);
        QCOMPARE(Sample(Sub, 5, 5), VideoHover(Sub));
        Sub->setDown(true);
        QCOMPARE(Sample(Sub, 5, 5), T[Token::AccentSoft]);
        Sub->setDown(false);
        Sub->setChecked(true);
        QCOMPARE(Sample(Sub, 5, 5), T[Token::AccentSoft]);
        Sub->setChecked(false);
        Sub->setEnabled(false);
        QVERIFY(Sample(Sub, 5, 5) != VideoHover(Sub));
        Sub->setAttribute(Qt::WA_UnderMouse, false);
        Sub->setEnabled(true);
        Sub->setFocus(Qt::TabFocusReason);
        QVERIFY(Sub->hasFocus());
        QCOMPARE(Sample(Sub, 10, 0), T[Token::Focus]);
        P.setFocus();
        QCOMPARE(Sample(P.findChild<VideoTimeline *>(), 100, 12), T[Token::Accent]);
    }
    if (width == 400)
        CheckRect(Sub, Bar, {180, 33, 32, 32});
    for (auto Id : {"speed", "volume", "back10", "forward10"})
        QCOMPARE(P.findChild<QWidget *>(QString("video.") + Id)->isVisible(), width != 400);
    for (auto Id : {"playPause", "mute", "more", "pip", "audio", "subtitle", "fullscreen", "next", "previous"})
        QVERIFY(P.findChild<QWidget *>(QString("video.") + Id)->isVisible());
    auto Buttons = Bar->findChildren<QAbstractButton *>();
    for (auto A : Buttons)
    {
        QVERIFY(!A->accessibleName().isEmpty());
        if (!A->isVisible())
            continue;
        QVERIFY2(Bar->rect().contains(A->geometry()), qPrintable(A->objectName()));
        for (auto B : Buttons)
            if (A != B && B->isVisible())
                QVERIFY(!A->geometry().intersects(B->geometry()));
    }
    auto Volume = P.findChild<QSlider *>("video.volume");
    QCOMPARE(Volume->maximum(), 200);
    QCOMPARE(Volume->width(), 72);
    QCOMPARE(Volume->value(), 70);
    if (width > 400)
    {
        QTest::mouseClick(Volume, Qt::LeftButton, {}, QPoint(36, 12));
        QTRY_COMPARE(S.Snapshot().volume_, 100);
        QTest::mouseClick(Volume, Qt::LeftButton, {}, QPoint(66, 12));
        QTRY_COMPARE(S.Snapshot().volume_, 200);
    }
    S.SetVolume(195);
    QTRY_COMPARE(Volume->value(), 195);
    QTest::keyClick(&P, Qt::Key_Up);
    QTRY_COMPARE(S.Snapshot().volume_, 200);
    QTest::keyClick(&P, Qt::Key_Down);
    QTRY_COMPARE(S.Snapshot().volume_, 195);
    S.SetVolume(70);
    QCoreApplication::processEvents();
    P.ShowOsd({});
    if (width == 400)
        S.Play();
    if (width == 1440)
        P.ShowOsd("2:41부터 이어 봅니다 · 처음부터 Home");
    if (width == 1440)
        P.resize(1152, 700);
    if (width == 400)
        P.resize(398, 578);
    Shot(P, QString(width == 400 ? "QuickNarrow" : width == 712 ? "VideoPlayer" : "Viewer") + (dark ? "Dark" : ""));
    P.resize(width == 400 ? 712 : 400, 546);
    QCOMPARE(P.Narrow(), width != 400);
    P.resize(width, 546);
    auto M = S.Info();
    M.audio_[0].title_ = QString(220, 'W');
    M.subtitles_[0].title_ = QString(250, 'X');
    S.SetMedia(M);
    S.Open({});
    QCoreApplication::processEvents();
    for (auto A : Buttons)
        if (A->isVisible())
            QVERIFY(Bar->rect().contains(A->geometry()));
    QCOMPARE(P.findChild<QWidget *>("video.subtitle")->isVisible(), true);
    Theme::instance().setScheme(TestScheme());
}
void VideoUiTests::keys_data()
{
    QTest::addColumn<QString>("id");
    QTest::addColumn<QKeySequence>("sequence");
    for (auto C : VideoCommands())
        QTest::newRow(qPrintable(C.id_)) << C.id_ << C.key_;
}
void VideoUiTests::keys()
{
    QFETCH(QString, id);
    QFETCH(QKeySequence, sequence);
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S);
    F.show(P);
    QSignalSpy Step(&P, &VideoPlayerWidget::FileStepRequested), Pip(&P, &VideoPlayerWidget::PipRequested),
        Forward(&P, &VideoPlayerWidget::KeyForwarded);
    if (id.endsWith("escape"))
        P.ToggleFullscreen();
    auto Target = id.endsWith("escape") ? P.findChild<VideoPlayerWidget *>() : &P;
    QVERIFY(Target);
    if (id.endsWith("start"))
        QTest::keyClick(Target, Qt::Key_Home);
    else
        QTest::keySequence(Target, sequence);
    QCoreApplication::processEvents();
    auto A = S.Snapshot();
    auto Name = id.mid(9);
    if (Name == "playPause")
        QCOMPARE(A.state_, State::Playing);
    else if (Name == "pip")
        QCOMPARE(Pip.count(), 1);
    else if (Name == "escape")
        QVERIFY(!P.Fullscreen());
    else if (Name.startsWith("fullscreen"))
        QVERIFY(P.Fullscreen());
    else if (Name == "start")
        QCOMPARE(A.positionMs_, 0);
    else if (Name == "previous" || Name == "next")
    {
        QCOMPARE(Step.count(), 1);
        QCOMPARE(Step.first().first().toInt(), Name == "next" ? 1 : -1);
    }
    else if (Name == "volumeUp" || Name == "volumeDown")
        QCOMPARE(A.volume_, Name == "volumeUp" ? 75 : 65);
    else if (Name == "mute")
        QVERIFY(A.muted_);
    else if (Name == "previousFrame" || Name == "nextFrame")
        QCOMPARE(A.positionMs_, 161000 + (Name == "nextFrame" ? 42 : -42));
    else if (Name.endsWith("Chapter"))
        QCOMPARE(A.positionMs_, Name == "nextChapter" ? 310000 : 72000);
    else if (Name.startsWith("seek"))
        QCOMPARE(A.positionMs_, 161000 + (Name.startsWith("seekBack") ? -1 : 1) * (Name.endsWith("30") ? 30000 : 5000));
    else if (Name == "audio")
        QCOMPARE(A.audio_, 6);
    else if (Name == "subtitle")
        QCOMPARE(A.subtitle_, 2);
    else if (Name.startsWith("subtitle"))
        QCOMPARE(A.subtitleDelayMs_, Name == "subtitleEarlier" ? -500 : 500);
    else if (Name == "slower" || Name == "normal" || Name == "faster")
        QCOMPARE(A.rate_, Name == "normal" ? 1. : Name == "faster" ? 1.25 : .75);
    else if (Name == "loop")
    {
        QCOMPARE(A.loopA_, 161000);
        S.SeekTo(200000);
        QCoreApplication::processEvents();
        QTest::keyClick(&P, Qt::Key_B);
        QTRY_COMPARE(S.Snapshot().loopB_, 200000);
        QTest::keyClick(&P, Qt::Key_B);
        QTRY_COMPARE(S.Snapshot().loopA_, -1);
    }
    else if (Name == "info")
        QVERIFY(P.findChild<QDialog *>());
    else if (Name == "copy")
        QVERIFY(!QApplication::clipboard()->image().isNull());
    else if (Name == "save")
        QVERIFY(P.findChild<QFileDialog *>());
    else
        QFAIL("Unverified binding");
    if (P.Fullscreen())
        P.ToggleFullscreen();
    if (Name == "playPause")
    {
        QTest::keyClick(&P, Qt::Key_Tab);
        QTest::keyClick(&P, Qt::Key_F12, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(Forward.count(), 2);
        P.SetKeys({{id, QKeySequence(Qt::Key_F8)}});
        QTest::keyClick(&P, Qt::Key_Space);
        QCoreApplication::processEvents();
        QCOMPARE(S.Snapshot().state_, State::Playing);
        QTest::keyClick(&P, Qt::Key_F8);
        QTRY_COMPARE(S.Snapshot().state_, State::Paused);
    }
}
void VideoUiTests::menus()
{
    Fixture F;
    VideoPlayerWidget P(&F.session_);
    F.show(P, 710, 578);
    int I = 0;
    for (auto Kind : {Menu::Subtitle, Menu::Audio, Menu::Speed, Menu::More})
    {
        QScopedPointer<QMenu> M(P.CreateMenu(Kind, &P));
        QStringList Names;
        for (auto A : M->actions())
            Names << A->text();
        auto Text = Names.join(" ");
        const QList<QStringList> Expected = {{"끔", "한국어", "같은 폴더", "보조 자막", "자막 설정", "자막 파일 열기"},
                                             {"한국어", "E-AC-3", "AAC", "출력 장치"},
                                             {"0.5×", "0.75×", "1.25×", "1.5×", "2.0×", "음높이 유지"},
                                             {"현재 장면 저장", "현재 장면 복사", "구간 반복", "화면 비율", "회전",
                                              "끝나면", "재생 정보", "미디어 변환", "뷰어에서 크게 보기"}};
        for (auto Word : Expected.at(I))
            QVERIFY2(Text.contains(Word), qPrintable(Text));
        M->ensurePolished();
        M->resize(M->sizeHint());
        const auto Panel = static_cast<fm::ui::Menu *>(M.data())->panelRect();
        QCOMPARE(Panel.size(), QSize(I == 2 ? 240 : 320, QList<int>{372, 211, 243, 316}.at(I)));
        QCOMPARE(QFontInfo(M->font()).pixelSize(), 15);
        CheckShadow(M.data(), Panel);
        if (I < 2)
            CheckSync(M.data(), 24);
        auto Button = P.findChild<QWidget *>("video." + QStringList{"subtitle", "audio", "speed", "more"}.at(I));
        auto At = VideoMenuOrigin(M.data(), Button, I == 3) - P.mapToGlobal(QPoint()) + QPoint(1, 33);
        QVERIFY(qAbs(At.x() - QList<int>{228, 317, 431, 383}.at(I)) <= 1);
        QVERIFY(qAbs(At.y() + Panel.height() - 563) <= 1);
        F.session_.SetBufferedMs(QList<int>{257000, 336000, 336000, 426000}.at(I));
        F.session_.SeekTo(QList<int>{161000, 240000, 240000, 330000}.at(I));
        Shot(P, QStringList{"QuickSubtitle", "QuickAudio", "QuickSpeed", "QuickMore"}[I++], M.data());
    }
}
void VideoUiTests::audioContract()
{
    Probe Session;
    const QString Id(MaxAudioDeviceId, 'x');
    Session.SetAudioDevice(Id);
    Session.SetAudioDevice(Id + "x");
    QCOMPARE(Session.commands_.size(), 1);
    Command Result;
    auto Json = ToJson(Session.commands_.first());
    QVERIFY(FromJson(Json, Result));
    QCOMPARE(Result.action_, Action::SetAudioDevice);
    QCOMPARE(Result.text_, Id);
    Json["text"] = Id + "x";
    QVERIFY(!FromJson(Json, Result));
    Result.text_.append('x');
    QVERIFY(ToJson(Result).isEmpty());
    PlaybackSnapshot S, Read;
    S.audioDevice_ = Id;
    S.subtitleEncoding_ = "CP949";
    Json = ToJson(S);
    QVERIFY(FromJson(Json, Read));
    QCOMPARE(Read.audioDevice_, Id);
    QCOMPARE(Read.subtitleEncoding_, S.subtitleEncoding_);
    Json["audioDevice"] = Id + "x";
    QVERIFY(!FromJson(Json, Read));
    S.audioDevice_.append('x');
    QVERIFY(ToJson(S).isEmpty());
    Fixture F;
    F.session_.SelectSubtitle(3);
    QTRY_VERIFY(F.session_.Snapshot().subtitleEncoding_.isEmpty());
    F.session_.SelectSubtitle(1);
    QTRY_COMPARE(F.session_.Snapshot().subtitleEncoding_, "CP949");
}
void VideoUiTests::audioDevice()
{
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    auto Previous = qApp->property("documentViewsConfigDir");
    qApp->setProperty("documentViewsConfigDir", Dir.path());
    auto Restore = qScopeGuard([Previous] { qApp->setProperty("documentViewsConfigDir", Previous); });
    QFile Profile(Dir.filePath("HyperCommander.json"));
    QVERIFY(Profile.open(QIODevice::WriteOnly));
    Profile.write(R"({"schemaVersion":1,"workspace":{"keep":4},"general":{"videoPlayer":{"volume":85}}})");
    Profile.close();
    Fixture F;
    VideoPlayerWidget P(&F.session_);
    P.SetSettings({{"audioDevice", "offline"}});
    QTRY_COMPARE(F.session_.Snapshot().audioDevice_, "offline");
    QScopedPointer<QMenu> Audio(P.CreateMenu(Menu::Audio, &P));
    auto Output = Audio->findChild<QMenu *>("video.output");
    QVERIFY(Output);
    auto Items = Output->actions();
    QVERIFY(!Items.isEmpty());
    qInfo() << "Active render endpoints:" << Items.size() - 1;
    QCOMPARE(Items.first()->text(), "시스템 기본");
    QVERIFY(Items.first()->data().toString().isEmpty());
    QSignalSpy Selected(&P, &VideoPlayerWidget::AudioDeviceChanged);
    for (auto Item : Items)
    {
        QVERIFY(!Item->text().isEmpty());
        if (Item != Items.first())
            QVERIFY(!Item->data().toString().isEmpty());
    }
    // Keep machine-specific display names out of the comparison images.
    for (int I = 1; I < Items.size(); ++I)
        Items[I]->setText(QString("스피커 %1").arg(I));
    Output->ensurePolished();
    Output->resize(Output->sizeHint());
    Shot(*Output, "QuickAudioOutput");
    for (auto Item : {Items.last(), Items.first()})
    {
        Item->trigger();
        const auto Id = Item->data().toString();
        QTRY_COMPARE(F.session_.Snapshot().audioDevice_, Id);
        QVERIFY(Profile.open(QIODevice::ReadOnly));
        auto Root = QJsonDocument::fromJson(Profile.readAll()).object();
        Profile.close();
        QCOMPARE(Root["workspace"].toObject()["keep"].toInt(), 4);
        auto Player = Root["general"].toObject()["videoPlayer"].toObject();
        QCOMPARE(Player["volume"].toInt(), 85);
        QVERIFY(Player["audioDevice"].isString());
        QCOMPARE(Player["audioDevice"].toString(), Id);
        FakeVideoSession New;
        VideoPlayerWidget Next(&New);
        Next.SetSettings(Player);
        New.Open({});
        QTRY_COMPARE(New.Snapshot().state_, State::Ready);
        QCOMPARE(New.Snapshot().audioDevice_, Id);
    }
    QCOMPARE(Selected.size(), 2);
}
void VideoUiTests::bufferColors()
{
    Theme::instance().setScheme(TestScheme());
    Fixture F;
    VideoPlayerWidget P(&F.session_);
    F.show(P);
    auto Timeline = P.findChild<VideoTimeline *>();
    QCOMPARE(F.session_.Snapshot().bufferedMs_, 257000);
    auto Image = Timeline->grab().toImage();
    auto Pixel = [&](double X) { return Image.pixelColor(qRound(Image.width() * X), Image.height() / 2); };
    QVERIFY(Pixel(.45).lightness() != Pixel(.72).lightness());
    QCOMPARE(Pixel(.72), fm::style::themeColorsFor(Timeline)[fm::style::Token::Line]);
    QVERIFY(Pixel(.2) != Pixel(.45));
}
void VideoUiTests::actions()
{
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S);
    F.show(P);
    QScopedPointer<QMenu> More(P.CreateMenu(Menu::More, &P));
    auto Choose = [&](QString Name, int Index) {
        for (auto A : More->actions())
            if (A->text().startsWith(Name) && A->menu())
            {
                A->menu()->actions().at(Index)->trigger();
                return;
            }
        QFAIL("Missing submenu");
    };
    Choose("화면 비율", 2);
    Choose("회전", 1);
    Choose("끝나면", 1);
    QTRY_COMPARE(S.Snapshot().aspect_, Aspect::Ratio4x3);
    QCOMPARE(S.Snapshot().rotation_, 90);
    QCOMPARE(S.Snapshot().endAction_, EndAction::Repeat);
    S.SetLoop(10000, 32000);
    QTRY_COMPARE(S.Snapshot().loopB_, 32000);
    More.reset(P.CreateMenu(Menu::More, &P));
    QStringList Current;
    for (auto A : More->actions())
    {
        Current << A->text();
        if (A->menu() || A->text().startsWith("A–B") || A->text().startsWith("현재 장면 저장"))
            QVERIFY(!A->icon().isNull());
    }
    QVERIFY(Current.contains("화면 비율\t4:3"));
    QVERIFY(Current.contains("회전\t90°"));
    QVERIFY(Current.contains("끝나면\t반복"));
    QVERIFY(Current.join(" ").contains(VideoTime(10000) + "–" + VideoTime(32000)));
    Shot(P, "QuickMoreLoop", More.data());
    QScopedPointer<QMenu> Audio(P.CreateMenu(Menu::Audio, &P));
    for (auto B : Audio->findChildren<QPushButton *>())
        if (B->accessibleName() == "소리 0.1초 느리게")
            B->click();
    QTRY_COMPARE(S.Snapshot().audioDelayMs_, 100);
    P.SetSettings({{"stepSeconds", 10}});
    QTest::keyClick(&P, Qt::Key_Right);
    QTRY_COMPARE(S.Snapshot().positionMs_, 171000);
    P.SetKeys({{"hc.video.playPause", {}}});
    QTest::keyClick(&P, Qt::Key_Space);
    QCoreApplication::processEvents();
    QCOMPARE(S.Snapshot().state_, State::Ready);
}
void VideoUiTests::translation_data()
{
    QTest::addColumn<QString>("Language");
    QTest::addColumn<QString>("AudioTitle");
    QTest::newRow("English") << QString("Korean") << QString();
    QTest::newRow("EnglishLong") << QString("Korean original soundtrack with extended commentary for accessibility")
                                 << QString();
    QTest::newRow("JapaneseLong") << QString("日本語")
                                  << QString("日本語オリジナル音声（監督と出演者による特別解説付き）");
    QTest::newRow("GermanLong") << QString("Deutsche Untertitel für Hörgeschädigte mit Sprecherkennzeichnung")
                                << QString("DE");
}
void VideoUiTests::translation()
{
    QFETCH(QString, Language);
    QFETCH(QString, AudioTitle);
    class Translation final : public QTranslator
    {
      public:
        QString language_;
        bool isEmpty() const override { return false; }
        QString translate(const char *, const char *Text, const char *, int) const override
        {
            if (QString::fromUtf8(Text) == "한국어")
                return language_;
            if (QString::fromUtf8(Text) == "자막")
                return "Subtitle language and synchronization";
            return {};
        }
    } Translator;
    Translator.language_ = Language;
    qApp->installTranslator(&Translator);
    Fixture F(AudioTitle);
    VideoPlayerWidget P(&F.session_);
    const QString Tag = QTest::currentDataTag();
    for (int Width : {400, 651, 652, 706, 712, 1440})
    {
        F.show(P, Width, 546);
        auto A = P.findChild<QAbstractButton *>("video.audio");
        auto B = P.findChild<QAbstractButton *>("video.subtitle");
        QCOMPARE(B->accessibleName(), "Subtitle language and synchronization");
        QVERIFY(A->isVisible() && B->isVisible());
        QVERIFY(!A->geometry().intersects(B->geometry()));
        if (Width < 652)
        {
            QVERIFY(A->text().isEmpty() && B->text().isEmpty());
            QCOMPARE(A->width(), 32);
            QCOMPARE(B->width(), 32);
            continue;
        }
        QCOMPARE(A->text(), (AudioTitle.isEmpty() ? Language : AudioTitle) + " 5.1");
        QCOMPARE(B->text(), Language);
        if (Tag == "English" && (Width == 706 || Width == 712))
        {
            Shot(P, QString("English%1").arg(Width));
            QCOMPARE(A->fontMetrics().elidedText(A->text(), Qt::ElideRight, A->width() - 38), A->text());
        }
        if (Width == 712 && Tag == "EnglishLong")
        {
            QVERIFY(A->fontMetrics().horizontalAdvance(A->text()) > A->width());
            Shot(P, "EnglishLong");
        }
        const auto Forward = P.findChild<QWidget *>("video.forward10");
        const auto Speed = P.findChild<QWidget *>("video.speed");
        const int Available = Speed->x() - Forward->geometry().right() - 1 - 3 * 4;
        const int Audio = qCeil(QFontMetricsF(A->font()).horizontalAdvance(A->text())) + 41;
        const int Subtitle = qCeil(QFontMetricsF(B->font()).horizontalAdvance(B->text())) + 40;
        QCOMPARE(A->width() + B->width(), qMin(Available, Audio + Subtitle));
        if (Audio + Subtitle <= Available || Audio <= Available / 2)
            QCOMPARE(A->width(), Audio);
        if (Audio + Subtitle <= Available || Subtitle <= Available / 2)
            QCOMPARE(B->width(), Subtitle);
        if (Audio > Available / 2 && Subtitle > Available / 2)
            QVERIFY(qAbs(A->width() - B->width()) <= 1);
    }
}
void VideoUiTests::viewport()
{
    Probe S;
    VideoPlayerWidget P(&S);
    P.resize(712, 546);
    P.show();
    QCoreApplication::processEvents();
    auto Surface = P.findChild<VideoSurface *>();
    QVERIFY(!S.commands_.isEmpty());
    QCOMPARE(S.commands_.last().action_, Action::SetViewport);
    QCOMPARE(S.commands_.last().size_, Surface->size() * P.devicePixelRatioF());
    QCOMPARE(S.commands_.last().dpr_, P.devicePixelRatioF());
    QVERIFY(!P.findChild<QWidget *>("video.bar")->testAttribute(Qt::WA_NativeWindow));
    P.hide();
    QCOMPARE(S.commands_.last().size_, QSize(0, 0));
    QVERIFY(std::none_of(S.commands_.cbegin(), S.commands_.cend(),
                         [](const Command &C) { return C.action_ == Action::SetOverlayControls; }));
    for (auto View : {Mode::Full, Mode::Pip})
    {
        Probe Session;
        VideoPlayerWidget Target(&Session, View);
        Target.resize(480, 270);
        Target.show();
        QCoreApplication::processEvents();
        auto Canvas = Target.findChild<VideoSurface *>();
        QTest::mouseMove(Canvas, {55, 40});
        auto Count = [&](Action A) {
            return std::count_if(Session.commands_.cbegin(), Session.commands_.cend(),
                                 [A](const Command &C) { return C.action_ == A; });
        };
        QTRY_COMPARE_WITH_TIMEOUT(Count(Action::SetOverlayControls), 1, 500);
        QVERIFY(std::any_of(Session.commands_.cbegin(), Session.commands_.cend(),
                            [](const Command &C) { return C.action_ == Action::SetOverlayControls && C.enabled_; }));
        const auto Sizes = Count(Action::SetViewport);
        QTest::mouseMove(Canvas, {60, 40});
        QCOMPARE(Count(Action::SetOverlayControls), 1);
        QCursor::setPos(700, 500);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Action::SetOverlayControls), 2, 4200);
        QCOMPARE(Count(Action::SetViewport), Sizes);
        QVERIFY(!Session.commands_.last().enabled_);
    }
}
void VideoUiTests::timeline()
{
    Fixture F;
    VideoPlayerWidget P(&F.session_);
    F.show(P, 710, 578);
    auto Slider = P.findChild<VideoTimeline *>();
    QVERIFY(Slider);
    auto &S = F.session_;
    QSignalSpy Thumb(&S, &IVideoSession::ThumbnailReady);
    P.SetMedia("test", true);
    QTest::mouseMove(Slider, {100, 12});
    QTest::qWait(90);
    QCOMPARE(Thumb.count(), 0);
    QTest::mousePress(Slider, Qt::LeftButton, {}, QPoint(100, 12));
    QTRY_VERIFY(Thumb.count() > 0);
    QTest::mouseMove(Slider, {200, 12});
    QTest::mouseRelease(Slider, Qt::LeftButton, {}, QPoint(Slider->width() / 2, 12));
    QTRY_VERIFY(qAbs(S.Snapshot().positionMs_ - 252000) < 1000);
    S.SetLoop(186000, 252000);
    S.SetBufferedMs(186000);
    S.SeekTo(90000);
    S.Play();
    P.SetMedia("test"); // The 800×800 offscreen desktop is only 400 logical pixels at DPR 2.
    // Deliver a local hover even when the test panel extends beyond that desktop.
    QPoint Hover(6 + qCeil((Slider->width() - 12) * 396. / 504), 12);
    QMouseEvent Move(QEvent::MouseMove, Hover, Slider->mapToGlobal(Hover), Qt::NoButton, {}, Qt::NoModifier);
    QApplication::sendEvent(Slider, &Move);
    QTRY_VERIFY_WITH_TIMEOUT(Thumb.count() > 1, 1000);
    QVERIFY(qAbs(Thumb.last().at(1).toLongLong() - 396000) < 1000);
    auto Bubble = P.findChild<QWidget *>("video.thumbnail");
    QVERIFY(Bubble);
    QCOMPARE(Bubble->size(), QSize(200, 148));
    CheckShadow(Bubble, {12, 8, 176, 124});
    Shot(P, "QuickSeek");
    QMimeData Data;
    Data.setUrls({QUrl::fromLocalFile("C:/test.srt")});
    QDragEnterEvent Enter(QPoint(50, 50), Qt::CopyAction, &Data, Qt::LeftButton, {});
    QApplication::sendEvent(&P, &Enter);
    QVERIFY(Enter.isAccepted());
    QDropEvent Drop(QPointF(50, 50), Qt::CopyAction, &Data, Qt::LeftButton, {});
    QApplication::sendEvent(&P, &Drop);
    QTRY_COMPARE(S.Info().subtitles_.last().source_, Source::Manual);
}
void VideoUiTests::awayBackground()
{
    auto &Manager = Theme::instance();
    const auto Original = Manager.scheme();
    const auto Restore = qScopeGuard([&] { Manager.setScheme(Original); });
    Fixture F;
    QWidget Host;
    Host.setAutoFillBackground(true);
    auto Palette = Host.palette();
    Palette.setColor(QPalette::Window, Qt::magenta);
    Host.setPalette(Palette);
    Host.resize(712, 546);
    VideoPlayerWidget P(&F.session_, Mode::Panel, &Host);
    Host.show();
    F.show(P);
    P.SetAway(true);
    for (auto Scheme : {Theme::Scheme::Light, Theme::Scheme::Dark, Theme::Scheme::Light}) {
        Manager.setScheme(Scheme);
        QCoreApplication::processEvents();
        QCOMPARE(Host.palette().color(QPalette::Window), QColor(Qt::magenta));
        QCOMPARE(Sample(&Host, 24, 24), fm::style::themeColorsFor(&P)[fm::style::Token::Win]);
    }
}

void VideoUiTests::clockInk_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("time");
    for (const auto View : {Mode::Panel, Mode::Full, Mode::Pip})
        for (const auto *Text : {"0:50", "8:08", "10:00", "1:00:00"})
            QTest::addRow("%s-%s", View == Mode::Panel ? "panel" : View == Mode::Full ? "full" : "pip", Text)
                << int(View) << QString::fromLatin1(Text);
}

void VideoUiTests::clockInk()
{
    QFETCH(int, mode);
    QFETCH(QString, time);
    const auto View = Mode(mode);
    const bool Full = View == Mode::Full, Pip = View == Mode::Pip;
    Fixture F;
    VideoPlayerWidget P(&F.session_, View);
    F.show(P, 712, 546);
    auto *Current = P.findChild<QLabel *>("video.current");
    auto *Duration = P.findChild<QLabel *>("video.duration");
    auto *Timeline = P.findChild<VideoTimeline *>();
    QVERIFY(Current && Duration && Timeline);
    Current->setText(time);
    Duration->setText(time);
    P.resize(716, 546);
    const int Slot = time.size() <= 4 ? (Full ? 26 : 22)
        : qMax(Full ? 26 : 22, Current->fontMetrics().horizontalAdvance(time) - 1);
    const int Margin = Pip ? 16 : Full ? 24 : 8;
    const int Inset = Slot + (Full ? 34 : Pip ? 18 : 10);
    QCOMPARE(Timeline->x(), Inset);
    QCOMPARE(Timeline->width(), P.width() - (Pip ? Slot + 68 : 2 * Inset));
    for (auto *Label : {Current, Duration}) {
        if (Pip && Label == Duration) {
            QVERIFY(Label->isHidden());
            continue;
        }
        QCOMPARE(Label->text(), time);
        const int Center = Margin * 2 + Slot;
        QCOMPARE(2 * Label->x() + Label->width(), Label == Current ? Center : 2 * P.width() - Center);

        // Render the actual widget with its system clip and compare every
        // pixel against the same glyphs centered on a wider, unclipped canvas.
        constexpr int Border = 16;
        const auto Scale = Label->devicePixelRatioF();
        QImage Actual((Label->size() + QSize(2 * Border, 2 * Border)) * Scale, QImage::Format_ARGB32_Premultiplied);
        Actual.setDevicePixelRatio(Scale);
        Actual.fill(Qt::transparent);
        auto Expected = Actual;
        QPainter Paint(&Actual);
        Label->render(&Paint, QPoint(Border, Border), {}, QWidget::RenderFlags{});
        Paint.end();
        Paint.begin(&Expected);
        Paint.setFont(Label->font());
        Paint.setPen(View == Mode::Panel ? fm::style::themeColorsFor(Label)[fm::style::Token::Fg2] : QColor(Qt::white));
        Paint.drawText(QRect(0, Border, Label->width() + 2 * Border, Label->height()), Qt::AlignCenter, time);
        Paint.end();
        QVERIFY2(Actual == Expected, qPrintable(Label->objectName()));
        QVERIFY(Label->testAttribute(Qt::WA_TransparentForMouseEvents));
    }
}

void VideoUiTests::seekDivider()
{
    Fixture F;
    VideoPlayerWidget P(&F.session_, Mode::Panel);
    F.show(P, 712, 546);
    auto *Bar = P.findChild<QWidget *>("video.bar");
    auto *Back = P.findChild<QAbstractButton *>("video.back10");
    auto *Next = P.findChild<QAbstractButton *>("video.next");
    auto *Clock = P.findChild<QLabel *>("video.current");
    QVERIFY(Bar && Back && Next && Clock && Back->isVisible());
    const auto Check = [&](const char *Stage) {
        // QWidget::grab repaints everything and masks damage after a partial update.
        QCoreApplication::processEvents();
        auto *Store = P.backingStore();
        QVERIFY(Store && Store->paintDevice() && Store->paintDevice()->devType() == QInternal::Image);
        const auto *Image = static_cast<const QImage *>(Store->paintDevice());
        const auto Scale = P.devicePixelRatioF();
        const auto Top = Bar->mapTo(&P, QPoint(Back->x() - 8, Back->y() + 8));
        const int X = qRound(Top.x() * Scale), Y = qRound(Top.y() * Scale);
        const auto Ink = fm::style::themeColorsFor(Bar)[fm::style::Token::Line];
        for (int Row = Y; Row < Y + qRound(16 * Scale); ++Row) {
            const auto Color = Image->pixelColor(X, Row);
            QVERIFY2(Color.rgb() == Ink.rgb(), qPrintable(QString("%1 DPR %2 (%3,%4) %5 expected %6")
                .arg(Stage).arg(Scale).arg(X).arg(Row).arg(Color.name(), Ink.name())));
        }
    };
    QTest::qWait(60);
    Check("initial");
    QTest::mouseMove(Back, Back->rect().center());
    QTest::mouseMove(Next, Next->rect().center());
    QTest::mouseMove(Bar, QPoint(6, 4));
    QTest::qWait(80);
    Check("hover");
    F.session_.Play();
    QTRY_COMPARE(F.session_.Snapshot().state_, State::Playing);
    Check("playing");
    F.session_.Pause();
    QTRY_COMPARE(F.session_.Snapshot().state_, State::Paused);
    const auto Time = Clock->text();
    F.session_.SeekTo(250000);
    QTRY_VERIFY(Clock->text() != Time);
    Check("clock");
}

void VideoUiTests::overlayHitTest_data()
{
    QTest::addColumn<int>("width");
    for (int Width : {480, 320, 240, 1440})
        QTest::addRow("%d", Width) << Width;
}
void VideoUiTests::overlayHitTest()
{
    QFETCH(int, width);
    Fixture F;
    const bool Pip = width != 1440;
    VideoPlayerWidget P(&F.session_, Pip ? Mode::Pip : Mode::Full);
    F.session_.Play();
    F.show(P, width, width * 9 / 16);
    auto Surface = P.findChild<VideoSurface *>();
    auto Layer = P.findChild<QWidget *>("video.overlay");
    const QPoint At(20, 50);
    QMouseEvent Move(QEvent::MouseMove, At, Surface->mapToGlobal(At), Qt::NoButton, {}, Qt::NoModifier);
    QCoreApplication::sendEvent(Surface, &Move);
    QTRY_VERIFY(Layer && Layer->isVisible());
    const auto Scale = Layer->devicePixelRatioF();
    QImage Image(Layer->size() * Scale, QImage::Format_ARGB32_Premultiplied);
    Image.setDevicePixelRatio(Scale);
    Image.fill(Qt::transparent);
    Layer->render(&Image, {}, {}, QWidget::DrawChildren);

    // Inspect the entire physical hit rectangle, including the spaces between icon strokes.
    auto Check = [&](QWidget *Widget) {
        const auto Pos = Widget->mapTo(Layer, QPoint());
        const auto Box = QRectF(QPointF(Pos) * Scale, QSizeF(Widget->size()) * Scale).toAlignedRect();
        QVERIFY(!Box.isEmpty() && Image.rect().contains(Box));
        for (int Y = Box.top(); Y <= Box.bottom(); ++Y)
            for (int X = Box.left(); X <= Box.right(); ++X)
                if (!qAlpha(Image.pixel(X, Y)))
                    QFAIL(qPrintable(QString("%1 transparent at (%2,%3)").arg(Widget->objectName()).arg(X).arg(Y)));
    };
    int Buttons = 0, Sliders = 0;
    for (auto *Button : Layer->findChildren<QAbstractButton *>())
        if (Button->isVisible())
        {
            ++Buttons;
            Check(Button);
        }
    for (auto *Slider : Layer->findChildren<QSlider *>())
        if (Slider->isVisible())
        {
            ++Sliders;
            Check(Slider);
        }
    QCOMPARE(Buttons, Pip ? (width > 300 ? 6 : 3) : 12);
    QCOMPARE(Sliders, Pip ? (width > 300 ? 1 : 0) : 2);
    if (Pip)
        Check(Layer);
}
void VideoUiTests::pipOsd_data()
{
    QTest::addColumn<int>("width");
    for (int Width : {480, 320, 240})
        QTest::addRow("%d", Width) << Width;
}
void VideoUiTests::pipOsd()
{
    QFETCH(int, width);
    Fixture F;
    VideoPlayerWidget P(&F.session_, Mode::Pip);
    F.session_.Play();
    F.show(P, width, width * 9 / 16);
    auto *Surface = P.findChild<VideoSurface *>();
    auto *Layer = static_cast<VideoOverlay *>(P.findChild<QWidget *>("video.overlay"));
    QVERIFY(Surface && Layer);
    const QPoint At(20, 50);
    QMouseEvent Move(QEvent::MouseMove, At, Surface->mapToGlobal(At), Qt::NoButton, {}, Qt::NoModifier);
    QCoreApplication::sendEvent(Surface, &Move);
    QTRY_VERIFY(Layer->isVisible() && Layer->controls_);
    const auto Render = [&] {
        QImage Image(Layer->size(), QImage::Format_ARGB32_Premultiplied);
        Image.fill(Qt::transparent);
        Layer->render(&Image, {}, {}, QWidget::RenderFlags{});
        return Image;
    };
    const auto Before = Render();
    P.ShowOsd("음소거", 5000);
    const auto Shown = Render();
    const auto Header = QRect(0, 0, width, 44);
    QCOMPARE(Shown.copy(Header), Before.copy(Header));
    QVERIFY(Shown.pixel(24, 44) != Before.pixel(24, 44));
    for (const auto *Name : {"video.pip", "video.close"})
    {
        auto *Button = Layer->findChild<QAbstractButton *>(Name);
        QVERIFY(Button && Button->isVisible());
        QVERIFY(Header.contains(QRect(Button->mapTo(Layer, QPoint()), Button->size())));
    }
    Shot(P, "PipOsd" + QString::number(width));
    // Losing the controls must not move the current message. A new message
    // without the header goes back to the original inset.
    Layer->controls_ = false;
    const auto Hidden = Render();
    QVERIFY(qAlpha(Hidden.pixel(24, 44)) > 100);
    QVERIFY(!qAlpha(Hidden.pixel(24, 16)));
    P.ShowOsd("음소거 해제", 5000);
    QVERIFY(qAlpha(Render().pixel(24, 16)));
}

void VideoUiTests::pipOutline()
{
    Fixture F;
    PipWindow P(&F.session_, true);
    F.show(P, 480, 270);
    auto *Surface = P.findChild<VideoSurface *>();
    auto *Layer = static_cast<VideoOverlay *>(P.findChild<QWidget *>("video.overlay"));
    QVERIFY(Surface && Layer);
    const auto Check = [&] {
        QCoreApplication::processEvents();
        QCOMPARE(Surface->size(), P.size());
        QVERIFY(P.mask().isEmpty());
        QVERIFY(Layer->isVisible());
        QCOMPARE(Layer->geometry(), P.geometry());
        const auto Scale = Layer->devicePixelRatioF();
        QImage Pixels(Layer->size() * Scale, QImage::Format_ARGB32_Premultiplied);
        Pixels.setDevicePixelRatio(Scale);
        Pixels.fill(Qt::transparent);
        Layer->render(&Pixels, {}, {}, QWidget::DrawChildren);
        const int X = Pixels.width() / 2;
        if (!Layer->controls_)
            QCOMPARE(Pixels.pixelColor(X, Pixels.height() / 2).alpha(), 0);
        const auto Outer = Pixels.pixelColor(X, 0);
        const auto Inner = Pixels.pixelColor(X, qCeil(Scale));
        QVERIFY(Outer.alpha() >= 120 && Outer.red() < 10);
        QVERIFY(Inner.alpha() > 20 && Inner.red() >= 230);
        for (const auto &Point : {Pixels.rect().topLeft(), Pixels.rect().topRight(),
                                  Pixels.rect().bottomLeft(), Pixels.rect().bottomRight()})
            QCOMPARE(Pixels.pixelColor(Point).alpha(), Layer->controls_ ? 1 : 0);
    };
    Check();
    P.hide();
    QCoreApplication::processEvents();
    QVERIFY(!Layer->isVisible());
    P.show();
    Check();
    P.showMinimized();
    QTRY_VERIFY(!Layer->isVisible());
    P.showNormal();
    QTRY_VERIFY(Layer->isVisible());
    Check();
    for (const bool Top : {false, true}) {
        P.SetSettings({{"pipTopmost", Top}});
        QCOMPARE(P.windowFlags().testFlag(Qt::WindowStaysOnTopHint), Top);
        Check();
    }
    const auto Area = P.screen()->availableGeometry();
    for (int Corner = 0; Corner < 4; ++Corner) {
        const auto Target = PipWindow::CornerRect(Area, QSize(320, 180), Corner);
        P.setGeometry(Target);
        Check();
        QCOMPARE(P.geometry(), Target);
    }
    P.resize(480, 270);
    P.move(16, 16);
    const QPoint At(70, 70);
    QMouseEvent Move(QEvent::MouseMove, At, Surface->mapToGlobal(At), Qt::NoButton, {}, Qt::NoModifier);
    QCoreApplication::sendEvent(Surface, &Move);
    QVERIFY(Layer->controls_);
    Check();
    QSignalSpy Return(&P, &PipWindow::ReturnRequested), Close(&P, &PipWindow::ClosePipRequested);
    for (auto Name : {"video.pip", "video.mute", "video.close"}) {
        auto *Button = Layer->findChild<QAbstractButton *>(Name);
        QVERIFY(Button && Button->isVisible());
        QCOMPARE(Layer->childAt(Button->mapTo(Layer, Button->rect().center())), Button);
        QTest::mouseClick(Button, Qt::LeftButton);
        if (Button->objectName() == "video.mute")
            QTRY_VERIFY(F.session_.Snapshot().muted_);
    }
    QCOMPARE(Return.count(), 1);
    QCOMPARE(Close.count(), 1);
}

void VideoUiTests::pip()
{
    Fixture F;
    PipWindow P(&F.session_, true, "산의 하루.mkv");
    QSignalSpy Return(&P, &PipWindow::ReturnRequested), Viewer(&P, &PipWindow::ViewerRequested);
    F.session_.Play();
    F.show(P, 480, 270);
    QVERIFY(P.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QCOMPARE(P.minimumSize(), QSize(240, 135));
    auto Surface = P.findChild<VideoSurface *>();
    auto Layer = P.findChild<QWidget *>("video.overlay");
    QCursor::setPos(5, 5);
    QEvent Leave(QEvent::Leave);
    QCoreApplication::sendEvent(Surface, &Leave);
    QCoreApplication::processEvents();
    Shot(P, "PipWindow");
    QTest::mouseMove(Surface, {92, 81});
    QTRY_VERIFY(Layer->isVisible());
    CheckRect(P.findChild<QWidget *>("video.pip"), P.findChild<QWidget *>("video.bar"), {8, 8, 32, 32});
    CheckRect(P.findChild<VideoTimeline *>(), P.findChild<QWidget *>("video.bar"), {40, 238, 390, 16});
    QCOMPARE(Layer->fontInfo().pixelSize(), 12);
    QVERIFY(qAbs(Layer->fontMetrics().horizontalAdvance("산의 하루.mkv") - 78) <= 1);
    Shot(P, "PipWindow_hover");
    QTest::keyClick(&P, Qt::Key_P);
    QCOMPARE(Return.count(), 1);
    QScopedPointer<QMenu> M(P.CreatePipMenu());
    QCOMPARE(M->actions().size(), 10);
    M->ensurePolished();
    M->resize(M->sizeHint());
    QCOMPARE(static_cast<fm::ui::Menu *>(M.data())->panelRect().size(), QSize(288, 284));
    Shot(*M, "PipMenu");
    P.resize(240, 135);
    QCoreApplication::processEvents();
    QVERIFY(!P.findChild<QWidget *>("video.back10")->isVisible());
    QCOMPARE(Layer->fontInfo().pixelSize(), 12);
    Shot(P, "PipSmall");
    P.SetOwnerAlive(false);
    QTest::keyClick(&P, Qt::Key_P);
    QCOMPARE(Viewer.count(), 1);
    QCOMPARE(P.findChild<QWidget *>("video.pip")->accessibleName(), "뷰어로 열기");
    QCOMPARE(Layer->fontInfo().pixelSize(), 12);
    Shot(P, "PipAlone");
    for (int I = 0; I < 4; ++I)
    {
        auto R = PipWindow::CornerRect({-1440, 0, 1440, 810}, {480, 270}, I);
        QCOMPARE(R.x(), I % 2 ? -496 : -1424);
        QCOMPARE(R.y(), I >= 2 ? 524 : 16);
    }
    P.SetTitle("다음 영상.mkv");
    QCOMPARE(P.windowTitle(), "다음 영상.mkv");
    P.SetSettings({{"keys", QJsonObject{{"hc.video.pip", "F8"}}}, {"pipTopmost", false}});
    QVERIFY(!P.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QTest::keyClick(&P, Qt::Key_P);
    QCOMPARE(Viewer.count(), 1);
    QTest::keyClick(&P, Qt::Key_F8);
    QCOMPARE(Viewer.count(), 2);
    auto Before = P.geometry();
    QRect Saved(100, 100, 240, 135);
    P.RestoreGeometry(Saved, "missing-screen");
    QCOMPARE(P.geometry(), Before);
    P.RestoreGeometry(Saved, P.screen()->name());
    QCOMPARE(P.geometry(), Saved);
    QSignalSpy Settled(&P, &PipWindow::GeometrySettled);
    QTest::mousePress(Surface, Qt::LeftButton, {}, QPoint(50, 50));
    QTest::mouseMove(Surface, {-30, -30});
    QVERIFY(!Layer->isVisible());
    QCOMPARE(Surface->cursor().shape(), Qt::SizeAllCursor);
    QList<QWidget *> Guides;
    for (auto Window : QApplication::topLevelWidgets())
        if (Window->objectName() == "video.pip.guide" && Window->isVisible())
            Guides.append(Window);
    QCOMPARE(Guides.size(), 4);
    std::sort(Guides.begin(), Guides.end(), [](QWidget *A, QWidget *B) {
        return A->y() == B->y() ? A->x() < B->x() : A->y() < B->y();
    });
    QTest::qWait(190);
    QCOMPARE(Settled.count(), 0);
    int Index = 0;
    for (auto Guide : Guides)
    {
        QVERIFY(!Guide->parentWidget());
        QVERIFY(!Guide->windowHandle()->transientParent());
        QVERIFY(Guide->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(Guide->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QVERIFY(Guide->testAttribute(Qt::WA_ShowWithoutActivating));
        QVERIFY(Guide->isVisible());
        auto Size = Guide->size();
        Guide->resize(480, 270);
        Shot(*Guide, "PipGuide" + QString::number(Index++));
        Guide->resize(Size);
    }
    QTest::mouseRelease(Surface, Qt::LeftButton, {}, QPoint(50, 50));
    QCOMPARE(P.pos(), QPoint(16, 16));
    QVERIFY(Surface->cursor().shape() != Qt::SizeAllCursor);
    QTRY_VERIFY(Layer->isVisible());
    QTRY_COMPARE(Settled.count(), 1);
    QCOMPARE(Settled.first().at(0).toRect(), P.geometry());
    QCOMPARE(Settled.first().at(1).toString(), P.screen()->name());
    QTest::mousePress(Surface, Qt::LeftButton, {}, QPoint(238, 50));
    QTest::mouseMove(Surface, {318, 50});
    QTest::mouseRelease(Surface, Qt::LeftButton, {}, QPoint(318, 50));
    QCOMPARE(P.size(), QSize(320, 180));
    QTest::keyClick(&P, Qt::Key_Escape);
    QVERIFY(!P.isVisible());
}
// Exercise the native tool and owner after a drag in both initial topmost modes.
static void checkPipStack(PipWindow &P, bool Top)
{
    auto *Layer = static_cast<VideoOverlay *>(P.findChild<QWidget *>("video.overlay"));
    auto *Canvas = P.findChild<VideoSurface *>();
    QVERIFY(Layer && Canvas);
    QWidget Other;
    Other.setGeometry(P.geometry());
    Other.show();
    const auto Cover = reinterpret_cast<HWND>(Other.winId());
    const auto Above = [](HWND Upper, HWND Lower) {
        for (auto W = GetWindow(Upper, GW_HWNDNEXT); W; W = GetWindow(W, GW_HWNDNEXT))
            if (W == Lower)
                return true;
        return false;
    };
    const auto Check = [&](bool Expected) {
        Other.raise();
        Other.activateWindow();
        QTRY_COMPARE(GetForegroundWindow(), Cover);
        const auto Focus = GetFocus();
        const auto Verify = [&] {
            const auto Player = reinterpret_cast<HWND>(P.internalWinId());
            const auto Tool = reinterpret_cast<HWND>(Layer->internalWinId());
            QVERIFY(IsWindowVisible(Player) && IsWindowVisible(Tool));
            QCOMPARE(GetWindow(Tool, GW_OWNER), Player);
            for (auto Window : {Player, Tool})
                QCOMPARE((GetWindowLongPtrW(Window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, Expected);
            QVERIFY(Above(Tool, Player));
            QVERIFY(Expected ? Above(Player, Cover) : Above(Cover, Tool));
            QCOMPARE(GetForegroundWindow(), Cover);
            QCOMPARE(GetFocus(), Focus);
        };
        QCoreApplication::processEvents();
        Verify();

        QCursor::setPos(P.screen()->availableGeometry().topLeft() + QPoint(5, 5));
        QEvent Leave(QEvent::Leave);
        QCoreApplication::sendEvent(Canvas, &Leave);
        QCoreApplication::processEvents();
        QTRY_VERIFY(!Layer->controls_);
        Verify();
        const QPoint At(70, 70);
        QMouseEvent Move(QEvent::MouseMove, At, Canvas->mapToGlobal(At), Qt::NoButton, {}, Qt::NoModifier);
        QCoreApplication::sendEvent(Canvas, &Move);
        QCoreApplication::processEvents();
        QVERIFY(Layer->controls_);
        Verify();
    };
    Check(Top);
    for (bool Expected : {!Top, Top})
    {
        QScopedPointer<QMenu> Menu(P.CreatePipMenu());
        const auto Focus = GetFocus();
        Menu->actions().at(4)->trigger();
        QCOMPARE(GetForegroundWindow(), Cover);
        QCOMPARE(GetFocus(), Focus);
        QCOMPARE(P.windowFlags().testFlag(Qt::WindowStaysOnTopHint), Expected);
        Check(Expected);
    }
    P.SetSettings({{"pipTopmost", !Top}});
    Check(!Top);
    P.hide();
    QTRY_VERIFY(!Layer->isVisible());
    P.show();
    Check(!Top);
    P.showMinimized();
    QTRY_VERIFY(!Layer->isVisible());
    P.showNormal();
    Check(!Top);
    P.SetSettings({{"pipTopmost", Top}});
    Check(Top);
}
void VideoUiTests::pipMove_data()
{
    QTest::addColumn<bool>("top");
    QTest::newRow("normal") << false;
    QTest::newRow("topmost") << true;
}
void VideoUiTests::pipMove()
{
    QFETCH(bool, top);
    Fixture F;
    PipWindow P(&F.session_, true, {}, {{"pipTopmost", top}});
    const QRect Area = P.screen()->availableGeometry();
    const int Width = Area.width() >= 1000 ? 480 : 240;
    F.show(P, Width, Width * 9 / 16);
    const QRect Target = PipWindow::CornerRect(Area, P.size(), 3);
    P.move(Target.topLeft() - QPoint(100, 80));
    auto Canvas = P.findChild<VideoSurface *>();
    auto Layer = P.findChild<QWidget *>("video.overlay");
    // The offscreen cursor can retain the same global position from the preceding data row.
    QTest::mouseMove(Canvas, {32, 32});
    QTest::mouseMove(Canvas, {40, 40});
    QTRY_VERIFY(Layer->isVisible());
    QTest::mousePress(Canvas, Qt::LeftButton, {}, {40, 40});
    auto Focus = QApplication::focusWidget();
    QVERIFY(Focus);
    QTest::mouseMove(Canvas, {92, 76});
    QCoreApplication::processEvents();
    QVERIFY(!Layer->isVisible());
    QCOMPARE(Canvas->cursor().shape(), Qt::SizeAllCursor);
    QCOMPARE(QApplication::focusWidget(), Focus);
    QCOMPARE(P.pos(), Target.topLeft() - QPoint(48, 44));
    QImage Desktop(Area.size() * P.devicePixelRatioF(), QImage::Format_RGB32);
    Desktop.setDevicePixelRatio(P.devicePixelRatioF());
    Desktop.fill(QColor("#56708C"));
    QPainter Painter(&Desktop);
    if (const auto Path = qEnvironmentVariable("HC_VIDEO_PIP_BACKGROUND"); !Path.isEmpty())
        Painter.drawImage(Desktop.rect(), QImage(Path));
    int Labels = 0, Count = 0;
    for (auto Guide : QApplication::topLevelWidgets())
    {
        if (Guide->objectName() != "video.pip.guide" || !Guide->isVisible())
            continue;
        ++Count;
        if (QGuiApplication::platformName() == "windows")
        {
            const auto GuideHandle = reinterpret_cast<HWND>(Guide->winId());
            auto Below = GetWindow(reinterpret_cast<HWND>(P.winId()), GW_HWNDNEXT);
            while (Below && Below != GuideHandle)
                Below = GetWindow(Below, GW_HWNDNEXT);
            QCOMPARE(Below, GuideHandle);
        }
        const auto Picture = Guide->grab();
        const auto Pixels = Picture.toImage();
        const auto At = Guide->geometry() == Target;
        // The label contains opaque white text. The translucent border never reaches white.
        bool Label = false;
        for (int Y = 0; Y < Pixels.height() && !Label; ++Y)
            for (int X = 0; X < Pixels.width(); ++X)
                if (qAlpha(Pixels.pixel(X, Y)) > 220 && qRed(Pixels.pixel(X, Y)) > 210)
                {
                    Label = true;
                    break;
                }
        QCOMPARE(Label, !At);
        Labels += Label;
        Painter.drawPixmap(Guide->pos() - Area.topLeft(), Picture);
    }
    QCOMPARE(Count, 4);
    QCOMPARE(Labels, 3);
    // Offscreen QPA has no desktop compositor. Capture the widget layers in intended Z order.
    Painter.drawPixmap(P.pos() - Area.topLeft(), P.grab());
    Painter.end();
    const auto Out = qEnvironmentVariable("HC_VIDEO_PIP_SHOTS");
    if (!Out.isEmpty())
        QVERIFY(Desktop.save(Out + (top ? "/Topmost.png" : "/Normal.png")));
    QTest::mouseRelease(Canvas, Qt::LeftButton, {}, {80, 80});
    QTRY_VERIFY(Layer->isVisible());
    QVERIFY(Canvas->cursor().shape() != Qt::SizeAllCursor);
    QCOMPARE(P.geometry(), Target);
    QCOMPARE(P.windowFlags().testFlag(Qt::WindowStaysOnTopHint), top);
    if (QGuiApplication::platformName() == "windows" && qgetenv("HC_VIDEO_UI_REAL_WINDOW") == "1")
        checkPipStack(P, top);
}
void VideoUiTests::pipCaptureLost_data()
{
    QTest::addColumn<bool>("resize");
    QTest::addColumn<bool>("ungrab");
    QTest::newRow("move-ungrab") << false << true;
    QTest::newRow("move-buttons") << false << false;
    QTest::newRow("resize-ungrab") << true << true;
    QTest::newRow("resize-buttons") << true << false;
}
void VideoUiTests::pipCaptureLost()
{
    QFETCH(bool, resize);
    QFETCH(bool, ungrab);
    Fixture F;
    PipWindow P(&F.session_, true, {}, {{"pipTopmost", false}});
    F.show(P, 240, 135);
    P.move(96, 96);
    auto Canvas = P.findChild<VideoSurface *>();
    auto Layer = P.findChild<QWidget *>("video.overlay");
    const QPoint Press(resize ? 238 : 60, 60);
    QSignalSpy Settled(&P, &PipWindow::GeometrySettled);
    QTest::mousePress(Canvas, Qt::LeftButton, {}, Press);
    QTest::mouseMove(Canvas, Press + (resize ? QPoint(48, 0) : QPoint(-52, -52)));
    const auto Held = P.geometry();
    if (resize)
        QCOMPARE(Held.width(), 288);
    else
        QCOMPARE(Held.topLeft(), QPoint(44, 44)); // Within snap range of (16, 16).
    auto Hover = [&](Qt::MouseButtons Buttons = {}) {
        const QPoint At(80, 64);
        QMouseEvent Move(QEvent::MouseMove, At, Canvas->mapToGlobal(At), Qt::NoButton, Buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(Canvas, &Move);
    };
    if (ungrab)
    {
        QEvent Lost(QEvent::UngrabMouse);
        QCoreApplication::sendEvent(Canvas, &Lost);
        Hover(Qt::LeftButton); // A stolen grab can precede physical button release.
    }
    else
        Hover();
    const bool Ended = Canvas->cursor().shape() != Qt::SizeAllCursor;
    const auto After = P.geometry();
    Hover();
    const auto Follow = P.geometry();
    // Reset QtTest's simulated button and exercise a late release after cancellation.
    QTest::mouseRelease(Canvas, Qt::LeftButton, {}, {80, 64});
    QVERIFY(Ended);
    QCOMPARE(After, Held);
    QCOMPARE(Follow, Held);
    QCOMPARE(P.geometry(), Held);
    QTRY_COMPARE(Settled.count(), 1);
    QCOMPARE(Settled.first().first().toRect(), Held);
    QVERIFY(!P.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QTRY_VERIFY(Layer->isVisible());
    for (auto Guide : QApplication::topLevelWidgets())
        if (Guide->objectName() == "video.pip.guide")
            QVERIFY(!Guide->isVisible());
}
void VideoUiTests::settings()
{
    VideoSettingsPage Page;
    // dlgOpts supplies the gap between the page header and its cards.
    auto Layout = qobject_cast<QVBoxLayout *>(Page.layout());
    QVERIFY(Layout);
    Layout->setSpacing(24);
    int Changed = 0;
    Page.SetChanged([&] { ++Changed; });
    Page.resize(1056, 752);
    Page.show();
    Page.Load({});
    Page.setFocus();
    QCOMPARE(Changed, 0);
    auto Saved = Page.Save({{"volume", 150}});
    QCOMPARE(Saved["volume"].toInt(), 150);
    QCOMPARE(Saved["stepSeconds"].toInt(), 5);
    QCOMPARE(Saved["pipOnExit"].toString(), "close");
    QCOMPARE(Saved["quickAction"].toString(), "still");
    QCoreApplication::processEvents();
    auto Field = [&](QString Id, int X, int Y, int H = 32) {
        CheckRect(Page.findChild<QWidget *>("hc.settings.video." + Id), &Page, {X, Y, 310, H});
    };
    Field("quickAction", 193, 153);
    Field("posterPercent", 193, 213);
    Field("viewerStart", 193, 335);
    Field("atEnd", 193, 375);
    Field("stepSeconds", 193, 415);
    Field("hardwareDecoding", 193, 455);
    Field("resume", 193, 495, 20);
    Field("pauseAudioPreview", 193, 543);
    Field("subtitleLanguages", 697, 153);
    Field("audioLanguage", 697, 213);
    Field("autoSubtitle", 697, 253, 20);
    Field("pipOnExit", 697, 423);
    Field("pipSize", 697, 483);
    Field("pipCorner", 697, 523);
    Field("pipTopmost", 697, 563);
    Field("pipSnap", 697, 603);
    Field("pipOnMinimize", 697, 643);
    QCOMPARE(QFontInfo(Page.font()).pixelSize(), 15);
    // Paper cards share the group box wash. The separator occupies the last of the 40 header pixels.
    const auto &Colors = fm::style::themeColorsFor(&Page);
    for (auto Corner : {QPoint(32, 96), QPoint(32, 278), QPoint(536, 96), QPoint(536, 366)})
    {
        const int X = Corner.x() + 400, Y = Corner.y();
        const auto Near = [&](int Offset, fm::style::Token Key) {
            const auto Pixel = Sample(&Page, X, Y + Offset), Target = Colors[Key];
            QVERIFY(qAbs(Pixel.red() - Target.red()) <= 2 && qAbs(Pixel.green() - Target.green()) <= 2 &&
                    qAbs(Pixel.blue() - Target.blue()) <= 2);
        };
        Near(2, fm::style::Token::Alt);
        Near(37, fm::style::Token::Surface);
        Near(39, fm::style::Token::Line);
    }
    Shot(Page, "Settings");
    auto C = Page.findChild<QComboBox *>("hc.settings.video.quickAction");
    QVERIFY(C);
    QCOMPARE(C->count(), 3);
    C->setCurrentIndex(1);
    QCOMPARE(Changed, 1);
    QCOMPARE(Page.Save()["quickAction"].toString(), "mutedPlay");
    auto Exit = Page.findChild<QComboBox *>("hc.settings.video.pipOnExit");
    QCOMPARE(Exit->count(), 2);
    Exit->setCurrentIndex(1);
    QCOMPARE(Page.Save()["pipOnExit"].toString(), "keep");
    C->setCurrentIndex(0);
    Exit->setCurrentIndex(0);
    Shot(Page, "SettingsChoices");
    for (auto Box : {C, Exit})
    {
        Box->showPopup();
        QCoreApplication::processEvents();
        auto List = Box->findChild<QMenu *>("video.choiceMenu");
        QVERIFY(List);
        QCOMPARE(static_cast<fm::ui::Menu *>(List)->panelRect().size(), QSize(310, Box == C ? 106 : 74));
        Shot(*List, Box == C ? "QuickChoices" : "ExitChoices");
        Box->hidePopup();
    }
    // A new item before the header must not change which layout responds to resizes.
    Layout->insertSpacing(0, 1);
    auto Languages = Page.findChild<QComboBox *>("hc.settings.video.subtitleLanguages");
    QVERIFY(Languages);
    auto Position = [&](QWidget *Field) { return Field->mapTo(&Page, QPoint()); };
    Page.resize(760, 1450);
    QTRY_COMPARE(Position(Languages).x(), Position(C).x());
    QVERIFY(Position(Languages).y() > Position(C).y());
    Page.resize(1056, 752);
    QTRY_COMPARE(Position(Languages).y(), Position(C).y());
    QCOMPARE(Position(Languages).x() - Position(C).x(), 504);
    QCOMPARE(VideoSubtitleStyle({}).bottom_, 1080. * .06);
    QCOMPARE(VideoSubtitleStyle({{"bottom", 7}}).bottom_, 1080. * .07);
    QCOMPARE(VideoSubtitleStyle({{"size", 123}}).size_, 56. * 1.23);
    QCOMPARE(VideoSubtitleStyle({}).outline_, 3);
    QCOMPARE(VideoSubtitleStyle({}).size_, 56);
    Fixture F;
    SubtitleDialog Preview({}, &F.session_, nullptr);
    QCursor::setPos(2, 2);
    Preview.show();
    Preview.setFocus();
    QCoreApplication::processEvents();
    for (auto Button : Preview.findChildren<fm::ui::Button *>())
        if (Button->text() == "노란색")
        {
            QVERIFY(!Button->underMouse());
            QVERIFY(!Button->hasFocus());
        }
    Shot(Preview, "SubtitleSettings");
    QCOMPARE(Preview.findChild<QScrollArea *>()->verticalScrollBar()->maximum(), 0);
    auto Head = Preview.findChild<fm::ui::DialogHeader *>();
    QVERIFY(Head && Head->x() == 64);
    auto Boxes = Preview.findChildren<QComboBox *>();
    QCOMPARE(Boxes.size(), 2);
    CheckRect(Boxes.first(), &Preview, {161, 399, 542, 32});
    CheckRect(Boxes.last(), &Preview, {161, 687, 542, 32});
    CheckRect(Preview.findChild<QCheckBox *>(), &Preview, {161, 755, 542, 20});
    int Y = 447;
    for (auto Id : {"size", "bottom", "outline"})
    {
        auto S = Preview.findChild<QSlider *>("video.subtitle." + QString(Id));
        CheckRect(S, &Preview, {161, Y, 470, 32});
        QCOMPARE(Sample(S, 440, 16), fm::style::themeColorsFor(S)[fm::style::Token::Line]);
        Y += 48;
    }
    QCOMPARE(Boxes.first()->currentText(), "맑은 고딕 · 굵게");
    QCOMPARE(Boxes.last()->currentText(), "자동 감지 · 지금 CP949");
    QCOMPARE(Preview.findChildren<QCheckBox *>().size(), 1);
    auto Close = Preview.findChild<QToolButton *>("hc.dialog.close");
    QVERIFY(Close);
    CheckGlyph(Close, {8, 8});
    QVERIFY(qAbs(Close->geometry().center().x() - 695) <= 1);
    QVERIFY(qAbs(Close->geometry().center().y() - 25) <= 1);
    for (auto Label : Preview.findChildren<QLabel *>())
        if (Label->text().startsWith("그림 자막"))
            CheckRect(Label, &Preview, {161, 779, 542, 16});
    Boxes.first()->setCurrentIndex(Boxes.first()->currentIndex() - 1);
    QCOMPARE(Preview.Values()["font"].toString(), "맑은 고딕");
    QVERIFY(!Preview.Values()["bold"].toBool(true));
    Boxes.first()->setCurrentIndex(Boxes.first()->currentIndex() + 1);
    QVERIFY(Preview.Values()["bold"].toBool());
    auto Gap = [&](QString Left, QString Right) {
        QMap<QString, QRect> Bounds;
        for (auto Button : Preview.findChildren<fm::ui::Button *>())
            Bounds.insert(Button->text(), Button->geometry());
        return Bounds.value(Right).left() - Bounds.value(Left).right() - 1;
    };
    QCOMPARE(Gap("흰색", "노란색"), 8);
    QCOMPARE(Gap("없음", "반투명 검정"), 8);
    QCOMPARE(Gap("취소(&C)", "확인(&O)"), 8);
    F.session_.SelectSubtitle(3);
    QTRY_COMPARE(Boxes.last()->currentText(), "자동 감지");
    Probe S;
    SubtitleDialog D({{"size", 150}}, &S, nullptr);
    auto Size = D.findChild<QSlider *>("video.subtitle.size");
    QVERIFY(Size);
    Size->setValue(200);
    QCOMPARE(S.commands_.last().style_.size_, 112.);
    Size->setValue(101);
    Command Copy;
    QVERIFY(FromJson(ToJson(S.commands_.last()), Copy));
    QCOMPARE(Copy.style_.size_, 56.56);
    D.reject();
    QCOMPARE(S.commands_.last().style_.size_, 84.);
    QCOMPARE(SceneFileName("산의 하루.mkv", 330000), "산의 하루 0-05-30.png");
}
void VideoUiTests::speed()
{
    for (auto View : {Mode::Panel, Mode::Full})
    {
        Fixture F;
        VideoPlayerWidget P(&F.session_, View);
        const bool Full = View == Mode::Full;
        F.show(P, Full ? 1440 : 712, Full ? 810 : 546);
        auto Speed = P.findChild<QAbstractButton *>("video.speed");
        auto Audio = P.findChild<QAbstractButton *>("video.audio");
        auto Mute = P.findChild<QAbstractButton *>("video.mute");
        const auto Initial = Speed->geometry();
        const auto AudioRect = Audio->geometry();
        const auto MuteRect = Mute->geometry();
        QCOMPARE(Initial, Full ? QRect(1092, 80, 48, 40) : QRect(432, 33, 48, 32));
        // Compare the actual painting with the centre of an unconstrained button.
        auto Render = [](QAbstractButton *B) {
            QImage Image(B->size() * B->devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
            Image.setDevicePixelRatio(B->devicePixelRatioF());
            Image.fill(Qt::transparent);
            B->render(&Image, {}, {}, QWidget::DrawChildren);
            return Image;
        };
        for (double Rate : {.75, 1.25, 1.0})
        {
            F.session_.SetRate(Rate);
            QTRY_COMPARE(Speed->text(), RateText(Rate));
            QCOMPARE(Speed->geometry(), Initial);
            QCOMPARE(Audio->geometry(), AudioRect);
            QCOMPARE(Mute->geometry(), MuteRect);
            VideoButton Reference({}, {}, Speed->height(), Full, nullptr);
            Reference.setFont(Speed->font());
            Reference.setFixedWidth(Speed->width() + 32);
            Reference.setText(Speed->text());
            Reference.setAttribute(Qt::WA_UnderMouse, Speed->underMouse());
            if (Rate != 1.)
                Shot(P, QString(Full ? "RateFull%1" : "RatePanel%1").arg(qRound(Rate * 100)));
            const auto Actual = Render(Speed);
            const auto Wide = Render(&Reference);
            QCOMPARE(Actual, Wide.copy((Wide.width() - Actual.width()) / 2, 0, Actual.width(), Actual.height()));
        }
    }
}
void VideoUiTests::cpuNotice()
{
    Probe S;
    VideoPlayerWidget P(&S);
    P.resize(712, 546);
    P.show();
    PlaybackSnapshot StateNow;
    MediaInfo Media;
    Media.codec_ = "HEVC";
    for (auto Size : {QSize(3840, 2160), QSize(1920, 1088), QSize(1280, 720), QSize(1080, 1920), QSize(1920, 1089)})
    {
        StateNow.state_ = State::Opening;
        S.publishSnapshot(StateNow);
        emit S.Notified({NoticeKind::Cpu});
        auto Banner = P.findChild<QWidget *>("video.notice");
        QVERIFY(!Banner || Banner->isHidden());
        Media.size_ = Size;
        S.publishInfo(Media);
        StateNow.state_ = State::Ready;
        S.publishSnapshot(StateNow);
        Banner = P.findChild<QWidget *>("video.notice");
        QVERIFY(Banner);
        QCOMPARE(Banner->isVisible(), Size.height() == 2160 || Size.height() == 1089);
        if (Banner->isVisible())
            QCOMPARE(Banner->accessibleDescription(),
                     Size.height() == 2160 ? "그래픽 카드가 HEVC를 지원하지 않아 4K는 끊길 수 있습니다."
                                           : "그래픽 카드가 HEVC를 지원하지 않아 끊길 수 있습니다.");
    }
    for (auto Name : {"HEVC", "VVC", "H.264", "VP9", "MPEG-2", "MPEG-4", "ProRes", "산의 하루.mkv", "노을 산책.mp4", "바다", ""})
        QVERIFY2(!EndsWithConsonant(Name), Name);
    for (auto Name : {"AV1", "VP8", "VC-1", "능선의 밤.webm", "여름"})
        QVERIFY2(EndsWithConsonant(Name), Name);
    emit S.Notified({NoticeKind::Cpu, "decoder fallback"});
    auto Banner = P.findChild<QWidget *>("video.notice");
    QCOMPARE(Banner->accessibleDescription(), "decoder fallback");
    Banner->findChild<QAbstractButton *>("video.noticeClose")->click();
    S.Opening();
    S.publishInfo(Media);
    S.publishSnapshot(StateNow);
    emit S.Notified({NoticeKind::Cpu});
    QVERIFY(Banner->isHidden());
    emit S.Notified({NoticeKind::Cpu, {}, 0, 0, 0, false});
    emit S.Notified({NoticeKind::Cpu});
    QVERIFY(Banner->isVisible());
}
void VideoUiTests::soundNotice()
{
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S);
    F.show(P);
    auto Visible = [&] {
        auto B = P.findChild<QWidget *>("video.notice");
        return B && B->isVisible();
    };
    const Notice Missing{NoticeKind::NoAudio};
    const Notice Connected{NoticeKind::NoAudio, {}, 0, 0, 0, false};
    S.Notify(Missing);
    QVERIFY(!Visible());
    S.SetMuted(true);
    S.Play();
    QTRY_COMPARE(S.Snapshot().state_, State::Playing);
    QVERIFY(!Visible());
    S.SetVolume(0);
    S.SetMuted(false);
    QTRY_VERIFY(!S.Snapshot().muted_);
    QVERIFY(!Visible());
    S.SetVolume(70);
    QTRY_VERIFY(Visible());
    S.Notify(Connected);
    QVERIFY(!Visible());
    S.Notify(Missing);
    QVERIFY(Visible());
    P.findChild<QAbstractButton *>("video.noticeClose")->click();
    QVERIFY(!Visible());
    S.Open({});
    QTRY_COMPARE(S.Snapshot().state_, State::Ready);
    S.Notify(Missing);
    S.Play();
    QTRY_COMPARE(S.Snapshot().state_, State::Playing);
    QVERIFY(!Visible());
    S.Notify(Connected);
    S.Notify(Missing);
    QVERIFY(Visible());
    auto Media = S.Info();
    Media.audio_.clear();
    S.SetMedia(Media);
    S.Open({});
    QTRY_VERIFY(S.Info().audio_.isEmpty());
    S.Notify(Missing);
    S.Play();
    QTRY_COMPARE(S.Snapshot().state_, State::Playing);
    QVERIFY(!Visible());
}
void VideoUiTests::trackToolTips()
{
    Fixture F("감독과 배우가 함께한 아주 긴 해설 트랙 이름");
    VideoPlayerWidget P(&F.session_);
    F.show(P, 712);
    auto *Audio = P.findChild<QAbstractButton *>("video.audio"), *Sub = P.findChild<QAbstractButton *>("video.subtitle");
    const auto Track = VideoTrackLabels(F.session_.Info(), F.session_.Snapshot()).first;
    // 다 보이는 이름은 되풀이하지 않고, 줄었거나 아이콘만 남으면 전체 이름을 보인다.
    QCOMPARE(Sub->toolTip(), Sub->accessibleName());
    QCOMPARE(Audio->toolTip(), Audio->accessibleName() + " · " + Track);
    P.resize(400, 546);
    QCoreApplication::processEvents();
    QVERIFY(Audio->text().isEmpty());
    QCOMPARE(Audio->toolTip(), Audio->accessibleName() + " · " + Track);
    QVERIFY(Sub->toolTip().startsWith(Sub->accessibleName() + " · "));
}
void VideoUiTests::noticeWindow()
{
    Fixture F;
    QWidget Window;
    Window.resize(712, 546);
    Window.show();
    {
        VideoPlayerWidget P(&F.session_, Mode::Panel, &Window);
        F.show(P);
        F.session_.Notify({NoticeKind::Cpu});
        auto Close = P.findChild<QAbstractButton *>("video.noticeClose");
        QVERIFY(Close && Close->isVisible());
        Close->click();
    }
    VideoPlayerWidget Next(&F.session_, Mode::Panel, &Window);
    F.show(Next);
    VideoPlayerWidget Other(&F.session_);
    F.show(Other);
    F.session_.Notify({NoticeKind::Cpu});
    auto B = Next.findChild<QWidget *>("video.notice");
    QVERIFY(!B || B->isHidden());
    auto OtherBanner = Other.findChild<QWidget *>("video.notice");
    QVERIFY(OtherBanner && OtherBanner->isVisible());
    Other.ToggleFullscreen();
    auto Full = Other.findChild<VideoPlayerWidget *>();
    QVERIFY(Full);
    auto Close = Full->findChild<QAbstractButton *>("video.noticeClose");
    QVERIFY(Close && Close->isVisible());
    Close->click();
    Other.ToggleFullscreen();
    QTRY_VERIFY(!Other.Fullscreen());
    F.session_.Notify({NoticeKind::Cpu});
    QVERIFY(OtherBanner->isHidden());
    F.session_.Notify({NoticeKind::Network, "server", 3, 1, 3});
    QWidget *Network = nullptr;
    for (auto Notice : Next.findChildren<QWidget *>("video.notice"))
        if (Notice->isVisible())
            Network = Notice;
    QVERIFY(Network);
    Network->findChild<QAbstractButton *>("video.noticeClose")->click();
    QVERIFY(Network->isHidden());
    F.session_.Notify({NoticeKind::Network, "server", 2, 1, 3});
    QVERIFY(Network->isVisible());
}
void VideoUiTests::noticeScreens()
{
    const auto Qm = qEnvironmentVariable("HC_VIDEO_UI_EN_QM");
    QTranslator English;
    if (!Qm.isEmpty())
    {
        QVERIFY(English.load(Qm));
        QVERIFY(qApp->installTranslator(&English));
    }
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S);
    F.show(P);
    S.SetRate(1.25);
    S.Play();
    QTRY_COMPARE(S.Snapshot().state_, State::Playing);
    const bool En = !Qm.isEmpty();
    const QString Language = En ? "English" : "Korean";
    for (auto Kind : {NoticeKind::Cpu, NoticeKind::NoAudio})
    {
        S.Notify({Kind});
        QCoreApplication::processEvents();
        const bool Cpu = Kind == NoticeKind::Cpu;
        const QString Title = Cpu ? (En ? "Using CPU decoding for this video" : "이 영상은 CPU로 재생합니다")
                                  : (En ? "Playing without sound" : "소리 없이 재생하고 있습니다");
        QWidget *Banner = nullptr;
        for (auto B : P.findChildren<QWidget *>("video.notice"))
            if (B->isVisible())
                Banner = B;
        QVERIFY(Banner && Banner->isVisible());
        QCOMPARE(Banner->accessibleName(), Title);
        if (Cpu)
            QCOMPARE(Banner->accessibleDescription(),
                     En ? "Your graphics card does not support HEVC decoding. 4K video may stutter."
                        : "그래픽 카드가 HEVC를 지원하지 않아 4K는 끊길 수 있습니다.");
        for (auto Label : Banner->findChildren<QLabel *>())
            QCOMPARE(Label->text(), Label->toolTip());
        Shot(P, Language + (Cpu ? "Cpu" : "Sound"));
        S.Notify({Kind, {}, 0, 0, 0, false});
        QVERIFY(Banner->isHidden());
    }
}
void VideoUiTests::states()
{
    Fixture F;
    auto &S = F.session_;
    VideoPlayerWidget P(&S);
    F.show(P, 442, 368);
    auto Media = S.Info();
    Media.codec_ = "VVC";
    S.SetMedia(Media);
    S.Open({});
    QCoreApplication::processEvents();
    for (auto N : {NoticeKind::Network, NoticeKind::Cpu, NoticeKind::NoAudio})
    {
        S.Play();
        QCoreApplication::processEvents();
        Notice Message{N, N == NoticeKind::Network ? "\\\\NAS\\영상" : "", 4, 2, 3};
        S.SetBufferedMs(0);
        S.SeekTo(N == NoticeKind::Network ? 348000 : N == NoticeKind::Cpu ? 200000 : 144000);
        S.Notify(Message);
        QCoreApplication::processEvents();
        auto Visible = [&]() {
            int Count = 0;
            for (auto B : P.findChildren<QWidget *>("video.notice"))
                if (B->isVisible())
                    ++Count;
            return Count;
        };
        QCOMPARE(Visible(), 1);
        for (auto Notice : P.findChildren<QWidget *>("video.notice"))
            if (Notice->isVisible())
            {
                CheckRect(Notice, &P, {0, 0, 442, 53});
                QCOMPARE(Sample(Notice, 4, 4), fm::style::themeColorsFor(Notice)[fm::style::Token::Surface]);
                CheckRect(Notice->findChild<QWidget *>("video.noticeClose"), Notice, {410, 14, 24, 24});
                if (N == NoticeKind::Cpu)
                    QCOMPARE(Notice->accessibleDescription(), "그래픽 카드가 VVC를 지원하지 않아 4K는 끊길 수 있습니다.");
                for (auto Label : Notice->findChildren<QLabel *>())
                    QVERIFY(Label->fontMetrics().horizontalAdvance(Label->text()) <= Label->contentsRect().width());
                QCOMPARE(P.findChild<QWidget *>("video.bar")->height(), 73);
            }
        CheckClocks(P);
        Shot(P, "Notice" + QString::number(int(N)));
        Message.active_ = false;
        S.Notify(Message);
        QCOMPARE(Visible(), 0);
    }
    for (auto K : {FailureKind::Protected, FailureKind::Incomplete, FailureKind::Unsupported, FailureKind::Unreadable,
                   FailureKind::Crashed, FailureKind::MissingFfmpeg})
    {
        S.Fail({K, "AVERROR_INVALIDDATA"});
        QCoreApplication::processEvents();
        auto Panel = P.findChild<QWidget *>("video.failure");
        QVERIFY(Panel);
        QVERIFY(Panel->isVisible());
        QVERIFY(!Panel->accessibleName().isEmpty());
        const bool CanRetry = K == FailureKind::Crashed || K == FailureKind::Incomplete || K == FailureKind::Unreadable;
        auto Actions = Panel->findChildren<fm::ui::Button *>();
        QCOMPARE(Actions.size(), 2);
        QCOMPARE(Actions.first()->objectName(), CanRetry ? "errorAction.retry" : "errorAction.external");
        QCOMPARE(Actions.last()->objectName(), CanRetry ? "errorAction.external" : "errorAction.info");
        if (K == FailureKind::Protected)
        {
            CheckRect(Actions.first(), &P, {32, 217, 194, 32});
            QCOMPARE(Sample(Panel, 6, 6), fm::style::themeColorsFor(Panel)[fm::style::Token::Win]);
        }
        Shot(P, "Failure" + QString::number(int(K)));
        QVERIFY(!P.findChild<VideoSurface *>()->isVisible());
        S.Retry();
        QTRY_VERIFY(!Panel->isVisible());
    }
    P.resize(710, 578);
    P.SetAway(true);
    Shot(P, "QuickAway");
    QVERIFY(!P.findChild<QWidget *>("video.bar")->isVisible());
    Probe Pending;
    VideoPlayerWidget Opening(&Pending);
    Opening.SetMedia("노을 산책.mp4");
    Opening.resize(442, 368);
    Opening.show();
    Pending.Opening();
    QSignalSpy Cancelled(&Opening, &VideoPlayerWidget::OpenCancelled);
    for (auto B : Opening.findChildren<QPushButton *>())
        if (B->text() == "취소")
        {
            QVERIFY(!B->isVisible());
            QTRY_VERIFY(B->isVisible());
            Shot(Opening, "Opening");
            B->click();
            break;
        }
    QCOMPARE(Cancelled.count(), 1);
    QCOMPARE(Pending.commands_.last().action_, Action::Close);
}
void VideoUiTests::lowPanel()
{
    for (auto View : {Mode::Panel, Mode::Viewer})
    {
        Fixture F;
        QWidget Window;
        auto Layout = new QVBoxLayout(&Window);
        Layout->setContentsMargins(0, 0, 0, 0);
        VideoPlayerWidget P(&F.session_, View);
        Layout->addWidget(&P);
        P.findChild<VideoSurface *>()->installEventFilter(&F);
        P.SetMedia("산의 하루.mkv");
        Window.resize(450, 357);
        Window.show();
        auto Bar = P.findChild<QWidget *>("video.bar");
        QVERIFY(Bar);
        F.session_.Play();
        for (int Count = 0; Count <= 2; ++Count)
        {
            if (Count == 1)
                F.session_.Notify({NoticeKind::Cpu});
            if (Count == 2)
                F.session_.Notify({NoticeKind::Network, "server", 4, 2, 3});
            QCoreApplication::processEvents();
            QCOMPARE(Window.size(), QSize(450, 357));
            QCOMPARE(P.size(), Window.size());
            QCOMPARE(Bar->geometry(), QRect(0, 284, 450, 73));
            CheckRect(P.findChild<VideoSurface *>(), &P, {0, Count * 53, 450, 284 - Count * 53});
            QSet<int> Rows;
            for (auto B : P.findChildren<QWidget *>("video.notice"))
                if (B->isVisible())
                {
                    QCOMPARE(B->geometry(), QRect(0, B->y(), 450, 53));
                    QVERIFY(B->y() == 0 || B->y() == 53);
                    Rows.insert(B->y());
                }
            QCOMPARE(Rows.size(), Count);
            for (auto Name : {"video.subtitle", "video.audio", "video.pip", "video.playPause"})
            {
                auto B = Bar->findChild<QAbstractButton *>(Name);
                QVERIFY(B && B->isVisible() && Bar->rect().contains(B->geometry()));
            }
            if (View == Mode::Panel && Count)
                Shot(P, QString("Low%1").arg(Count));
        }
        for (int Height : {275, 274, 275, 274})
        {
            Window.resize(450, Height);
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
            QCOMPARE(Window.height(), Height);
            QCOMPARE(Bar->height(), Height == 275 ? 73 : 37);
            QCOMPARE(Bar->geometry().bottom(), Height - 1);
            QCOMPARE(Bar->findChild<QAbstractButton *>("video.pip")->isVisible(), Height == 275);
        }
        F.session_.Notify({NoticeKind::Network, {}, 0, 0, 0, false});
        F.session_.Notify({NoticeKind::Cpu, {}, 0, 0, 0, false});
        QCoreApplication::processEvents();
        QCOMPARE(Window.size(), QSize(450, 274));
        QCOMPARE(Bar->height(), 73);
        Window.resize(450, 130);
        P.SetAway(true);
        QCoreApplication::processEvents();
        QCOMPARE(Window.size(), QSize(450, 130));
        QSignalSpy Take(&P, &VideoPlayerWidget::ReturnRequested);
        QSignalSpy Close(&P, &VideoPlayerWidget::ClosePipRequested);
        for (auto B : P.findChildren<fm::ui::Button *>())
            if (B->isVisible())
            {
                QVERIFY(P.rect().contains(QRect(B->mapTo(&P, QPoint()), B->size())));
                QCOMPARE(P.childAt(B->mapTo(&P, B->rect().center())), B);
                QTest::mouseClick(B, Qt::LeftButton);
            }
        QCOMPARE(Take.count(), 1);
        QCOMPARE(Close.count(), 1);
        P.SetAway(false);
        F.session_.Fail({FailureKind::Unreadable, "AVERROR_INVALIDDATA"});
        QCoreApplication::processEvents();
        QCOMPARE(Window.size(), QSize(450, 130));
        F.session_.Retry();
        QCoreApplication::processEvents();
        QCOMPARE(Window.size(), QSize(450, 130));
        Window.resize(450, 230);
        Probe Pending;
        VideoPlayerWidget Opening(&Pending, View);
        P.hide();
        Layout->addWidget(&Opening);
        Opening.show();
        Pending.Opening();
        QTRY_COMPARE(Opening.findChild<QWidget *>("video.bar")->height(), 37);
        QCOMPARE(Window.size(), QSize(450, 230));
    }
}
void VideoUiTests::chapters()
{
    Fixture F;
    VideoChapters List(&F.session_);
    List.resize(255, 420);
    List.show();
    QCOMPARE(List.count(), 5);
    QVERIFY(List.item(2)->data(Qt::UserRole + 1).toBool());
    QTRY_VERIFY(List.item(4)->data(Qt::DecorationRole).isValid());
    QCOMPARE(List.visualItemRect(List.item(2)).height(), 64);
    QCOMPARE(Sample(List.viewport(), 6, 140), fm::style::themeColorsFor(&List)[fm::style::Token::AccentSoft]);
    using fm::style::Token;
    const auto &T = fm::style::themeColorsFor(&List);
    QCOMPARE(Sample(&List, 3, 10), T[Token::Surface]);
    QCOMPARE(Sample(&List, 3, 31), T[Token::Surface]);
    CheckInk(&List, {16, 4, 55, 24}, T[Token::Fg2]);
    CheckInk(List.viewport(), {108, 35, 52, 16}, T[Token::Fg2]);
    CheckInk(List.viewport(), {108, 163, 52, 16}, T[Token::Fg2]);
    QVERIFY(Sample(List.viewport(), 16, 9) != Sample(List.viewport(), 18, 9));
    Shot(List, "Chapters");
    QTest::mouseClick(List.viewport(), Qt::LeftButton, {}, List.visualItemRect(List.item(3)).center());
    QTRY_COMPARE(F.session_.Snapshot().positionMs_, 310000);
    auto Status = VideoStatus(F.session_.Info(), F.session_.Snapshot());
    QCOMPARE(Status[0], "3840 × 2160 px");
    QCOMPARE(Status[2], "HEVC 10-bit");
}
void VideoUiTests::fullscreen()
{
    Fixture F;
    VideoPlayerWidget P(&F.session_, Mode::Full);
    F.show(P, 1440, 810);
    F.session_.Play();
    F.session_.SetBufferedMs(492000);
    F.session_.SeekTo(396000);
    auto Bar = P.findChild<QWidget *>("video.bar");
    auto Back = P.findChild<QWidget *>("video.back10");
    QVERIFY(Bar && Back && Back->isVisible());
    const auto Line = fm::style::themeColorsFor(Bar)[fm::style::Token::Line];
    QCOMPARE(Sample(Bar, Back->x() - 13, Back->y() + 20), Line);
    CheckRect(P.findChild<QWidget *>("video.subtitle"), Bar, {873, 80, 89, 40});
    CheckRect(P.findChild<QWidget *>("video.audio"), Bar, {970, 80, 114, 40});
    CheckRect(P.findChild<QWidget *>("video.more"), Bar, {1376, 80, 40, 40});
    QCOMPARE(Sample(P.findChild<VideoTimeline *>(), 100, 12), QColor("#3F74CC"));
    Shot(P, "Fullscreen");
    F.session_.Pause();
    F.session_.SelectSecondarySubtitle(3);
    QCoreApplication::processEvents();
    QScopedPointer<QMenu> M(P.CreateMenu(Menu::Subtitle, &P));
    F.session_.SetBufferedMs(504000);
    F.session_.SeekTo(450000);
    CheckSync(M.data(), 40);
    Shot(P, "FullscreenMenu", M.data());
    F.session_.Play();
    QCoreApplication::processEvents();
    auto Layer = P.findChild<QWidget *>("video.overlay");
    QVERIFY(Layer->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(!Layer->isVisible(), 4000);
    auto Surface = P.findChild<VideoSurface *>();
    QCOMPARE(Surface->cursor().shape(), Qt::BlankCursor);
    QTest::mouseMove(Surface, {80, 80});
    QTRY_VERIFY(Layer->isVisible());
}
void VideoUiTests::liveStyle_data()
{
    QTest::addColumn<QString>("screen");
    QTest::addColumn<QString>("change");
    for (auto Screen :
         {"QuickAway", "Failure", "Notice", "Chapters", "SubtitleSettings", "Settings", "Menu", "Controls"})
        for (auto Change : {"light", "dark", "font", "family"})
            QTest::addRow("%s-%s", Screen, Change) << QString(Screen) << QString(Change);
}
void VideoUiTests::liveStyle()
{
    QFETCH(QString, screen);
    QFETCH(QString, change);
    auto &Manager = Theme::instance();
    const auto Original = Manager.scheme();
    const auto Body = QApplication::font(), MenuFont = QApplication::font("QMenu");
    const bool FontChange = change == "font" || change == "family";
    const auto Cursor = QCursor::pos();
    // Match ApplyFonts, including a family change that keeps the same pixel size.
    const auto SetFonts = [&](QFont Font, QFont MenuFace) {
        QApplication::setFont(Font);
        QApplication::setFont(MenuFace, "QMenu");
        QApplication::setFont(MenuFace, "QMenuBar");
        for (auto Window : QApplication::topLevelWidgets())
            if (auto Popup = qobject_cast<QMenu *>(Window))
                Popup->setFont(MenuFace);
        const int Px = hc::theme::DisplayFontPx(Font);
        if (Manager.uiFontPx() == Px)
            emit Manager.fontsChanged();
        else
            Manager.setUiFontPx(Px);
    };
    const auto Restore = qScopeGuard([&] {
        QCursor::setPos(Cursor);
        if (FontChange)
            SetFonts(Body, MenuFont);
        Manager.setScheme(Original);
    });
    const auto Target = change == "dark" ? Theme::Scheme::Dark : Theme::Scheme::Light;
    Manager.setScheme(change == "light" ? Theme::Scheme::Dark : Theme::Scheme::Light);
    QCursor::setPos(1, 1);
    // Capture the same visible object before and after the product signals.
    // Only the reference image uses a newly constructed widget.
    auto Capture = [&](bool Switch, QImage &Result) {
        Fixture F;
        std::unique_ptr<QWidget> Window;
        QWidget *Subject = nullptr;
        if (screen == "Chapters")
        {
            Window = std::make_unique<VideoChapters>(&F.session_);
            Window->resize(255, 420);
        }
        else if (screen == "Settings")
        {
            Window = std::make_unique<VideoSettingsPage>();
            Window->layout()->setSpacing(24);
            Window->resize(1056, 752);
        }
        else if (screen == "SubtitleSettings")
        {
            Window = std::make_unique<SubtitleDialog>(QJsonObject{}, &F.session_, nullptr);
        }
        else
        {
            auto Player = new VideoPlayerWidget(&F.session_);
            Window.reset(Player);
            const bool Small = screen == "Failure" || screen == "Notice";
            F.show(*Player, Small ? 442 : 710, Small ? 368 : 578);
            if (screen == "QuickAway")
                Player->SetAway(true);
            if (screen == "Failure")
                F.session_.Fail({FailureKind::Protected, "detail"});
            if (screen == "Notice")
                F.session_.Notify({NoticeKind::Network, "server", 4, 2, 3});
            if (screen == "Controls")
                Subject = Player->findChild<QWidget *>("video.bar");
            if (screen == "Menu")
            {
                auto Popup = Player->CreateMenu(Menu::Subtitle, Player);
                Popup->popup({16, 12});
                Subject = Popup;
            }
        }
        if (!Subject)
            Subject = Window.get();
        Window->show();
        if (auto List = qobject_cast<VideoChapters *>(Window.get()))
            QTRY_VERIFY(List->item(4)->data(Qt::DecorationRole).isValid());
        auto Grab = [&] {
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
            return Subject->isVisible() ? Subject->grab().toImage() : QImage();
        };
        if (Switch)
        {
            const auto Before = Grab();
            QVERIFY(!Before.isNull());
            if (FontChange)
            {
                QFont Font("Arial", 12), Face("Consolas", 12);
                if (change == "family")
                {
                    Font.setPointSizeF(Body.pointSizeF());
                    Face.setPointSizeF(MenuFont.pointSizeF());
                }
                SetFonts(Font, Face);
                QCOMPARE(Manager.uiFontPx(), change == "font" ? 16 : 15);
            }
            else
                Manager.setScheme(Target);
            QVERIFY(Subject->isVisible());
            Result = Grab();
            if (change != "family")
                QVERIFY(Before != Result);
        }
        else
            Result = Grab();
        if (auto Popup = qobject_cast<QMenu *>(Subject))
        {
            int Checked = 0;
            for (auto Action : Popup->actions())
            {
                const QString Key = Action->property("video.icon").toString();
                if (Key.isEmpty())
                    continue;
                const auto Expected = VideoGlyphIcon(Key, fm::style::themeColorsFor(Popup)[fm::style::Token::Fg]);
                QCOMPARE(Action->icon().pixmap(16, 16).toImage(), Expected.pixmap(16, 16).toImage());
                ++Checked;
            }
            QVERIFY(Checked >= 2);
        }
    };
    QImage Switched, Fresh;
    Capture(true, Switched);
    Capture(false, Fresh);
    QVERIFY(!Fresh.isNull());
    QCOMPARE(Switched.size(), Fresh.size());
    if (Switched != Fresh)
    {
        QRect Diff;
        int Count = 0;
        for (int Y = 0; Y < Fresh.height(); ++Y)
            for (int X = 0; X < Fresh.width(); ++X)
                if (Switched.pixel(X, Y) != Fresh.pixel(X, Y))
                {
                    Diff |= QRect(X, Y, 1, 1);
                    ++Count;
                }
        qWarning() << "mismatch" << Count << Diff;
    }
    QVERIFY(Switched == Fresh);
}
QTEST_MAIN(VideoUiTests)
