#include "stdafx.h"
#include "comicPopup.hpp"

/// 모듈
/// UIs
#include "HyperCommander/UIs/cmpPanel.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicMatch.hpp"
#include "comicPages.hpp"
#include "comicPanes.hpp"
#include "UniqueLibs/listingRows.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/InputPopup.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QLocale>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicPopup, "hc.comic.popup")

namespace hc::comic
{
    using namespace fm::ui;

    namespace
    {
        // The frame of the callout takes 11 pixels beside the 560 of the design.
        constexpr int Width = 570;
        constexpr QSize CoverSize{64, 92};
    }

    QList<Key> PopupKeys(const QStringList& Names)
    {
        QList<Key> Out;
        for (const auto& Name : Names) if (const auto Id = KeyFromName(Name); Id && !Out.contains(*Id)) Out << *Id;
        if (Out.isEmpty()) Out = {Key::Series, Key::Volume, Key::Count, Key::Creators, Key::Publisher, Key::Date, Key::Topics, Key::AgeRating};
        return Out;
    }

    ComicPopup::ComicPopup(std::shared_ptr<ComicSession> Session, CGridView* Grid, const QString& Path)
        : CalloutFrame(Grid), session_(std::move(Session)), grid_(Grid), path_(QDir::cleanPath(QDir::fromNativeSeparators(Path)))
    {
        setObjectName("comicPopup"); setAttribute(Qt::WA_DeleteOnClose);
        InputPopup::install(this);
        auto* Root = new QVBoxLayout(contentWidget()); Root->setContentsMargins(16, 16, 16, 16); Root->setSpacing(8);

        auto* Head = new QHBoxLayout; Head->setSpacing(16);
        cover_ = new QLabel; cover_->setObjectName("comicCover"); cover_->setFixedSize(CoverSize); cover_->setAlignment(Qt::AlignCenter);
        cover_->setAccessibleName(tr("표지"));
        Head->addWidget(cover_, 0, Qt::AlignTop);
        auto* About = new QVBoxLayout; About->setSpacing(4);
        title_ = new Label(QFileInfo(path_).fileName(), Label::Heading); title_->setObjectName("comicTitle"); title_->setElideMode(Qt::ElideMiddle);
        detail_ = new Label({}, Label::Meta); detail_->setObjectName("comicDetail"); detail_->setElideMode(Qt::ElideRight);
        places_ = MakePlaces(OpenPlace::Popup, contentWidget());
        About->addWidget(title_); About->addWidget(detail_); About->addSpacing(4); About->addWidget(places_, 0, Qt::AlignLeft); About->addStretch();
        Head->addLayout(About, 1);
        auto* Shut = new Button; Shut->setGlyph(glyph::Close); Shut->setCompact(true); Shut->setFixedSize(24, 24); Shut->setToolTip(tr("닫기")); Shut->setAccessibleName(tr("닫기"));
        Head->addWidget(Shut, 0, Qt::AlignTop);
        Root->addLayout(Head);

        finder_ = ComicFinder::Need(*session_);
        bar_ = new FinderBar(finder_); Root->addWidget(bar_);
        chips_ = new QWidget; chips_->setObjectName("comicGuess");
        chipRow_ = new QHBoxLayout(chips_); chipRow_->setContentsMargins(0, 0, 0, 0); chipRow_->setSpacing(4);
        Root->addWidget(chips_);
        results_ = new FinderResults(finder_, CandidateList::Look::Rows); Root->addWidget(results_);
        notice_ = new ComicNotice; notice_->hide();
        Root->addWidget(notice_);

        form_ = new ComicForm(session_.get());
        form_->SetRows(PopupKeys());
        scroll_ = new QScrollArea; scroll_->setFrameShape(QFrame::NoFrame); scroll_->setWidgetResizable(true); scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll_->setFocusPolicy(Qt::NoFocus); scroll_->setWidget(form_); scroll_->viewport()->setAutoFillBackground(false); form_->setAutoFillBackground(false);
        Root->addWidget(scroll_, 1);

        hint_ = new Label({}, Label::Minor); hint_->setObjectName("comicHint"); hint_->setWordWrap(true);
        Root->addWidget(hint_);
        auto* Foot = new QHBoxLayout; Foot->setSpacing(8);
        ordinal_ = new Label({}, Label::Meta); ordinal_->setObjectName("comicOrdinal");
        close_ = new Button(tr("닫기")); close_->setObjectName("comicClose");
        save_ = new Button; save_->setObjectName("comicSave"); save_->setRole(Button::Primary);
        for (auto* Item : {close_, save_}) Item->setMinimumHeight(32);
        Foot->addWidget(ordinal_, 1); Foot->addWidget(close_); Foot->addWidget(save_);
        Root->addLayout(Foot);

        connect(Shut, &Button::clicked, this, &QWidget::close);
        connect(close_, &Button::clicked, this, &QWidget::close);
        connect(save_, &Button::clicked, this, [this] { save(0); });
        messages_ = new BookNotice(session_.get(), notice_);
        connect(messages_, &BookNotice::saveRequested, this, [this] { save(0); });
        connect(messages_, &BookNotice::xmlRequested, this, &ComicPopup::xmlRequested);
        connect(messages_, &BookNotice::passwordRequested, this, &ComicPopup::askPassword);
        connect(messages_, &BookNotice::continued, form_, &ComicForm::FocusFirst);
        connect(places_, &SegmentedControl::currentIndexChanged, this, [this](int At) { if (At > 0) { form_->Commit(); emit placeRequested(OpenPlace(At)); } });
        connect(form_, &ComicForm::validity, this, [this](const QString& Text) { message(Text, !Text.isEmpty()); });
        connect(results_, &FinderResults::manual, form_, &ComicForm::FocusFirst);
        connect(results_, &FinderResults::settingsRequested, this, &ComicPopup::settingsRequested);
        // The session tells the finder first, and the finder tells this form.
        connect(finder_, &ComicFinder::changed, this, &ComicPopup::refresh);
        connect(session_.get(), &ComicSession::saved, this, &ComicPopup::saved);
        // The list shows the temporary file of a save for a moment. Count again when it is current.
        connect(Grid->BaseModel(), &CFsModelT::sigRefreshCompleted, this, &ComicPopup::updateOrdinal);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this] { QTimer::singleShot(0, this, [this] { fit(); }); });
        message({}, false);
        updateOrdinal();
        session_->Select({path_});
        refresh();
        Place();
    }

    void ComicPopup::message(const QString& Text, bool Bad)
    {
        const auto& Settings = session_->Settings();
        hint_->setText(!Text.isEmpty() ? Text : Settings.closeOnEnter_ ? tr("Enter 저장(검색 칸에서는 찾기) · Ctrl+Enter 저장 후 다음 · Esc 닫기")
            : tr("Enter 저장(검색 칸에서는 찾기) · Ctrl+Enter 저장 후 다음 · Esc 닫기 · 저장해도 닫지 않음"));
        hint_->setTone(Bad ? Label::Danger : Label::Muted);
    }

    void ComicPopup::refresh()
    {
        const auto* Book = book();
        if (!Book) return;
        const bool Ready = Book->Ready(), Saving = session_->Saving();
        detail_->setText(Describe(*Book)); detail_->setToolTip(detail_->text());
        if (Ready && coverOf_ != path_) readCover();

        // What the name tells, until the file has values of its own.
        while (auto* Item = chipRow_->takeAt(0)) { if (Item->widget()) { Item->widget()->hide(); Item->widget()->deleteLater(); } delete Item; }
        const auto& Name = Book->name_;
        const bool Guess = Ready && !Book->book_.HasInfo() && Book->book_.sidecar_.isEmpty();
        if (Guess) {
            auto* Lead = new Label(tr("이름에서 추정"), Label::Meta); chipRow_->addWidget(Lead); chipRow_->addSpacing(4);
            const auto From = [](bool Folder) { return Folder ? tr(" (폴더)") : QString{}; };
            if (Name.title_.isEmpty()) chipRow_->addWidget(MakeChip(tr("제목 없음"), chips_), 0);
            else chipRow_->addWidget(MakeChip(tr("제목 %1").arg(Name.title_) + From(Name.titleFromFolder_), chips_));
            chipRow_->addWidget(MakeChip(Name.authors_.isEmpty() ? tr("작가 없음") : tr("작가 %1").arg(Name.authors_.join(QStringLiteral(", "))) + From(Name.authorsFromFolder_), chips_));
            const bool Chapter = Name.unit_ == BookName::Unit::Chapter;
            if (Name.volume_) chipRow_->addWidget(MakeChip(tr("%1권").arg(*Name.volume_), chips_));
            if (!Name.number_.isEmpty()) chipRow_->addWidget(MakeChip((Chapter || !Name.unmarked_ ? tr("%1화") : tr("번호 %1")).arg(Name.number_), chips_));
            chipRow_->addStretch();
        }
        chips_->setVisible(Guess);

        const auto Which = messages_->Refresh();
        scroll_->setVisible(Which != BookNotice::Now::Failed && Which != BookNotice::Now::Damaged);
        hint_->setVisible(scroll_->isVisibleTo(this));
        bar_->setVisible(scroll_->isVisibleTo(this)); if (!scroll_->isVisibleTo(this)) results_->hide();

        save_->setText(SaveCaption(*session_));
        save_->setEnabled(Ready && !Saving && !session_->Pending().isEmpty() && session_->Valid({path_}) && !finder_->Undecided());
        places_->setEnabled(!Saving);
        const auto Count = Ready && Book->book_.HasInfo() ? Book->ChangeCount() : 0;
        ordinal_->setText(ordinalText_ + (Count ? tr(" · 바뀐 항목 %1개").arg(Count) : QString{}));
        if (Ready && !focused_ && isVisible()) { focused_ = true; form_->FocusFirst(); }
        fit();
        if (Ready && !asked_) { asked_ = true; finder_->SearchOnce(); }
    }

    void ComicPopup::readCover()
    {
        const auto* Book = book();
        coverOf_ = path_;
        const auto& Colors = fm::style::themeColorsFor(this);
        cover_->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Image, Colors[fm::style::Token::Fg3]).pixmap(32, 32));
        if (Book->book_.images_.isEmpty()) return;
        const auto Ratio = devicePixelRatioF();
        auto* Watch = new QFutureWatcher<QImage>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Ratio] {
            Watch->deleteLater();
            auto Image = Watch->result();
            if (Image.isNull()) return;
            Image.setDevicePixelRatio(Ratio); cover_->setPixmap(QPixmap::fromImage(Image));
        });
        Watch->setFuture(QtConcurrent::run([Path = path_, Entry = Book->book_.images_.front().name_, Bound = CoverSize * Ratio] {
            const auto Read = ReadPage(Path, Entry, Bound);
            return Read.HasValue() ? Read.Value() : QImage{};
        }));
    }

    void ComicPopup::askPassword(const QString& Path)
    {
        // The question is a window of its own; it closes a popup. Come back with the answer.
        const auto Reopen = connect(session_.get(), &ComicSession::read, this, [this] { show(); activateWindow(); prompting_ = false; refresh(); }, Qt::SingleShotConnection);
        Q_UNUSED(Reopen);
        prompting_ = true; hide();
        session_->Reload(Path, true);
    }
    void ComicPopup::Suspend() { prompting_ = true; hide(); }
    void ComicPopup::Resume()
    {
        if (!prompting_) return;
        show(); activateWindow();
        // The click which closed the window is still queued for this one.
        QTimer::singleShot(0, this, [this] { prompting_ = false; refresh(); form_->FocusFirst(); });
    }

    void ComicPopup::Place()
    {
        if (!grid_) return;
        const auto Anchor = grid_->MenuAnchor(hc::ui::FindRow(*grid_, path_));
        const auto* Screen = QGuiApplication::screenAt(Anchor);
        const auto Area = (Screen ? Screen : grid_->screen())->availableGeometry().adjusted(4, 4, -4, -4);
        resize(qMin(Width, Area.width()), height());
        fit();
        const bool OnRight = Anchor.x() + width() > Area.right();
        setArrowSide(OnRight ? CalloutFrame::Right : CalloutFrame::Left);
        const int Top = qBound(Area.top(), Anchor.y() - 116, qMax(Area.top(), Area.bottom() - height()));
        setArrowOffset(Anchor.y() - Top);
        move(qBound(Area.left(), Anchor.x() - (OnRight ? width() : 0), qMax(Area.left(), Area.right() - width())), Top);
    }
    void ComicPopup::fit()
    {
        const auto Area = screen()->availableGeometry().adjusted(4, 4, -4, -4);
        // The whole form, or as much of it as the screen has room for.
        const int Body = form_->layout()->hasHeightForWidth() ? form_->layout()->totalHeightForWidth(Width - 43) : form_->layout()->sizeHint().height();
        const int W = qMin(Width, Area.width());
        const auto Wanted = [&] { layout()->activate(); contentWidget()->layout()->activate(); return layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(W) : layout()->sizeHint().height(); };
        scroll_->setFixedHeight(Body);
        int H = Wanted();
        if (H > Area.height() && scroll_->isVisibleTo(this)) { scroll_->setFixedHeight(qMax(100, Body - (H - Area.height()))); H = Wanted(); }
        H = qMin(H, Area.height());
        if (H == height() && W == width()) return;
        const int Arrow = isVisible() ? y() : 0;
        resize(W, H);
        if (isVisible() && y() + H > Area.bottom()) {
            const int Top = qMax(Area.top(), Area.bottom() - H);
            move(x(), Top);
            const auto Anchor = grid_ ? grid_->MenuAnchor(hc::ui::FindRow(*grid_, path_)).y() : Arrow;
            setArrowOffset(Anchor - Top);
        }
    }

    void ComicPopup::updateOrdinal()
    {
        int Count = 0, Ordinal = 0;
        const auto Cursor = grid_ ? hc::ui::FindRow(*grid_, path_) : QModelIndex{};
        const bool Folder = QFileInfo(path_).isDir();
        for (int I = 0; Cursor.isValid() && I < Cursor.model()->rowCount(); ++I) {
            const auto Path = hc::ui::RowPath(*grid_, Cursor.sibling(I, 0));
            if (Path.isEmpty() || (!Folder && !MayHoldBook(Path)) || (Folder && I != Cursor.row())) continue;
            ++Count;
            if (I == Cursor.row()) Ordinal = Count;
        }
        ordinalText_ = Ordinal && !Folder ? tr("%1 / %2번째 파일").arg(Ordinal).arg(Count) : QString{};
        ordinal_->setText(ordinalText_);
    }
    QString ComicPopup::adjacent(int Step) const
    {
        const auto Cursor = grid_ ? hc::ui::FindRow(*grid_, path_) : QModelIndex{};
        if (!Step || !Cursor.isValid()) return {};
        const bool Folder = QFileInfo(path_).isDir();
        for (int I = Cursor.row() + Step; I >= 0 && I < Cursor.model()->rowCount(); I += Step) {
            const auto Path = hc::ui::RowPath(*grid_, Cursor.sibling(I, 0));
            if (!Path.isEmpty() && (Folder ? QFileInfo(Path).isDir() : MayHoldBook(Path))) return Path;
        }
        return {};
    }

    void ComicPopup::save(int Step)
    {
        const auto* Book = book();
        form_->Commit();
        if (finder_->Undecided()) { message(tr("일치율 차이가 5% 미만입니다. 직접 고르세요."), true); results_->List()->setFocus(); return; }
        if (!Book || !Book->Ready() || session_->Saving() || Book->Damaged()) return;
        if (!session_->Valid({path_})) {
            for (auto* Input : form_->Inputs()) if (Book->invalid_.contains(Input->Id())) {
                message(Caption(Input->Id()) + QStringLiteral(": ") + Expected(Input->Id()), true); form_->FocusKey(Input->Id()); return;
            }
            return;
        }
        // The list is read again after the save and can sort its rows anew. Choose the next file first.
        next_ = adjacent(Step); advancing_ = Step != 0;
        const auto Paths = std::exchange(everything_, false) ? session_->Touched() : session_->Pending();
        if (!Paths.contains(path_) && (Paths.isEmpty() || Step)) { saved({path_}, {}); return; }
        if (session_->AsksRar(Paths)) {
            // The question closes a popup, which comes back with the answer.
            Suspend(); const bool Go = AskRar(parentWidget(), *session_); Resume();
            if (!Go) { next_.clear(); advancing_ = false; return; }
        }
        session_->Save(Paths);
    }
    void ComicPopup::saved(const QStringList& Done, const QStringList& Failed)
    {
        if (!Failed.isEmpty()) { advancing_ = false; refresh(); return; }
        if (Done.isEmpty()) return;
        const auto Next = std::exchange(next_, {});
        const bool Go = std::exchange(advancing_, false);
        if (Go && Next.isEmpty()) message(tr("마지막 파일입니다."), false);
        if (Go ? Next.isEmpty() : !session_->Settings().closeOnEnter_) { refresh(); return; }
        // Books which another place left behind with changes.
        if (!Go && !session_->Touched().isEmpty()) { close(); return; }
        Leave();
        if (Go) emit openRequested(Next);
    }
    void ComicPopup::Leave() { leaving_ = true; close(); }

    void ComicPopup::closeEvent(QCloseEvent* Event)
    {
        if (prompting_ || (session_->Saving() && !leaving_)) { Event->ignore(); return; }
        form_->Commit();
        if (!leaving_ && !session_->Touched().isEmpty()) {
            prompting_ = true;
            // A question closes the active popup. Leave first, and come back with the same values.
            hide();
            const auto Answer = hc::ui::MessageDialog::question(grid_ ? grid_->window() : this, tr("만화 정보"),
                UnsavedText(session_->Touched()),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
            if (Answer != QMessageBox::Discard) {
                Event->ignore();
                QTimer::singleShot(0, this, [this, Save = Answer == QMessageBox::Save] {
                    show(); form_->FocusFirst();
                    // The click which closed the popup is still queued for the window below it.
                    QTimer::singleShot(0, this, [this, Save] { prompting_ = false; if (Save) { everything_ = true; save(0); } });
                });
                return;
            }
            prompting_ = false;
            session_->Revert(session_->Touched());
        }
        Event->accept();
        if (grid_) QTimer::singleShot(0, grid_, [Grid = grid_] {
            // Focusing the list activates its window. Leave the program the user switched to in front.
            if (Grid && Grid->isVisible() && !QApplication::activePopupWidget() && QGuiApplication::applicationState() == Qt::ApplicationActive)
                Grid->EnsureKeyboardFocusOnView();
        });
    }
    void ComicPopup::keyPressEvent(QKeyEvent* Event)
    {
        if (Event->key() == Qt::Key_Escape) { close(); return; }
        if (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) {
            // A button does what it says.
            if (auto* Pressed = qobject_cast<QAbstractButton*>(focusWidget()); Pressed && !(Event->modifiers() & Qt::ControlModifier)) { Pressed->click(); return; }
            save(Event->modifiers() & Qt::ControlModifier ? (Event->modifiers() & Qt::ShiftModifier ? -1 : 1) : 0);
            return;
        }
        CalloutFrame::keyPressEvent(Event);
    }
}
