#include "stdafx.h"
#include "videoPlayerWidget.hpp"

/// 모듈
#include "subtitleDialog.hpp"
#include "videoControls.hpp"
#include "videoSurface.hpp"
#include "videoTimeline.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    void VideoPlayerWidget::SetKeys(const VideoKeys &Overrides)
    {
        keys_.clear();
        for (auto &C : VideoCommands())
            keys_.insert(C.id_, Overrides.value(C.id_, C.key_));
        if (full_)
            full_->SetKeys(Overrides);
    }
    QString VideoPlayerWidget::commandFor(QKeyEvent *K) const
    {
        auto Mods = K->modifiers() & ~Qt::KeypadModifier;
        int Code = K->key();
        if (Code == Qt::Key_Tab || Code == Qt::Key_Backtab ||
            (Mods.testFlag(Qt::ControlModifier) && Mods.testFlag(Qt::AltModifier)))
            return {};
        if (Mods == Qt::ShiftModifier)
        {
            if (Code == Qt::Key_Less)
                Code = Qt::Key_Comma;
            if (Code == Qt::Key_Greater)
                Code = Qt::Key_Period;
        }
        if (Code == Qt::Key_Enter)
            Code = Qt::Key_Return;
        auto Id = keys_.key(QKeySequence(QKeyCombination(Mods, Qt::Key(Code))));
        if (Id == "hc.video.escape" && mode_ != Mode::Full && mode_ != Mode::Pip)
            return {};
        return Id;
    }
    bool VideoPlayerWidget::event(QEvent *E)
    {
        if (E->type() == QEvent::FocusIn)
            emit FocusEntered();
        if (E->type() == QEvent::FocusIn || E->type() == QEvent::FocusOut)
            bar_->update();
        if (E->type() == QEvent::ShortcutOverride || E->type() == QEvent::KeyPress)
        {
            auto Key = static_cast<QKeyEvent *>(E);
            auto Id = commandFor(Key);
            if (Id.isEmpty() && !away_ && mode_ != Mode::Pip && Key->key() == Qt::Key_F10 &&
                Key->modifiers() == Qt::ShiftModifier)
            {
                E->accept();
                if (E->type() == QEvent::KeyPress)
                {
                    reveal();
                    popup(Menu::More, buttons_["more"]);
                }
                return true;
            }
            if (!Id.isEmpty() && !away_ && session_)
            {
                if (E->type() == QEvent::ShortcutOverride)
                {
                    E->accept();
                    return true;
                }
                if (Execute(Id))
                {
                    E->accept();
                    return true;
                }
            }
            else if (E->type() == QEvent::KeyPress &&
                     (mode_ == Mode::Full || Key->key() == Qt::Key_Tab || Key->key() == Qt::Key_Backtab ||
                      (Key->modifiers().testFlag(Qt::AltModifier) && Key->modifiers().testFlag(Qt::ControlModifier))))
            {
                Key->ignore();
                if (Key->key() != Qt::Key_Alt && Key->key() != Qt::Key_Control && Key->key() != Qt::Key_Shift)
                    emit KeyForwarded(Key->keyCombination());
                return false;
            }
        }
        return QWidget::event(E);
    }
    bool VideoPlayerWidget::eventFilter(QObject *O, QEvent *E)
    {
        if (!isVisible() || !session_ || full_)
            return false;
        auto Type = E->type();
        if (O == bar_ && Type == QEvent::Paint && mode_ != Mode::Pip)
        {
            QPainter P(bar_);
            if (mode_ != Mode::Full)
            {
                P.setPen(palette().color(QPalette::Mid));
                P.drawLine(0, 0, width(), 0);
            }
            if (const auto *Back = buttons_["back10"]; Back->isVisible())
            {
                // Use one stroke. The old opaque 1-DIP child clipped a second
                // stroke on the bar at fractional scales, leaving only its tips.
                const auto Gap = mode_ == Mode::Full ? 13 : 8;
                const auto Transform = P.deviceTransform();
                const auto Start = Transform.map(QPointF(Back->x() - Gap, Back->y() + (Back->height() - 16) / 2)).toPoint();
                const auto Scale = bar_->devicePixelRatioF();
                const QRectF Stroke(Start, QSizeF(qMax(1, qRound(Scale)), qRound(16 * Scale)));
                P.fillRect(Transform.inverted().mapRect(Stroke), fm::style::themeColorsFor(bar_)[fm::style::Token::Line]);
            }
            if (hasFocus() && testAttribute(Qt::WA_KeyboardFocusChange))
            {
                P.setPen(QPen(palette().color(QPalette::Highlight), 2));
                P.drawRect(bar_->rect().adjusted(1, 1, -1, -1));
            }
        }
        if (Type == QEvent::Move || Type == QEvent::Resize || Type == QEvent::WindowStateChange ||
            Type == QEvent::DevicePixelRatioChange)
        {
            auto W = qobject_cast<QWidget *>(O);
            if (W && (W == this || W == surface_ || W == page_ || W->isAncestorOf(this)))
            {
                if (Type == QEvent::WindowStateChange)
                    surface_->Refresh();
                if (W == surface_ && Type == QEvent::Resize)
                    arrange();
                placeOverlay();
            }
        }
        if (O == surface_ || O == bar_ || O == layer_ || O == timeline_ || O == volume_ || (O->parent() == bar_))
        {
            if (Type == QEvent::MouseMove || (Type == QEvent::Enter && mode_ == Mode::Pip))
                reveal();
            if (Type == QEvent::MouseButtonPress)
            {
                setFocus(Qt::MouseFocusReason);
                if (O == surface_ || O == layer_)
                {
                    auto M = static_cast<QMouseEvent *>(E);
                    if (M->button() == Qt::LeftButton && mode_ != Mode::Pip)
                        click_.start(QApplication::doubleClickInterval());
                    if (M->button() == Qt::RightButton && mode_ != Mode::Pip)
                        popup(Menu::More, buttons_["more"]);
                }
            }
            if (Type == QEvent::MouseButtonDblClick && (O == surface_ || O == layer_) &&
                static_cast<QMouseEvent *>(E)->button() == Qt::LeftButton)
            {
                click_.stop();
                if (mode_ == Mode::Pip)
                    Execute("hc.video.pip");
                else
                    ToggleFullscreen();
                return true;
            }
            if (Type == QEvent::Wheel)
            {
                wheelEvent(static_cast<QWheelEvent *>(E));
                return E->isAccepted();
            }
        }
        return false;
    }
    void VideoPlayerWidget::wheelEvent(QWheelEvent *E)
    {
        if (session_ && E->angleDelta().y())
        {
            setVolume(session_->Snapshot().volume_ + (E->angleDelta().y() > 0 ? 5 : -5));
            E->accept();
        }
        else
            E->ignore();
    }
    static QString SubtitlePath(const QMimeData *Mime)
    {
        auto Urls = Mime->urls();
        if (Urls.size() != 1 || !Urls[0].isLocalFile())
            return {};
        auto Path = Urls[0].toLocalFile();
        static const QStringList Extensions = {"srt", "smi", "ass", "ssa", "vtt", "idx", "sub"};
        return Extensions.contains(QFileInfo(Path).suffix().toLower()) ? Path : QString();
    }
    void VideoPlayerWidget::dragEnterEvent(QDragEnterEvent *E)
    {
        if (!away_ && !SubtitlePath(E->mimeData()).isEmpty())
            E->acceptProposedAction();
    }
    void VideoPlayerWidget::dropEvent(QDropEvent *E)
    {
        auto Path = SubtitlePath(E->mimeData());
        if (session_ && !away_ && !Path.isEmpty())
        {
            session_->AddSubtitleFile(Path);
            E->acceptProposedAction();
        }
    }
    void VideoPlayerWidget::ToggleFullscreen()
    {
        if (!session_ || away_ || mode_ == Mode::Pip)
            return;
        if (mode_ == Mode::Full)
        {
            close();
            return;
        }
        if (full_)
        {
            full_->close();
            return;
        }
        auto Full = new VideoPlayerWidget(session_, Mode::Full, this);
        full_ = Full;
        Full->setAttribute(Qt::WA_DeleteOnClose);
        Full->SetConversionAvailable(conversionAvailable_);
        Full->SetFileStepEnabled(fileStepEnabled_);
        Full->SetSettings(settings_);
        Full->SetKeys(keys_);
        Full->SetMedia(title_, network_);
        connect(Full, &VideoPlayerWidget::FullscreenChanged, this, [this](bool Active) {
            if (!Active)
                leaveFull();
        });
        connect(Full, &VideoPlayerWidget::PipRequested, this, [this] {
            leaveFull();
            emit PipRequested();
        });
        connect(Full, &VideoPlayerWidget::SubtitleChanged, this, [this](QJsonObject J) {
            settings_["subtitle"] = SubtitleDialog::Merged(settings_.value("subtitle").toObject(), J);
            emit SubtitleChanged(J);
        });
        connect(Full, &VideoPlayerWidget::AudioDeviceChanged, this, [this](const QString &Id) {
            settings_["audioDevice"] = Id;
            emit AudioDeviceChanged(Id);
        });
        connect(Full, &VideoPlayerWidget::EndActionChanged, this, [this, Full](EndAction A) {
            settings_["atEnd"] = Full->settings_["atEnd"];
            emit EndActionChanged(A);
        });
        connect(Full, &VideoPlayerWidget::FileStepRequested, this, &VideoPlayerWidget::FileStepRequested);
        connect(Full, &VideoPlayerWidget::ViewerRequested, this, &VideoPlayerWidget::ViewerRequested);
        connect(Full, &VideoPlayerWidget::ConvertRequested, this, &VideoPlayerWidget::ConvertRequested);
        connect(Full, &VideoPlayerWidget::ExternalOpenRequested, this, &VideoPlayerWidget::ExternalOpenRequested);
        connect(Full, &VideoPlayerWidget::FileInfoRequested, this, &VideoPlayerWidget::FileInfoRequested);
        connect(Full, &VideoPlayerWidget::OpenCancelled, this, &VideoPlayerWidget::OpenCancelled);
        connect(Full, &VideoPlayerWidget::KeyForwarded, this, &VideoPlayerWidget::KeyForwarded);
        updatePage();
        session_->SetPlace(Place::Fullscreen);
        auto Target = QGuiApplication::screenAt(mapToGlobal(rect().center()));
        if (!Target)
            Target = screen();
        Full->setScreen(Target);
        Full->setGeometry(Target->geometry());
        Full->showFullScreen();
        Full->setFocus();
        emit FullscreenChanged(true);
    }
    void VideoPlayerWidget::leaveFull()
    {
        if (!full_)
            return;
        auto F = full_.data();
        full_ = nullptr;
        F->surface_->SetActive(false);
        F->hide();
        F->deleteLater();
        if (session_)
            session_->SetPlace(mode_ == Mode::Panel ? Place::Panel : Place::Viewer);
        updatePage();
        setFocus();
        emit FullscreenChanged(false);
    }
    void VideoPlayerWidget::closeEvent(QCloseEvent *E)
    {
        surface_->SetActive(false);
        layer_->hide();
        QWidget::closeEvent(E);
        if (mode_ == Mode::Full)
            emit FullscreenChanged(false);
        if (mode_ == Mode::Pip)
        {
            if (session_)
                session_->ReleaseFile();
            emit ClosePipRequested();
        }
    }
    void VideoPlayerWidget::setVolume(int Level)
    {
        if (!session_)
            return;
        Level = qBound(0, Level, 200);
        session_->SetVolume(Level);
        if (session_->Snapshot().muted_)
            session_->SetMuted(false);
        ShowOsd(tr("음량 %1%").arg(Level));
    }
    void VideoPlayerWidget::capture(bool Copy)
    {
        copy_ = Copy;
        sceneName_ = SceneFileName(title_, session_->Snapshot().positionMs_);
        session_->CaptureScene(true, sceneToken_ = NextImageToken());
    }
    bool VideoPlayerWidget::Execute(const QString &CommandId)
    {
        if (full_)
            return full_->Execute(CommandId);
        if (!session_ || away_ || !CommandId.startsWith("hc.video."))
            return false;
        const auto Id = CommandId.mid(9);
        auto &S = session_->Snapshot();
        auto &M = session_->Info();
        if (Id == "escape")
        {
            if (mode_ != Mode::Pip && mode_ != Mode::Full)
                return false;
            close();
        }
        else if (Id == "fullscreen" || Id == "fullscreenAlt")
            ToggleFullscreen();
        else if (Id == "pip")
        {
            if (mode_ == Mode::Pip)
            {
                if (ownerAlive_)
                    emit ReturnRequested();
                else
                    emit ViewerRequested();
            }
            else
                emit PipRequested();
        }
        else if (Id == "previous" || Id == "next")
        {
            if (!fileStepEnabled_)
                return false;
            emit FileStepRequested(Id == "next" ? 1 : -1);
        }
        else if (Id == "start")
            session_->SeekTo(0);
        else if (Id == "playPause")
            session_->Toggle();
        else if (Id == "seekBack" || Id == "seekForward" || Id == "seekBack30" || Id == "seekForward30")
        {
            int Step = Id.endsWith("30") ? 30 : qBound(1, settings_["stepSeconds"].toInt(5), 3600);
            int Sign = Id.startsWith("seekBack") ? -1 : 1;
            session_->SeekBy(Sign * Step * 1000);
            ShowOsd(tr("%1%2초").arg(Sign > 0 ? "+" : "−").arg(Step));
        }
        else if (Id == "previousFrame" || Id == "nextFrame")
        {
            if (S.state_ == State::Ready || S.state_ == State::Paused || S.state_ == State::Ended)
                session_->StepFrame(Id == "nextFrame" ? 1 : -1);
        }
        else if (Id == "volumeUp" || Id == "volumeDown")
            setVolume(S.volume_ + (Id == "volumeUp" ? 5 : -5));
        else if (Id == "mute")
        {
            session_->SetMuted(!S.muted_);
            ShowOsd(S.muted_ ? tr("소리 켜기") : tr("음소거"));
        }
        else if (Id == "previousChapter" || Id == "nextChapter")
        {
            int I = CurrentChapter(M, S.positionMs_) + (Id == "nextChapter" ? 1 : -1);
            if (I >= 0 && I < M.chapters_.size())
            {
                session_->SeekTo(M.chapters_[I].startMs_);
                ShowOsd(M.chapters_[I].title_);
            }
        }
        else if (Id == "subtitle")
        {
            QList<SubtitleTrack> Tracks = M.subtitles_;
            std::stable_sort(Tracks.begin(), Tracks.end(),
                             [](const auto &A, const auto &B) { return A.source_ < B.source_; });
            int Index = 0;
            for (int I = 0; I < Tracks.size(); ++I)
                if (Tracks[I].id_ == S.subtitle_)
                    Index = I + 1;
            bool Off = Index == Tracks.size();
            session_->SelectSubtitle(Off ? -1 : Tracks[Index].id_);
            ShowOsd(tr("자막: %1").arg(Off ? tr("끔") : TrackName(Tracks[Index])));
        }
        else if (Id == "audio")
        {
            if (!M.audio_.isEmpty())
            {
                int Index = 0;
                for (int I = 0; I < M.audio_.size(); ++I)
                    if (M.audio_[I].id_ == S.audio_)
                        Index = (I + 1) % M.audio_.size();
                session_->SelectAudio(M.audio_[Index].id_);
                ShowOsd(tr("오디오: %1").arg(TrackName(M.audio_[Index])));
            }
        }
        else if (Id == "subtitleEarlier" || Id == "subtitleLater")
        {
            auto Delay = qBound(-MaxTimeMs, S.subtitleDelayMs_ + (Id == "subtitleEarlier" ? -500 : 500), MaxTimeMs);
            session_->SetSubtitleDelay(Delay);
            ShowOsd(tr("자막 싱크 %1초").arg(Delay / 1000., 0, 'f', 1));
        }
        else if (Id == "normal" || Id == "slower" || Id == "faster")
        {
            double Rate = Id == "normal" ? 1. : qBound(.5, S.rate_ + (Id == "faster" ? .25 : -.25), 2.);
            session_->SetRate(Rate);
            ShowOsd(RateText(Rate));
        }
        else if (Id == "loop")
        {
            if (S.loopB_ >= 0)
            {
                session_->SetLoop();
                ShowOsd(tr("구간 반복 해제"));
            }
            else if (S.loopA_ < 0 || S.positionMs_ <= S.loopA_)
            {
                session_->SetLoop(S.positionMs_);
                ShowOsd("A  " + VideoTime(S.positionMs_));
            }
            else
            {
                session_->SetLoop(S.loopA_, S.positionMs_);
                ShowOsd("A–B  " + VideoTime(S.loopA_) + " – " + VideoTime(S.positionMs_));
            }
        }
        else if (Id == "save" || Id == "copy")
            capture(Id == "copy");
        else if (Id == "info")
            showInfo();
        else
            return false;
        return true;
    }
} // namespace hc::video
