#include "stdafx.h"
#include "bookReader.hpp"

/// 고유 라이브러리
#include "bookColors.hpp"
#include "bookShortcuts.hpp"
#include "documentViewPane.hpp"
#include "epubProcessView.hpp"
#include "imageReadingView.hpp"
#include "pdf/QPDFView.h"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QAbstractButton>
#include <QKeyEvent>
#include <QScrollArea>
#include <QWheelEvent>
#include <QPainter>
#include <QScopedValueRollback>
#include <QScrollBar>

namespace hc::document
{
    using namespace book;

    BookReader::BookReader(DocumentViewPane* Pane) : QObject(Pane), pane_(Pane)
    {
        refresh_.setSingleShot(true);
        connect(&refresh_, &QTimer::timeout, this, &BookReader::updateState);
        connect(pane_, &DocumentViewPane::ViewStateChanged, this, [this] {
            if (!changing_) refresh_.start(0);
        });
        if (auto* View = pane_->reading_) {
            View->SetLibraryBack([this] { return DismissEnd(); });
            connect(View, &ImageReadingView::LibraryStep, this, &BookReader::externalStep);
            connect(View, &ImageReadingView::LibraryEndRequested, this, &BookReader::TurnEnd);
            connect(View, &ImageReadingView::LibraryDirection, this, [this](bool Enabled) {
                rtl_ = Enabled;
                push(DirectionAction, {{Rtl, Enabled}});
            });
        }
    }

    BookReader::~BookReader()
    {
        if (pane_->reading_) pane_->reading_->SetLibraryBack({});
        delete top_;
        delete bottom_;
        delete card_;
    }

    bool BookReader::Configure(const QJsonObject& Config)
    {
        const bool Same = Matches(session_.Config(), Config);
        if (!session_.Configure(Config)) return false;
        QScopedValueRollback Guard(changing_, true);
        rating_ = qBound(0, Config[Rating].toInt(), 5);
        if (!Same) {
            clearCard();
            kind_ = Config[Kind].toString();
            rtl_ = Config[Rtl].toBool(true);
            state_ = {};
            error_.clear();
            restoring_ = true;
            locateSerial_ = -1;
            transientRequested_ = false;
            autoStepped_ = atEnd_ = finished_ = partial_ = damaged_ = false;
            if (auto* Reader = pane_->reading_) {
                Reader->setProperty("hc.book.episodic", kind_ == "webtoon" && Config[Episodic].toBool());
                Reader->setProperty("hc.book.preview", Config[book::Preview].toBool());
                const auto Source = Reader->Book();
                readable_ = int(Source->pages_.size());
                if (Config[ReadablePages].toInt() > 0) readable_ = qMin(readable_, Config[ReadablePages].toInt());
                damaged_ = readable_ > 0 && (Source->listingWarning_ == "image-recovery-partial-directory"
                    || readable_ < Source->pages_.size() || (Config[ReadablePages].toInt() > 0
                        && readable_ < Config[Position].toObject()[PageCount].toInt()));
                partial_ = damaged_;
            }
            build();
            if (damaged_) {
                pane_->reading_->BindLibrary(rtl_, kind_ == "webtoon", {}, Config[PrivateReading].toBool(), readable_);
                showDamage();
            }
            else restore();
        } else if (card_ && finished_) showEnd();
        updateState();
        return true;
    }

    bool BookReader::webtoon() const
    {
        return pane_->reading_ && pane_->reading_->State()["mode"].toInt() == ImageReadingView::Webtoon;
    }

    bool BookReader::privateReading() const
    {
        return session_.Config()[PrivateReading].toBool() || qApp->property("privateReading").toBool()
            || (pane_->reading_ && pane_->reading_->State()["private"].toBool())
            || (pane_->epub_ && PrivateEpub(pane_->epub_->ViewState()));
    }

    void BookReader::restore()
    {
        const auto& Config = session_.Config();
        const bool Temporary = Config[book::Preview].toBool() && !Config[PrivateReading].toBool() &&
            !qApp->property("privateReading").toBool();
        const auto Start = privateReading() && !Temporary ? QJsonObject{} : Config[Position].toObject();
        if (auto* Reader = pane_->reading_) {
            Reader->BindLibrary(rtl_, kind_ == "webtoon", Config[Position].toObject(), Config[PrivateReading].toBool(),
                partial_ ? readable_ : 0);
        } else if (auto* Pdf = pane_->pdf_) {
            Pdf->setViewMode(QPDFView::ContinuousScroll);
            Pdf->setZoomMode(QPDFView::FitWidth);
            if (Pdf->totalPageCount() > 0) Pdf->goToPage(qBound(0, Start[Page].toInt(), Pdf->totalPageCount() - 1));
        } else if (auto* Epub = pane_->epub_) {
            const auto State = Epub->ViewState();
            if (State["status"] == "error") { restoring_ = false; error_ = "book-renderer"; return; }
            if ((privateReading() || Config[book::Preview].toBool()) && !State["annotationsTransient"].toBool() && State["status"] == "ready") {
                // 독서창의 임시 주석 모드는 종료 때도 위치와 책갈피를 파일에 쓰지 않는다.
                if (!transientRequested_ && Epub->ReaderAction("annotations-transient", true)) transientRequested_ = true;
                return;
            }
            if (!StableEpub(State)) return;
            const auto Cfi = Start[Locator].toString();
            const auto Action = State["readerAction"].toObject();
            if (locateSerial_ >= 0) {
                if (Action["serial"].toInteger() <= locateSerial_ || Action["busy"].toBool()) return;
                if (Action.contains("error")) error_ = "book-locate";
                else if (!Action["located"].toBool()) return;
            } else if (!Cfi.isEmpty() && State[Locator] != Cfi) {
                if (!Epub->ReaderAction("locate", Cfi)) { error_ = "book-locate"; }
                else { locateSerial_ = Action["serial"].toInteger(); return; }
            } else if (Cfi.isEmpty() && (State["chapterIndex"].toInt() > 0 || State["chapterPage"].toInt() > 1)
                       && Epub->ReaderAction("chapter", 0)) {
                locateSerial_ = Action["serial"].toInteger();
                return;
            }
        }
        restoring_ = false;
    }

    void BookReader::updateState()
    {
        QScopedValueRollback Guard(changing_, true);
        if (pane_->epub_) {
            const auto Keys = session_.Config()[HostShortcuts].toObject();
            if (Keys != epubShortcuts_ && pane_->epub_->ReaderAction("book-shortcuts", Keys)) epubShortcuts_ = Keys;
        }
        if (restoring_ && !damaged_) restore();
        const bool Private = privateReading();
        QJsonObject Place;
        QString Failure = error_;
        bool End = false;
        if (damaged_) Failure = "image-recovery-partial-directory";
        else if (!restoring_ && Failure.isEmpty()) {
            if (auto* Reader = pane_->reading_) {
                const auto Reading = Reader->State();
                Failure = Reading["pageError"].toString();
                if (!Reading["error"].toString().isEmpty() && Failure.isEmpty()) Failure = "book-read";
                const int Index = Reading[Page].toInt(), Count = Reading[PageCount].toInt();
                if (Reader->LibraryReady() && Index >= 0 && Index < Count) {
                    const bool Strip = webtoon();
                    const int Last = Strip ? Index : Reading["presentedLastPage"].toInt();
                    const auto Offset = qBound(0., Reading[Relative].toDouble(), 1.);
                    End = Reader->LibraryEnd() && !partial_ && Reading["pageWarning"].toString().isEmpty();
                    const auto Ratio = Strip ? (Index + Offset) / Count : double(Last + 1) / Count;
                    Place = {{Page, Index}, {LastPage, Last}, {PageCount, Count}, {Part, Reading[Part]}, {Relative, Offset},
                        {PageId, Reader->Book()->pages_[Index].id_}, {PageName, Reading[PageName]}, {Progress, End ? 1. : qBound(0., Ratio, 1.)}};
                }
            } else if (auto* Pdf = pane_->pdf_) {
                const int Index = Pdf->currentPage(), Count = Pdf->totalPageCount();
                if (Index >= 0 && Index < Count && !Pdf->IsRendering() && Pdf->RenderCount() && Pdf->isVisible()) {
                    Place = {{Page, Index}, {PageCount, Count}, {Progress, double(Index + 1) / Count}};
                    End = Pdf->LastVisiblePage() == Count - 1;
                } else if (Pdf->isVisible()) refresh_.start(60);
            } else if (auto* Epub = pane_->epub_) {
                const auto State = Epub->ViewState();
                if (State["status"] == "error") Failure = "book-renderer";
                Place = EpubPosition(State);
                End = Place.value(Progress).toDouble() >= 1;
            }
        }
        const bool Stable = !Place.isEmpty() && Failure.isEmpty();
        atEnd_ = Stable && End;
        if (Stable && !End && finished_) {
            autoStepped_ = finished_ = false;
            DismissEnd();
        }
        state_ = {{Ready, Stable && !Private}, {PrivateReading, Private}, {Rtl, rtl_}};
        if (!Private && Stable) state_.insert(Position, Place);
        if (!Failure.isEmpty()) state_.insert(Error, Failure);
        if (atEnd_ && session_.Config()[FinishOnLastPage].toBool(true)) complete();
        updateControls();
        publish();
    }

    void BookReader::publish()
    {
        QScopedValueRollback Guard(changing_, true);
        state_.insert(Finished, finished_ && atEnd_ && !privateReading());
        emit pane_->ViewStateChanged();
    }

    QJsonObject BookReader::Snapshot()
    {
        if (!changing_ && (refresh_.isActive() || privateReading() != state_.value(PrivateReading).toBool())) {
            refresh_.stop();
            updateState();
        }
        return session_.Publish(state_);
    }

    void BookReader::push(QLatin1StringView Action, QJsonObject Value)
    {
        session_.Push(Action, std::move(Value));
        publish();
    }

    void BookReader::Acknowledge(const QJsonObject& Value)
    {
        if (session_.Acknowledge(Value)) publish();
    }

    bool BookReader::hasNext(int Direction) const
    {
        return !session_.Config()[Direction > 0 ? Next : Previous].toObject()[VolumeId].toString().isEmpty();
    }

    BookReader* BookReader::From(DocumentViewPane* Pane)
    {
        return Pane ? Pane->bookReader_ : nullptr;
    }

    bool BookReader::HostKey(QWidget* Focus, QKeyEvent* Key)
    {
        const auto& Config = session_.Config();
        if (Config[book::Preview].toBool() || primary_) return false;
        const auto Id = HostShortcut(Config[HostShortcuts].toObject(), Focus, *Key);
        if (Id.isEmpty()) return false;
        if (Key->type() == QEvent::KeyPress && !Key->isAutoRepeat()) push(HostAction, {{CommandId, Id}});
        return true;
    }

    bool BookReader::HostCommand(const QString& Id)
    {
        const auto& Config = session_.Config();
        if (!pane_->epub_ || primary_ || Config[book::Preview].toBool() || !Allows(Config[HostShortcuts].toObject(), Id)) return false;
        push(HostAction, {{CommandId, Id}});
        return true;
    }

    void BookReader::Step(int Delta)
    {
        if (damaged_ || (Delta != -1 && Delta != 1)) return;
        if (pane_->reading_) pane_->reading_->OpenVolume(Delta);
        else externalStep(Delta);
    }

    void BookReader::externalStep(int Delta)
    {
        if (!damaged_ && hasNext(Delta)) push(StepAction, {{Direction, Delta}});
    }

    void BookReader::complete()
    {
        if (finished_) return;
        finished_ = true;
        if (!privateReading()) push(EndAction);
    }

    bool BookReader::TurnEnd()
    {
        if (!changing_ && refresh_.isActive()) {
            refresh_.stop();
            updateState();
        }
        if (!atEnd_) return false;
        if (card_ || autoStepped_) return true;
        complete();
        if (!session_.Config()[AskNext].toBool(true) && hasNext(1)) {
            autoStepped_ = true;
            externalStep(1);
        } else showEnd();
        return true;
    }

    bool BookReader::DismissEnd()
    {
        if (!primary_) return false;
        clearCard();
        pane_->Focus();
        return true;
    }

    bool BookReader::cardInput(QObject* Target, QEvent* Event)
    {
        const auto Type = Event->type();
        if (Type != QEvent::KeyPress && Type != QEvent::ShortcutOverride && Type != QEvent::Wheel) return false;
        auto* Widget = qobject_cast<QWidget*>(Target);
        if (!Widget || !pane_->isAncestorOf(Widget) || QApplication::activePopupWidget()
            || QApplication::activeModalWidget()) return false;
        if (Type == QEvent::Wheel) {
            auto* Wheel = static_cast<QWheelEvent*>(Event);
            if (Wheel->modifiers() != Qt::NoModifier) return false;
            if ((Wheel->pixelDelta().isNull() ? Wheel->angleDelta() : Wheel->pixelDelta()).y() > 0) DismissEnd();
        } else {
            auto* Key = static_cast<QKeyEvent*>(Event);
            const bool Plain = Key->modifiers() == Qt::NoModifier || Key->modifiers() == Qt::KeypadModifier;
            const bool Enter = Plain && (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter);
            const int Back = rtl_ && pane_->reading_ && !shownWebtoon_ ? Qt::Key_Right : Qt::Key_Left;
            const bool Close = (Plain && (Key->key() == Qt::Key_Escape || Key->key() == Qt::Key_Backspace
                || Key->key() == Qt::Key_PageUp || Key->key() == Qt::Key_Up || Key->key() == Back))
                || (Key->key() == Qt::Key_Space && Key->modifiers() == Qt::ShiftModifier);
            if (!Close && !Enter) return false;
            if (Type == QEvent::KeyPress && !Key->isAutoRepeat()) {
                if (Close) DismissEnd();
                else {
                    auto* Button = qobject_cast<QAbstractButton*>(QApplication::focusWidget());
                    if (Button && card_ && card_->isAncestorOf(Button)) Button->click();
                    else primary_->click();
                }
            }
        }
        Event->accept();
        return true;
    }

    void BookReader::rate(int Value)
    {
        rating_ = Value == rating_ ? 0 : Value;
        updateControls();
        push(RateAction, {{Rating, rating_}});
    }

    void BookReader::SetFullscreen(bool On)
    {
        if (fullscreen_ == On) return;
        fullscreen_ = On;
        updateControls();
    }

    void BookReader::Arrange()
    {
        if (!card_) return;
        if (damaged_) card_->setGeometry(pane_->rect());
        else card_->move((pane_->width() - card_->width()) / 2,
            (pane_->height() - card_->height() + (top_->isHidden() ? 0 : 40) - (bottom_->isHidden() ? 0 : 48)) / 2);
    }

    bool BookReader::eventFilter(QObject* Target, QEvent* Event)
    {
        if (primary_ && cardInput(Target, Event)) return true;
        if (!primary_ && atEnd_ && pane_->pdf_ && Event->type() == QEvent::Wheel) {
            auto* Canvas = pane_->pdf_->findChild<QScrollArea*>("canvasScrollArea");
            auto* Wheel = static_cast<QWheelEvent*>(Event);
            if (Canvas && Target == Canvas->viewport() && Wheel->modifiers() == Qt::NoModifier
                && Canvas->verticalScrollBar()->value() == Canvas->verticalScrollBar()->maximum()
                && (Wheel->pixelDelta().isNull() ? Wheel->angleDelta() : Wheel->pixelDelta()).y() < 0 && TurnEnd()) {
                Event->accept();
                return true;
            }
        }
        if (Target == pane_->pdf_) {
            if (Event->type() == QEvent::Show || Event->type() == QEvent::Resize) refresh_.start(0);
            if (Event->type() == QEvent::Paint && pane_->pdf_->contentsMargins().top()) {
                QPainter Painter(pane_->pdf_);
                auto Shadow = fm::style::themeColorsFor(pane_->pdf_)[fm::style::Token::Shadow];
                const auto Page = pane_->pdf_->contentsRect();
                for (int Margin = 5; Margin > 0; --Margin) {
                    Shadow.setAlpha(5 * (6 - Margin));
                    Painter.fillRect(Page.adjusted(-Margin, -Margin, Margin, Margin), Shadow);
                }
            }
        }
        return QObject::eventFilter(Target, Event);
    }
}
