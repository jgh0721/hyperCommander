#include "stdafx.h"
#include "videoPlayerWidget.hpp"

/// 모듈
#include "videoControls.hpp"
#include "videoTimeline.hpp"
#include "videoSurface.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/ErrorPanel.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    using fm::ui::Button;
    class ClockLabel final : public QLabel
    {
      public:
        ClockLabel(QWidget *Parent, bool Overlay) : QLabel(Parent), overlay_(Overlay) {}

      protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter P(this);
            P.setPen(overlay_ ? QColor(Qt::white) : fm::style::themeColorsFor(this)[fm::style::Token::Fg2]);
            P.drawText(rect(), Qt::AlignCenter, text());
        }

      private:
        bool overlay_;
    };
    VideoPlayerWidget::VideoPlayerWidget(IVideoSession *Session, Mode View, QWidget *Parent)
        : QWidget(Parent), session_(Session), mode_(View)
    {
        Q_ASSERT(Session);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(tr("동영상 재생기"));
        setObjectName("video.player");
        setAcceptDrops(true);
        if (View == Mode::Full || View == Mode::Pip)
            setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        SetKeys({});
        layout_ = new QVBoxLayout(this);
        layout_->setSpacing(0);
        layout_->setContentsMargins(0, 0, 0, 0);
        layout_->setSizeConstraint(QLayout::SetNoConstraint);
        page_ = new QWidget(this);
        page_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        layout_->addWidget(page_, 1);
        auto Stack = new QStackedLayout(page_);
        Stack->setSizeConstraint(QLayout::SetNoConstraint);
        surface_ = new VideoSurface(Session, page_);
        Stack->addWidget(surface_);
        layer_ = new VideoOverlay(this, View == Mode::Full, View == Mode::Pip);
        connect(
            surface_, &VideoSurface::AttachFailed, this,
            [this] { ShowFailure({FailureKind::Unreadable, tr("영상 표시 표면을 연결하지 못했습니다.")}); },
            Qt::QueuedConnection);
        auto Scroll = new QScrollArea;
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        error_ = Scroll;
        Scroll->setBackgroundRole(QPalette::Window);
        Stack->addWidget(Scroll);
        awayPage_ = new QWidget;
        Stack->addWidget(awayPage_);
        awayPage_->setAutoFillBackground(true);
        awayPage_->setBackgroundRole(QPalette::Window);
        BindVideoStyle(awayPage_, [Page = awayPage_] {
            auto Palette = Page->palette();
            Palette.setColor(QPalette::Window, fm::style::themeColorsFor(Page)[fm::style::Token::Win]);
            Page->setPalette(Palette);
        });
        auto Away = new QVBoxLayout(awayPage_);
        Away->setSizeConstraint(QLayout::SetNoConstraint);
        Away->setSpacing(0);
        Away->addStretch();
        auto Symbol = new VideoButton("pip", tr("PIP 창"), 48, false, awayPage_);
        Symbol->setAttribute(Qt::WA_TransparentForMouseEvents);
        Away->addWidget(Symbol, 0, Qt::AlignCenter);
        Away->addSpacing(16);
        auto Title = new QLabel(tr("PIP 창에서 재생하고 있습니다"));
        BindVideoFont(Title, 16, QFont::DemiBold);
        Title->setAlignment(Qt::AlignCenter);
        Title->setWordWrap(true);
        Title->setMinimumHeight(22);
        Away->addWidget(Title);
        Away->addSpacing(4);
        auto Help = VideoSecondaryLabel(tr("다른 파일을 골라도 PIP 창은 계속 재생됩니다."));
        Help->setAlignment(Qt::AlignCenter);
        Help->setWordWrap(true);
        Help->setMinimumHeight(20);
        Away->addWidget(Help);
        Away->addSpacing(16);
        awaySymbol_ = Symbol;
        awayTitle_ = Title;
        awayHelp_ = Help;
        auto Actions = new QHBoxLayout;
        Actions->setSpacing(8);
        Actions->addStretch();
        auto Take = new Button(tr("여기로 가져오기"));
        Take->setRole(Button::Primary);
        Take->setMinimumWidth(144);
        Actions->addWidget(Take);
        auto Close = new Button(tr("PIP 닫기"));
        Close->setMinimumWidth(90);
        Actions->addWidget(Close);
        Actions->addStretch();
        Away->addLayout(Actions);
        Away->addStretch();
        connect(Take, &QPushButton::clicked, this, &VideoPlayerWidget::ReturnRequested);
        connect(Close, &QPushButton::clicked, this, &VideoPlayerWidget::ClosePipRequested);
        openingPage_ = new QWidget;
        Stack->addWidget(openingPage_);
        openingPage_->setAutoFillBackground(true);
        fm::style::ThemeScope::set(openingPage_, fm::style::ThemeColors(fm::style::Variant::Dark));
        auto Palette = openingPage_->palette();
        Palette.setColor(QPalette::Window, QColor("#0F0F0D"));
        Palette.setColor(QPalette::WindowText, Qt::white);
        openingPage_->setPalette(Palette);
        auto Opening = new QVBoxLayout(openingPage_);
        Opening->setSizeConstraint(QLayout::SetNoConstraint);
        Opening->setSpacing(16);
        Opening->addStretch();
        openingTitle_ = new QLabel;
        openingTitle_->setTextFormat(Qt::PlainText);
        openingTitle_->setAlignment(Qt::AlignCenter);
        Opening->addWidget(openingTitle_);
        class OpeningProgress final : public QProgressBar
        {
          public:
            OpeningProgress()
            {
                timer_.setInterval(32);
                connect(&timer_, &QTimer::timeout, this, [this] { update(); });
            }

          protected:
            void showEvent(QShowEvent *E) override
            {
                QProgressBar::showEvent(E);
                clock_.start();
                timer_.start();
            }
            void hideEvent(QHideEvent *E) override
            {
                timer_.stop();
                QProgressBar::hideEvent(E);
            }
            void paintEvent(QPaintEvent *) override
            {
                QPainter P(this);
                P.setRenderHint(QPainter::Antialiasing);
                P.setPen(Qt::NoPen);
                P.setBrush(QColor(255, 255, 255, 71));
                P.drawRoundedRect(rect(), 2, 2);
                P.setBrush(QColor("#6F9BE6"));
                P.drawRoundedRect(QRect(144 - qAbs(144 - int(clock_.elapsed() / 6 % 288)), 0, 96, 4), 2, 2);
            }

          private:
            QTimer timer_;
            QElapsedTimer clock_;
        };
        auto Progress = new OpeningProgress;
        Progress->setRange(0, 0);
        Progress->setFixedSize(240, 4);
        Progress->setTextVisible(false);
        Progress->setAccessibleName(tr("여는 중"));
        Opening->addWidget(Progress, 0, Qt::AlignCenter);
        auto Cancel = new Button(tr("취소"));
        Cancel->setCompact(true);
        Cancel->setFixedHeight(24);
        BindVideoStyle(Cancel, [Cancel] {
            Cancel->setFont(fm::style::pixelFont(QApplication::font(), 12));
            Cancel->setFixedWidth(qMax(42, Cancel->fontMetrics().horizontalAdvance(Cancel->text()) + 18));
        });
        fm::style::ThemeScope::set(Cancel,
                                   fm::style::ThemeColors(fm::style::Variant::Light, fm::style::Design::PaperFluent));
        Opening->addWidget(Cancel, 0, Qt::AlignCenter);
        Opening->addStretch();
        connect(Cancel, &QPushButton::clicked, this, [this] {
            if (session_)
                session_->Close();
            emit OpenCancelled();
        });
        createControls();
        BindVideoStyle(this, [this] { arrange(); });
        for (auto T : {&idle_, &osd_, &delay_, &click_})
            T->setSingleShot(true);
        connect(&delay_, &QTimer::timeout, this, &VideoPlayerWidget::showOpening);
        connect(&click_, &QTimer::timeout, this, [this] { Execute("hc.video.playPause"); });
        connect(&osd_, &QTimer::timeout, this, [this] {
            layer_->osd_.clear();
            placeOverlay();
        });
        connect(&idle_, &QTimer::timeout, this, [this] {
            // A translucent PIP overlay can miss Leave when the pointer crosses
            // another native surface. Check again while the controls are up.
            if ((mode_ == Mode::Pip && geometry().contains(QCursor::pos())) || popup_ ||
                timeline_->isSliderDown() || (volume_ && volume_->isSliderDown()))
            {
                idle_.start(500);
                return;
            }
            layer_->controls_ = false;
            if (mode_ == Mode::Full)
                surface_->setCursor(Qt::BlankCursor);
            arrange();
            placeOverlay();
        });
        connect(&interpolate_, &QTimer::timeout, this, &VideoPlayerWidget::position);
        connect(Session, &IVideoSession::PositionChanged, this, [this] {
            elapsed_.restart();
            position();
        });
        connect(Session, &IVideoSession::InfoChanged, this, &VideoPlayerWidget::refresh);
        connect(Session, &IVideoSession::SnapshotChanged, this, &VideoPlayerWidget::refresh);
        connect(Session, &IVideoSession::Failed, this, &VideoPlayerWidget::ShowFailure);
        connect(Session, &IVideoSession::Notified, this, &VideoPlayerWidget::ShowNotice);
        connect(Session, &QObject::destroyed, this, [this] {
            interpolate_.stop();
            layer_->hide();
            setEnabled(false);
        });
        connect(Session, &IVideoSession::SceneReady, this, [this](qint64 Token, const QImage &Image) {
            if (!sceneToken_ || Token != sceneToken_)
                return;
            sceneToken_ = 0;
            if (Image.isNull())
            {
                ShowOsd(tr("현재 장면을 가져오지 못했습니다."));
                return;
            }
            if (copy_)
            {
                QApplication::clipboard()->setImage(Image);
                ShowOsd(tr("현재 장면을 복사했습니다."));
                return;
            }
            auto D = new QFileDialog(this, tr("현재 장면 저장"), sceneName_, tr("PNG 이미지 (*.png)"));
            D->setAcceptMode(QFileDialog::AcceptSave);
            D->setDefaultSuffix("png");
            D->setAttribute(Qt::WA_DeleteOnClose);
            connect(D, &QFileDialog::fileSelected, this, [this, Image](QString Path) {
                QSaveFile File(Path);
                if (File.open(QIODevice::WriteOnly) && Image.save(&File, "PNG") && File.commit())
                    ShowOsd(tr("현재 장면을 저장했습니다."));
                else
                    ShowOsd(tr("현재 장면을 저장하지 못했습니다."));
            });
            D->open();
        });
        if (auto Owner = qobject_cast<VideoPlayerWidget *>(Parent); View == Mode::Full && Owner)
            playbackNotices_ = Owner->playbackNotices_;
        qApp->installEventFilter(this);
        refresh();
    }
    VideoPlayerWidget::~VideoPlayerWidget()
    {
        qApp->removeEventFilter(this);
        if (full_)
            delete full_.data();
        surface_->SetActive(false);
        delete layer_;
    }
    QWidget *VideoPlayerWidget::overlay() const
    {
        return layer_;
    }
    void VideoPlayerWidget::SetSettings(const QJsonObject &Settings)
    {
        settings_ = Settings;
        if (session_ && mode_ != Mode::Full && mode_ != Mode::Pip && Settings.contains("audioDevice"))
            session_->SetAudioDevice(Settings["audioDevice"].toString());
        if (full_)
            full_->SetSettings(Settings);
    }
    void VideoPlayerWidget::SetFileStepEnabled(bool Enabled)
    {
        fileStepEnabled_ = Enabled;
        for (const auto *Id : {"previous", "next"})
            if (auto *Button = buttons_.value(Id))
                Button->setEnabled(Enabled);
        if (full_)
            full_->SetFileStepEnabled(Enabled);
    }

    void VideoPlayerWidget::SetMedia(QString Title, bool Network)
    {
        title_ = Title;
        network_ = Network;
        timeline_->SetNetwork(Network);
        layer_->title_ = Title;
        layer_->update();
        sceneToken_ = 0;
        if (full_)
            full_->SetMedia(Title, Network);
    }
    void VideoPlayerWidget::ShowOsd(const QString &Text, int DurationMs)
    {
        if (full_)
        {
            full_->ShowOsd(Text, DurationMs);
            return;
        }
        layer_->osdBelowTitle_ = layer_->controls_;
        layer_->osd_ = Text;
        osd_.start(DurationMs);
        placeOverlay();
    }
    void VideoPlayerWidget::createControls()
    {
        const bool Pip = mode_ == Mode::Pip, Full = mode_ == Mode::Full, Over = Pip || Full;
        bar_ = new QWidget(Over ? static_cast<QWidget *>(layer_) : this);
        bar_->setObjectName("video.bar");
        bar_->setMouseTracking(true);
        if (!Over)
        {
            bar_->setFixedHeight(73);
            bar_->setAutoFillBackground(true);
            bar_->setBackgroundRole(QPalette::Base);
            layout_->addWidget(bar_);
        }
        auto Add = [&](QString Id, QString Label, int Size = 0, QString Icon = QString()) {
            auto B = new VideoButton(Icon.isNull() ? Id : Icon, Label, Size ? Size : Full ? 40 : 32, Over, bar_);
            B->setObjectName("video." + Id);
            buttons_[Id] = B;
            if (Id == "more" || Id == "subtitle" || Id == "audio" || Id == "speed")
                B->setCheckable(true);
            connect(B, &QAbstractButton::clicked, this, [this, B, Id] {
                setFocus(Qt::MouseFocusReason);
                if (Id == "subtitle")
                    popup(Menu::Subtitle, B);
                else if (Id == "audio")
                    popup(Menu::Audio, B);
                else if (Id == "speed")
                    popup(Menu::Speed, B);
                else if (Id == "more")
                    popup(Menu::More, B);
                else if (Id == "back10" || Id == "forward10")
                {
                    if (session_)
                        session_->SeekBy(Id == "back10" ? -10000 : 10000);
                }
                else if (Id == "close")
                    close();
                else
                    Execute("hc.video." + Id);
            });
        };
        Add("playPause", tr("재생"), Pip ? 48 : 0, "play");
        Add("mute", tr("음소거"), 0, "sound");
        Add("back10", tr("10초 뒤로"), Pip ? 40 : 0);
        Add("forward10", tr("10초 앞으로"), Pip ? 40 : 0);
        if (Pip)
        {
            Add("pip", tr("원래 자리로"), 32, "return");
            Add("close", tr("PIP 닫기"));
        }
        else
        {
            Add("previous", tr("이전 영상"));
            Add("next", tr("다음 영상"));
            Add("subtitle", tr("자막"));
            Add("audio", tr("오디오 트랙"));
            Add("speed", tr("재생 속도"), 0, QStringLiteral(""));
            Add("pip", tr("PIP 창으로 보기"));
            Add("fullscreen", Full ? tr("전체 화면 끝내기") : tr("전체 화면"), 0, Full ? "exitFull" : "fullscreen");
            Add("more", tr("더 보기"));
            volume_ = new VideoVolume(Full, bar_);
            connect(volume_, &QSlider::valueChanged, this, &VideoPlayerWidget::setVolume);
        }
        timeline_ = new VideoTimeline(session_, Over, Pip, bar_);
        current_ = new ClockLabel(bar_, Over);
        current_->setObjectName("video.current");
        duration_ = new ClockLabel(bar_, Over);
        duration_->setObjectName("video.duration");
        for (auto L : {current_, duration_})
        {
            L->setAttribute(Qt::WA_TransparentForMouseEvents);
            BindVideoStyle(L, [L, Full] {
                L->setFont(fm::style::withTabularNumbers(fm::style::pixelFont(QApplication::font(), Full ? 14 : 12)));
            });
        }
    }
    void VideoPlayerWidget::arrange()
    {
        if (!session_)
            return;
        bool Pip = mode_ == Mode::Pip, Full = mode_ == Mode::Full;
        int W = width(), H = surface_->height();
        int Time = qMax(current_->text().size(), duration_->text().size()) <= 4
                       ? (Full ? 26 : 22)
                       : qMax(Full ? 26 : 22, qMax(current_->fontMetrics().horizontalAdvance(current_->text()),
                                                   duration_->fontMetrics().horizontalAdvance(duration_->text())) -
                                                  1);
        // Keep the design slot and timeline fixed. Only the paint surface
        // grows, equally on both sides, to include fractional glyph edges.
        constexpr int Bleed = 4;
        if (Pip)
        {
            bar_->setGeometry(0, 0, W, H);
            bar_->setVisible(layer_->controls_);
            buttons_["pip"]->move(8, 8);
            buttons_["close"]->move(W - 40, 8);
            buttons_["playPause"]->move(W / 2 - 24, H / 2 - 24);
            buttons_["back10"]->move(W / 2 - 80, H / 2 - 20);
            buttons_["forward10"]->move(W / 2 + 40, H / 2 - 20);
            current_->setGeometry(16 - Bleed, H - 40, Time + 2 * Bleed, 32);
            duration_->hide();
            buttons_["mute"]->move(W - 48, H - 40);
            timeline_->setGeometry(18 + Time, H - 32, qMax(0, W - 68 - Time), 16);
            for (auto Id : {"back10", "forward10", "mute"})
                buttons_[Id]->setVisible(W > 300);
            current_->setVisible(W > 300);
            timeline_->setVisible(W > 300);
            return;
        }
        if (Full)
        {
            bar_->setGeometry(0, H - 136, W, 136);
            bar_->setVisible(layer_->controls_);
        }
        int Margin = Full ? 24 : 8, Gap = Full ? 8 : 4, Size = Full ? 40 : 32, Y = Full ? 80 : 33, Line = Full ? 48 : 5;
        current_->setGeometry(Margin - Bleed, Line, Time + 2 * Bleed, 24);
        duration_->setGeometry(W - Margin - Time - Bleed, Line, Time + 2 * Bleed, 24);
        int Inset = Margin + Time + (Full ? 16 : 8) - 6;
        timeline_->setGeometry(Inset, Line, qMax(0, W - 2 * Inset), 24);
        narrow_ = W < (Full ? 820 : 652);
        const auto [Audio, Subtitle] = VideoTrackLabels(session_->Info(), session_->Snapshot());
        buttons_["audio"]->setText(narrow_ ? QString() : Audio);
        buttons_["subtitle"]->setText(narrow_ ? QString() : Subtitle);
        auto Speed = buttons_["speed"];
        Speed->setText(RateText(session_->Snapshot().rate_));
        int X = Margin;
        for (auto Id : {"previous", "playPause", "next", "back10", "forward10"})
        {
            auto B = buttons_[Id];
            bool Seek = B == buttons_["back10"] || B == buttons_["forward10"];
            bool Show = bar_->height() > 37 && (!Seek || !narrow_) && (W >= 340 || B == buttons_["playPause"]);
            B->setVisible(Show && !opening_);
            if (!Show)
                continue;
            if (B == buttons_["back10"])
                X += Gap + 9;
            B->move(X, Y);
            X += Gap + Size;
        }
        int Right = W - Margin;
        auto Place = [&](QString Id, int Len) {
            auto B = buttons_[Id];
            bool Show = bar_->height() > 37 && Len > 0 && Right - Len >= X && !opening_;
            B->setVisible(Show);
            if (Show)
            {
                Right -= Len;
                B->setFixedWidth(Len);
                B->move(Right, Y);
                Right -= Gap;
            }
        };
        for (auto Id : {"more", "fullscreen", "pip"})
            Place(Id, Size);
        volume_->setVisible(bar_->height() > 37 && !narrow_ && !opening_);
        if (!narrow_)
        {
            Right -= volume_->width() + 4;
            volume_->move(Right, Y + (Size - 24) / 2);
            Right -= Gap;
        }
        Place("mute", Size);
        // 배속은 아이콘이 없어 좌우 4px씩만 남겨도 기본 글꼴의 1.25×까지 48px 안에 들어간다.
        const int SpeedWidth = qCeil(QFontMetricsF(Speed->font()).horizontalAdvance(Speed->text())) + 8;
        Place("speed", narrow_ ? 0 : qMax(48, SpeedWidth));
        // 단추에 트랙 이름이 다 보이지 않으면 도구 설명에서 알려 준다.
        const auto Describe = [this, Size](const char *Id, const QString &Track) {
            auto *Button = buttons_[Id];
            const bool Shown = !narrow_ && Button->width() - Size / 2 - 22 >= Button->fontMetrics().horizontalAdvance(Track);
            Button->setToolTip(Shown ? Button->accessibleName() : Button->accessibleName() + " · " + Track);
        };
        if (narrow_)
        {
            Place("audio", Size);
            Place("subtitle", Size);
            Describe("audio", Audio);
            Describe("subtitle", Subtitle);
            return;
        }
        const auto TrackWidth = [Size](const VideoButton *Button) {
            return Size / 2 + 24 + qCeil(QFontMetricsF(Button->font()).horizontalAdvance(Button->text()));
        };
        int AudioWidth = TrackWidth(buttons_["audio"]) + 1;
        int SubtitleWidth = TrackWidth(buttons_["subtitle"]);
        const int Available = Right - X - Gap;
        if (AudioWidth + SubtitleWidth > Available)
        {
            // 짧은 쪽이 남기는 폭은 긴 쪽에 주고, 둘 다 길면 홀수 1px은 자막에 둔다.
            AudioWidth = qMin(AudioWidth, qMax(Available / 2, Available - SubtitleWidth));
            SubtitleWidth = Available - AudioWidth;
        }
        Place("audio", AudioWidth);
        Place("subtitle", SubtitleWidth);
        Describe("audio", Audio);
        Describe("subtitle", Subtitle);
    }
    void VideoPlayerWidget::position()
    {
        if (!session_)
            return;
        auto &S = session_->Snapshot();
        auto &M = session_->Info();
        auto Pos = S.positionMs_;
        if (S.state_ == State::Playing && elapsed_.isValid())
            Pos += qRound64(qMin<qint64>(elapsed_.elapsed(), 150) * S.rate_);
        if (M.durationMs_)
            Pos = qMin(Pos, M.durationMs_);
        auto T = VideoTime(Pos);
        bool Change = current_->text() != T;
        current_->setText(T);
        duration_->setText(VideoTime(M.durationMs_));
        timeline_->Refresh(Pos);
        if (Change)
            arrange();
        if (mode_ == Mode::Full && Change)
        {
            layer_->chapter_ = M.chapters_.value(CurrentChapter(M, Pos)).title_;
            layer_->update();
        }
    }
    void VideoPlayerWidget::refresh()
    {
        if (!session_)
            return;
        auto &S = session_->Snapshot();
        if (mode_ != Mode::Pip && S.place_ == Place::Pip)
            away_ = true;
        if (away_)
            for (auto B : notices_)
                B->hide();
        if (S.state_ != last_)
        {
            last_ = S.state_;
            if (last_ == State::Opening || last_ == State::Idle)
            {
                playbackNotices_.clear();
                for (auto B : notices_)
                    B->hide();
                away_ = S.place_ == Place::Pip && mode_ != Mode::Pip;
                sceneToken_ = 0;
                click_.stop();
                layer_->osd_.clear();
                layer_->dim_ = false;
            }
            if (last_ == State::Opening)
                delay_.start(300);
            else
            {
                delay_.stop();
                opening_ = false;
            }
        }
        bool Playing = S.state_ == State::Playing;
        auto Play = buttons_["playPause"];
        Play->iconKey_ = Playing ? "pause" : "play";
        Play->SetLabel(Playing ? tr("일시정지") : tr("재생"));
        Play->update();
        auto Mute = buttons_["mute"];
        Mute->iconKey_ = S.muted_ || S.volume_ == 0 ? "mute" : "sound";
        Mute->SetLabel(S.muted_ ? tr("소리 켜기") : tr("음소거"));
        Mute->update();
        if (volume_ && !volume_->isSliderDown())
        {
            QSignalBlocker Block(volume_);
            volume_->setValue(S.muted_ ? 0 : S.volume_);
            volume_->setToolTip(tr("음량 %1%").arg(S.volume_));
        }
        elapsed_.restart();
        position();
        updatePage();
    }
    void VideoPlayerWidget::showOpening()
    {
        opening_ = true;
        openingTitle_->setText(
            fontMetrics().elidedText((EndsWithConsonant(title_) ? tr("%1을 여는 중") : tr("%1를 여는 중")).arg(title_),
                                     Qt::ElideMiddle, width() - 32));
        updatePage();
    }
    void VideoPlayerWidget::SetAway(bool Away)
    {
        away_ = Away;
        updatePage();
    }
    void VideoPlayerWidget::updatePage()
    {
        updatePlaybackNotices();
        bool Failed = last_ == State::Failed;
        surface_->SetActive(!away_ && !full_);
        auto Stack = static_cast<QStackedLayout *>(page_->layout());
        Stack->setCurrentIndex(away_ ? 2 : Failed ? 1 : opening_ ? 3 : 0);
        bool Show = !away_ && !Failed && !full_;
        int Available = height();
        for (auto Notice : std::as_const(notices_))
            if (!Notice->isHidden())
                Available -= Notice->height();
        if (away_)
        {
            // Reserve space for both actions before the decorative icon and explanatory text.
            awaySymbol_->setVisible(Available >= 196);
            awayHelp_->setVisible(Available >= 144);
            awayTitle_->setVisible(Available >= 112);
        }
        if (mode_ != Mode::Full && mode_ != Mode::Pip)
        {
            // Always test the full bar, independent of its current height, to avoid resize oscillation.
            constexpr int FullBar = 73;
            bar_->setFixedHeight(opening_ || Available - FullBar < 96 ? 37 : FullBar);
            bar_->setVisible(Show);
        }
        if (Show && isVisible() && last_ == State::Playing)
        {
            if (!interpolate_.isActive())
                interpolate_.start(33);
        }
        else
            interpolate_.stop();
        arrange();
        placeOverlay();
    }
    void VideoPlayerWidget::syncOverlayControls(bool Visible)
    {
        if (!Visible && mode_ == Mode::Pip)
            idle_.stop();
        if (!session_ || (mode_ != Mode::Full && mode_ != Mode::Pip) || overlayControls_ == Visible)
            return;
        overlayControls_ = Visible;
        session_->SetOverlayControls(Visible);
    }
    void VideoPlayerWidget::placeOverlay()
    {
        layer_->big_ =
            mode_ != Mode::Pip && !popup_ && (last_ == State::Paused || last_ == State::Ready || last_ == State::Ended);
        bool Show = !movingPip_ && !away_ && !full_ && surface_->isVisible() && !window()->isMinimized() &&
                    (mode_ == Mode::Pip || layer_->big_ || layer_->controls_ || layer_->dim_ || !layer_->osd_.isEmpty());
        // The PIP rim stays visible even after the controls fade out.
        if (mode_ == Mode::Pip)
            bar_->setVisible(layer_->controls_);
        if (Show)
        {
            auto Geometry = QRect(surface_->mapToGlobal(QPoint{0, 0}), surface_->size());
            if (layer_->geometry() != Geometry)
                layer_->setGeometry(Geometry);
        }
        syncOverlayControls(Show && layer_->controls_);
        layer_->setVisible(Show);
        if (Show)
            layer_->update();
    }
    void VideoPlayerWidget::reveal()
    {
        if (movingPip_ || (mode_ != Mode::Full && mode_ != Mode::Pip))
            return;
        idle_.start(3000);
        if (layer_->controls_)
            return;
        layer_->controls_ = true;
        // A message may outlive the header. Keep it below the title until
        // the next message even if Leave hides the controls in the meantime.
        if (!layer_->osd_.isEmpty())
            layer_->osdBelowTitle_ = true;
        surface_->unsetCursor();
        arrange();
        placeOverlay();
    }
    void VideoPlayerWidget::showEvent(QShowEvent *E)
    {
        QWidget::showEvent(E);
        updatePage();
        if (mode_ == Mode::Full)
            reveal();
    }
    void VideoPlayerWidget::hideEvent(QHideEvent *E)
    {
        syncOverlayControls(false);
        layer_->hide();
        interpolate_.stop();
        click_.stop();
        QWidget::hideEvent(E);
    }
    void VideoPlayerWidget::resizeEvent(QResizeEvent *E)
    {
        QWidget::resizeEvent(E);
        updatePage();
    }
} // namespace hc::video
