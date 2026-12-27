#include "stdafx.h"
#include "videoTimeline.hpp"

/// 모듈
#include "videoCommands.hpp"
#include "videoControls.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    using fm::style::Token;
    class VideoTimeline::Bubble final : public QWidget
    {
      public:
        Bubble(QWidget *Parent)
            : QWidget(Parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput |
                                  Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint)
        {
            setObjectName("video.thumbnail");
            setAttribute(Qt::WA_ShowWithoutActivating);
            setAttribute(Qt::WA_TranslucentBackground);
            setFixedSize(200, 148);
            BindVideoFont(this, 12);
        }
        QImage image_;
        QString title_, time_;
        void paintEvent(QPaintEvent *) override
        {
            QPainter P(this);
            const auto &T = fm::style::themeColorsFor(this);
            P.setRenderHint(QPainter::Antialiasing);
            const auto Card = QRectF(rect()).adjusted(12, 8, -12, -16);
            VideoShadow(P, Card, 6, T.isDark());
            P.setBrush(T[Token::Surface]);
            P.setPen(T[Token::Line]);
            P.drawRoundedRect(Card.adjusted(.5, .5, -.5, -.5), 6, 6);
            P.translate(Card.topLeft());
            if (Card.height() > 32)
            {
                QRect Box(5, 5, 166, 94);
                P.save();
                QPainterPath Clip;
                Clip.addRoundedRect(Box, 3, 3);
                P.setClipPath(Clip);
                P.fillRect(Box, Qt::black);
                if (!image_.isNull())
                {
                    QRect R(QPoint(), image_.size().scaled(Box.size(), Qt::KeepAspectRatio));
                    R.moveCenter(Box.center());
                    P.drawImage(R, image_);
                }
                P.restore();
            }
            P.setPen(T[Token::Fg]);
            int W = fontMetrics().horizontalAdvance(time_);
            auto R = QRect(9, int(Card.height()) - 21, 158, 16);
            P.drawText(R, Qt::AlignRight | Qt::AlignVCenter, time_);
            R.setRight(R.right() - W - 8);
            P.drawText(R, Qt::AlignVCenter, fontMetrics().elidedText(title_, Qt::ElideRight, R.width()));
        }
    };
    VideoTimeline::VideoTimeline(IVideoSession *Session, bool Overlay, bool Pip, QWidget *Parent)
        : QSlider(Qt::Horizontal, Parent), session_(Session), overlay_(Overlay), pip_(Pip), bubble_(new Bubble(this))
    {
        setObjectName("video.timeline");
        setAccessibleName(tr("재생 위치"));
        setRange(0, 1000000);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(Pip ? 16 : 24);
        setMinimumWidth(12);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setFocusPolicy(Qt::NoFocus);
        debounce_.setSingleShot(true);
        connect(&debounce_, &QTimer::timeout, this, [this] {
            if (session_ && hover_ >= 0)
                session_->RequestThumbnail(hover_, QSize(166, 94) * devicePixelRatioF(), token_ = NextImageToken());
        });
        connect(Session, &IVideoSession::ThumbnailReady, this, [this](qint64 Token, qint64, const QImage &Image) {
            if (!token_ || Token != token_)
                return;
            bubble_->image_ = Image;
            bubble_->update();
        });
        connect(Session, &IVideoSession::InfoChanged, this, &VideoTimeline::clearPreview);
        connect(this, &QSlider::valueChanged, this, [this](int V) {
            if (session_ && !isSliderDown())
                session_->SeekTo(qRound64(session_->Info().durationMs_ * double(V) / maximum()));
        });
    }
    qint64 VideoTimeline::at(int X) const
    {
        return session_ ? qRound64(session_->Info().durationMs_ * qBound(0., (X - 6.) / qMax(1, width() - 12), 1.)) : 0;
    }
    void VideoTimeline::Refresh(qint64 Position)
    {
        if (!session_ || isSliderDown())
            return;
        const QSignalBlocker Block(this);
        auto D = session_->Info().durationMs_;
        setEnabled(D > 0);
        setValue(D ? qRound(Position * double(maximum()) / D) : 0);
        setAccessibleDescription(VideoTime(Position) + " / " + VideoTime(D));
        update();
    }
    void VideoTimeline::preview(int X)
    {
        if (!session_ || !session_->Info().durationMs_)
            return;
        auto Pos = at(X);
        if (isSliderDown())
        {
            setSliderPosition(qRound(Pos * double(maximum()) / session_->Info().durationMs_));
            if (Pos != hover_)
                session_->SeekTo(Pos, SeekMode::Fast);
        }
        if (pip_)
            return;
        if (hover_ != Pos)
        {
            token_ = 0;
            hover_ = Pos;
            if ((!network_ || isSliderDown()) && !debounce_.isActive())
                debounce_.start(60);
        }
        auto Index = CurrentChapter(session_->Info(), Pos);
        bubble_->title_ = session_->Info().chapters_.value(Index).title_;
        bubble_->time_ = VideoTime(Pos);
        bubble_->setFixedHeight(network_ && !isSliderDown() ? 50 : 148);
        bubble_->move(mapToGlobal(QPoint{qBound(0, X - 88, qMax(0, width() - 176)) - 12, -bubble_->height() + 12}));
        bubble_->show();
        bubble_->update();
    }
    void VideoTimeline::clearPreview()
    {
        token_ = 0;
        hover_ = -1;
        debounce_.stop();
        bubble_->hide();
        bubble_->image_ = {};
    }
    void VideoTimeline::mousePressEvent(QMouseEvent *E)
    {
        if (E->button() != Qt::LeftButton)
            return;
        setSliderDown(true);
        hover_ = -1;
        preview(E->pos().x());
    }
    void VideoTimeline::mouseMoveEvent(QMouseEvent *E)
    {
        preview(E->pos().x());
    }
    void VideoTimeline::mouseReleaseEvent(QMouseEvent *E)
    {
        if (E->button() != Qt::LeftButton || !isSliderDown())
            return;
        setSliderDown(false);
        clearPreview();
        if (session_)
            session_->SeekTo(at(E->pos().x()));
    }
    void VideoTimeline::leaveEvent(QEvent *)
    {
        if (!isSliderDown())
            clearPreview();
    }
    void VideoTimeline::hideEvent(QHideEvent *)
    {
        clearPreview();
        setSliderDown(false);
    }
    void VideoTimeline::wheelEvent(QWheelEvent *E)
    {
        E->ignore();
    }
    static void DrawRail(QSlider *Slider, bool Overlay, IVideoSession *Session, bool Pip = false)
    {
        QPainter P(Slider);
        P.setRenderHint(QPainter::Antialiasing);
        const auto &T = fm::style::themeColorsFor(Slider);
        auto Accent = Pip ? QColor("#6F9BE6") : T[Token::Accent];
        auto Edge = Overlay ? QColor(Qt::white) : T[Token::Surface];
        int W = Slider->width() - 12, Y = Slider->height() / 2;
        P.translate(6, Y);
        P.setPen(Qt::NoPen);
        auto Fill = [&](int End, QColor Color) {
            if (End > 0)
            {
                P.setBrush(Color);
                // Volume fills the 72 px track, retaining room for the thumb at either end.
                const int Pad = Session ? 0 : 6;
                P.drawRoundedRect(QRectF(-Pad, -2, End + Pad + (End == W ? Pad : 0), 4), 2, 2);
            }
        };
        Fill(W, Overlay ? QColor(255, 255, 255, Pip ? 82 : 71) : T[Token::Line]);
        auto X = [&](qint64 Ms) {
            return qRound(W * qBound(0., double(Ms) / qMax<qint64>(1, Session->Info().durationMs_), 1.));
        };
        if (Session)
        {
            auto Buffer = Overlay ? QColor(Qt::white) : T[Token::BtnLine];
            Buffer.setAlphaF(Overlay ? .35 : .45);
            Fill(X(Session->Snapshot().bufferedMs_), Buffer);
        }
        int Played = qRound(double(W) * Slider->value() / Slider->maximum());
        Fill(Played, Accent);
        if (Session && !Pip)
        {
            auto &S = Session->Snapshot();
            if (S.loopA_ >= 0)
            {
                int A = X(S.loopA_), B = X(S.loopB_);
                auto C = T.isDark() ? QColor("#F2BA52") : QColor("#E5A11A");
                P.fillRect(A, -6, 2, 12, C);
                if (S.loopB_ >= 0)
                {
                    P.fillRect(B - 2, -6, 2, 12, C);
                    C.setAlphaF(.24);
                    P.fillRect(A + 2, -6, qMax(0, B - A - 4), 12, C);
                }
            }
            for (const auto &C : Session->Info().chapters_)
                if (C.startMs_ > 0)
                    P.fillRect(X(C.startMs_), -3, 2, 6, Overlay ? QColor("#0F0F0D") : Edge);
        }
        if (!Session)
            P.fillRect(W / 2, -5, 1, 10, Overlay ? QColor(Qt::white) : T[Token::Fg2]);
        P.setBrush(Edge);
        P.drawEllipse(QPoint(Played, 0), 8, 8);
        P.setBrush(Accent);
        P.drawEllipse(QPoint(Played, 0), 6, 6);
    }
    void VideoTimeline::paintEvent(QPaintEvent *)
    {
        if (session_)
            DrawRail(this, overlay_, session_, pip_);
    }
    VideoVolume::VideoVolume(bool Overlay, QWidget *Parent) : QSlider(Qt::Horizontal, Parent), overlay_(Overlay)
    {
        setObjectName("video.volume");
        setAccessibleName(tr("음량"));
        setRange(0, 200);
        setSingleStep(5);
        setFixedSize(72, 24);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }
    void VideoVolume::paintEvent(QPaintEvent *)
    {
        DrawRail(this, overlay_, nullptr, parentWidget()->height() > 136);
    }
    void VideoVolume::mousePressEvent(QMouseEvent *E)
    {
        if (E->button() == Qt::LeftButton)
        {
            setSliderDown(true);
            mouseMoveEvent(E);
        }
    }
    void VideoVolume::mouseMoveEvent(QMouseEvent *E)
    {
        if (isSliderDown())
            setValue(qRound((E->pos().x() - 6) * 200. / (width() - 12)));
    }
    void VideoVolume::mouseReleaseEvent(QMouseEvent *E)
    {
        mouseMoveEvent(E);
        setSliderDown(false);
    }
} // namespace hc::video
