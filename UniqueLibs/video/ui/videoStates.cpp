#include "stdafx.h"
#include "videoPlayerWidget.hpp"

/// 모듈
#include "videoControls.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Label.h>
#include <fmwidgets/Button.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    class StateMark final : public QWidget
    {
      public:
        enum Shape
        {
            Warning,
            Info,
            Error
        };
        explicit StateMark(Shape Type) : type_(Type)
        {
            int N = Type == Error ? 32 : 20;
            setFixedSize(N, N);
        }
        void paintEvent(QPaintEvent *) override
        {
            using fm::style::Token;
            const auto &T = fm::style::themeColorsFor(this);
            QPainter P(this);
            P.setRenderHint(QPainter::Antialiasing);
            P.scale(width() / 20., height() / 20.);
            P.setPen(Qt::NoPen);
            if (type_ == Warning)
            {
                P.setBrush(T.isDark() ? QColor("#F2BA52") : QColor("#E5A11A"));
                P.drawPolygon(QPolygonF{{10, 2}, {18.5, 17}, {1.5, 17}});
                P.setPen(QPen(QColor("#161616"), 1.5, Qt::SolidLine, Qt::FlatCap));
                P.drawLine(QLineF(10, 7.5, 10, 12.5));
                P.drawLine(QLineF(10, 14, 10, 15.5));
            }
            else
            {
                P.setBrush(T[type_ == Error ? Token::Danger : Token::Accent]);
                P.drawEllipse(QPointF(10, 10), 8.5, 8.5);
                P.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::FlatCap));
                if (type_ == Error)
                {
                    P.drawLine(7, 7, 13, 13);
                    P.drawLine(13, 7, 7, 13);
                }
                else
                {
                    P.drawLine(10, 9, 10, 14);
                    P.drawLine(QLineF(10, 5.5, 10, 7));
                }
            }
        }

      private:
        Shape type_;
    };

    class VideoNotice final : public QWidget
    {
      public:
        VideoNotice(NoticeKind Kind, IVideoSession *Session)
        {
            setObjectName("video.notice");
            setFixedHeight(53);
            auto Row = new QHBoxLayout(this);
            Row->setContentsMargins(12, 8, 8, 9);
            Row->setSpacing(12);
            Row->addWidget(new StateMark(Kind == NoticeKind::Cpu ? StateMark::Info : StateMark::Warning));
            auto Column = new QVBoxLayout;
            Column->setSpacing(0);
            title_ = new QLabel;
            detail_ = new fm::ui::Label({}, fm::ui::Label::Meta);
            for (auto L : {title_, detail_})
            {
                L->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                L->setTextFormat(Qt::PlainText);
                Column->addWidget(L);
            }
            title_->setFixedHeight(20);
            detail_->setFixedHeight(16);
            BindVideoFont(title_, 15, QFont::Bold);
            BindVideoStyle(this, [this] { updateText(); });
            Row->addLayout(Column, 1);
            if (Kind == NoticeKind::Network)
            {
                auto Retry = new fm::ui::Button(VideoPlayerWidget::tr("지금 다시 시도"));
                Retry->setCompact(true);
                Retry->setFixedHeight(24);
                BindVideoStyle(Retry, [Retry] {
                    Retry->setFont(fm::style::pixelFont(QApplication::font(), 12));
                    Retry->setFixedWidth(qMax(98, Retry->fontMetrics().horizontalAdvance(Retry->text()) + 18));
                });
                Row->addWidget(Retry);
                connect(Retry, &QPushButton::clicked, Session, &IVideoSession::Retry);
            }
            auto Close = new VideoButton("close", VideoPlayerWidget::tr("닫기"), 24, false, this);
            Close->setObjectName("video.noticeClose");
            Close->setFocusPolicy(Qt::StrongFocus);
            Row->addWidget(Close);
            connect(Close, &QAbstractButton::clicked, this, &QWidget::hide);
        }
        void SetText(const QString &Text)
        {
            title_->setToolTip(Text);
            setAccessibleName(Text);
            updateText();
        }
        void SetDetail(const QString &Text)
        {
            detail_->setToolTip(Text);
            setAccessibleDescription(Text);
            updateText();
        }
        void resizeEvent(QResizeEvent *) override { updateText(); }
        void paintEvent(QPaintEvent *) override
        {
            const auto &T = fm::style::themeColorsFor(this);
            QPainter P(this);
            P.fillRect(rect(), T[fm::style::Token::Surface]);
            P.fillRect(0, height() - 1, width(), 1, T[fm::style::Token::Line]);
        }

      private:
        void updateText()
        {
            for (auto L : {title_, detail_})
            {
                L->setText(L->fontMetrics().elidedText(L->toolTip(), Qt::ElideRight, L->width()));
            }
        }
        QLabel *title_, *detail_;
    };
    void VideoPlayerWidget::ShowFailure(const Failure &Error)
    {
        delay_.stop();
        opening_ = false;
        last_ = State::Failed;
        away_ = false;
        for (auto B : notices_)
            B->hide();
        QString Title, Reason, Recovery;
        switch (Error.kind_)
        {
        case FailureKind::Protected:
            Title = tr("보호된 영상이라 재생할 수 없습니다");
            Reason = tr("저작권 보호(DRM)가 걸린 파일입니다.");
            Recovery = tr("이 영상을 받은 서비스의 앱에서 재생하십시오.");
            break;
        case FailureKind::Incomplete:
            Title = tr("영상 정보를 찾지 못했습니다");
            Reason = tr("파일이 끝까지 저장되지 않은 것 같습니다.");
            Recovery = tr("내려받기나 복사가 끝났는지 확인하십시오.");
            break;
        case FailureKind::Unsupported:
            Title = tr("지원하지 않는 영상입니다");
            Reason = tr("이 영상의 코덱을 지원하지 않습니다.");
            Recovery = tr("다른 프로그램으로 열어 보십시오.");
            break;
        case FailureKind::Unreadable:
            Title = tr("영상 파일을 읽을 수 없습니다");
            Reason = tr("파일을 찾을 수 없거나 읽을 권한이 없습니다.");
            Recovery = tr("파일 위치와 권한을 확인하고 다시 시도하십시오.");
            break;
        case FailureKind::Crashed:
            Title = tr("재생기가 멈췄습니다");
            Reason = tr("영상을 재생하던 프로세스가 종료되었습니다.");
            Recovery = tr("다시 시도하면 보던 위치부터 엽니다.");
            break;
        case FailureKind::MissingFfmpeg:
            Title = tr("재생기를 시작할 수 없습니다");
            Reason = tr("FFmpeg 파일이 없거나 버전이 맞지 않습니다.");
            Recovery = tr("HyperCommander를 다시 설치하고 시도하십시오.");
            break;
        }
        auto Page = new QWidget;
        Page->setObjectName("video.failure");
        Page->setAccessibleName(Title);
        Page->setBackgroundRole(QPalette::Window);
        auto Rows = new QVBoxLayout(Page);
        Rows->setSizeConstraint(QLayout::SetMinAndMaxSize);
        Rows->setContentsMargins(32, 32, 32, 32);
        Rows->setSpacing(0);
        Rows->addStretch();
        Rows->addWidget(new StateMark(StateMark::Error));
        Rows->addSpacing(16);
        auto Heading = new QLabel(Title);
        Heading->setWordWrap(true);
        BindVideoFont(Heading, 16, QFont::DemiBold);
        Heading->setMinimumHeight(22);
        Rows->addWidget(Heading);
        Rows->addSpacing(4);
        auto Description = VideoSecondaryLabel(Reason + " " + Recovery);
        Description->setObjectName("video.reason");
        Description->setWordWrap(true);
        Description->setMinimumHeight(40);
        Rows->addWidget(Description);
        Rows->addSpacing(16);
        const bool Retry = Error.kind_ == FailureKind::Crashed || Error.kind_ == FailureKind::Incomplete ||
                           Error.kind_ == FailureKind::Unreadable;
        auto Actions = new QBoxLayout(QBoxLayout::LeftToRight);
        Actions->setSpacing(8);
        auto Add = [&](const QString &Id, const QString &Text) {
            auto B = new fm::ui::Button(Text);
            B->setObjectName("errorAction." + Id);
            BindVideoStyle(
                B, [B] { B->setMinimumWidth(QFontMetrics(QApplication::font()).horizontalAdvance(B->text()) + 34); });
            Actions->addWidget(B);
            return B;
        };
        if (Retry)
            connect(Add("retry", tr("다시 시도")), &QPushButton::clicked, session_, &IVideoSession::Retry);
        connect(Add("external", tr("기본 프로그램으로 열기")), &QPushButton::clicked, this,
                &VideoPlayerWidget::ExternalOpenRequested);
        if (!Retry)
            connect(Add("info", tr("파일 정보")), &QPushButton::clicked, this, &VideoPlayerWidget::FileInfoRequested);
        static_cast<fm::ui::Button *>(Actions->itemAt(0)->widget())->setRole(fm::ui::Button::Primary);
        Actions->addStretch();
        Rows->addLayout(Actions);
        Rows->addSpacing(16);
        auto Toggle = new QToolButton;
        Toggle->setAccessibleName(tr("세부 정보"));
        Toggle->setObjectName("video.details");
        Toggle->setCheckable(true);
        Toggle->setText(tr("세부 정보"));
        Toggle->setAutoRaise(true);
        Toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        Toggle->setText(QStringLiteral("▶ ") + tr("세부 정보"));
        Toggle->setFixedHeight(16);
        BindVideoStyle(Toggle, [Toggle] {
            Toggle->setFont(fm::style::pixelFont(QApplication::font(), 12));
            Toggle->setFixedWidth(Toggle->fontMetrics().horizontalAdvance(Toggle->text()) + 2);
            auto Ink = fm::style::themeColorsFor(Toggle)[fm::style::Token::AccentFg];
            Toggle->setStyleSheet(QString("QToolButton{border:0;background:transparent;color:%1;padding:0}QToolButton:"
                                          "focus{border:1px solid %1}")
                                      .arg(Ink.name()));
        });
        Rows->addWidget(Toggle, 0, Qt::AlignLeft);
        auto Details = new QLabel;
        Details->setTextFormat(Qt::PlainText);
        Details->setText(Error.detail_.isEmpty() ? Reason : Error.detail_);
        Details->setWordWrap(true);
        Details->setContentsMargins(0, 8, 0, 0);
        Details->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        Details->hide();
        Rows->addWidget(Details);
        connect(Toggle, &QToolButton::toggled, Details, [Details, Toggle](bool Open) {
            Toggle->setText((Open ? QStringLiteral("▼ ") : QStringLiteral("▶ ")) + Toggle->accessibleName());
            Details->setVisible(Open);
        });
        Rows->addStretch();
        error_->setWidget(Page);
        Page->show();
        updatePage();
    }
    // 빠른 보기에서 재생기를 교체하거나 전체 화면으로 전환해도 닫은 알림은 원래 창에 기억한다.
    QWidget *VideoPlayerWidget::noticeWindow() const
    {
        return mode_ == Mode::Full && parentWidget() ? parentWidget()->window() : window();
    }
    // 이름 뒤에 올 목적격 조사(을/를)를 고른다. 로마자와 숫자는 한국어로 읽는 소리를 따른다.
    bool EndsWithConsonant(const QString &Name)
    {
        if (Name.isEmpty())
            return false;
        const auto Last = Name.back().toUpper();
        if (Last >= QChar(0xAC00) && Last <= QChar(0xD7A3))
            return (Last.unicode() - 0xAC00) % 28 != 0;
        return QStringLiteral("013678LMNR").contains(Last);
    }
    static const char *DismissedKey(NoticeKind Kind)
    {
        return Kind == NoticeKind::Cpu ? "video.cpuDismissed" : "video.noAudioDismissed";
    }
    void VideoPlayerWidget::ShowNotice(const Notice &N)
    {
        if (N.kind_ == NoticeKind::Network)
        {
            layer_->dim_ = N.active_;
            placeOverlay();
            setNotice(N);
        }
        else if (N.active_)
            playbackNotices_.insert(N.kind_, N);
        else
        {
            playbackNotices_.remove(N.kind_);
            noticeWindow()->setProperty(DismissedKey(N.kind_), {});
            setNotice(N);
        }
        updatePage();
    }
    void VideoPlayerWidget::updatePlaybackNotices()
    {
        if (!session_ || playbackNotices_.isEmpty())
            return;
        const auto &S = session_->Snapshot();
        const auto &M = session_->Info();
        // 디코더 알림이 새 파일의 미디어 정보보다 먼저 올 수 있다.
        const bool Ready =
            !away_ && !full_ && last_ != State::Idle && last_ != State::Opening && last_ != State::Failed;
        for (auto N : std::as_const(playbackNotices_))
        {
            const bool Relevant =
                N.kind_ == NoticeKind::Cpu
                    ? qint64(M.size_.width()) * M.size_.height() > 1920 * 1088
                    : S.state_ == State::Playing && !S.muted_ && S.volume_ > 0 && S.audio_ >= 0 && !M.audio_.isEmpty();
            N.active_ = Ready && Relevant && !noticeWindow()->property(DismissedKey(N.kind_)).toBool();
            setNotice(N);
        }
    }
    void VideoPlayerWidget::setNotice(const Notice &N)
    {
        auto B = static_cast<VideoNotice *>(notices_.value(N.kind_));
        if (!N.active_)
        {
            if (B)
                B->hide();
            return;
        }
        if (!B)
        {
            B = new VideoNotice(N.kind_, session_);
            notices_[N.kind_] = B;
            connect(B->findChild<QAbstractButton *>("video.noticeClose"), &QAbstractButton::clicked, this,
                    [this, Kind = N.kind_] {
                        if (Kind != NoticeKind::Network)
                            noticeWindow()->setProperty(DismissedKey(Kind), true);
                        updatePage();
                    });
            layout_->insertWidget(0, B);
        }
        switch (N.kind_)
        {
        case NoticeKind::Network:
            B->SetText(tr("%1과 연결이 끊겼습니다").arg(N.detail_.isEmpty() ? tr("네트워크 폴더") : N.detail_));
            B->SetDetail(tr("%1초 뒤 다시 연결합니다 · %2번 중 %3번째").arg(N.seconds_).arg(N.total_).arg(N.attempt_));
            break;
        case NoticeKind::Cpu:
            B->SetText(tr("이 영상은 CPU로 재생합니다"));
            if (N.detail_.isEmpty())
            {
                const auto &M = session_->Info();
                const auto Within = [](int Value, int Least) { return Value >= Least && Value < Least * 2; };
                const bool Uhd = Within(M.size_.width(), 3840) || Within(M.size_.height(), 2160);
                const auto Text = EndsWithConsonant(M.codec_)
                                      ? Uhd ? tr("그래픽 카드가 %1을 지원하지 않아 4K는 끊길 수 있습니다.")
                                            : tr("그래픽 카드가 %1을 지원하지 않아 끊길 수 있습니다.")
                                      : Uhd ? tr("그래픽 카드가 %1를 지원하지 않아 4K는 끊길 수 있습니다.")
                                            : tr("그래픽 카드가 %1를 지원하지 않아 끊길 수 있습니다.");
                B->SetDetail(Text.arg(M.codec_));
            }
            else
                B->SetDetail(N.detail_);
            break;
        case NoticeKind::NoAudio:
            B->SetText(tr("소리 없이 재생하고 있습니다"));
            B->SetDetail(tr("출력 장치를 연결하면 소리가 바로 나옵니다."));
            break;
        }
        B->show();
    }
} // namespace hc::video
