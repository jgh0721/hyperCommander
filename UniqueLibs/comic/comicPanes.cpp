#include "stdafx.h"
#include "comicPanes.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicMatch.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCheckBox>
#include <QEventLoop>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QShortcut>
#include <QTimer>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicPanes, "hc.comic.panes")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr int MinimumBar = 200, ListRemains = 290;
        bool Stale(const storage::Error& Reason) { return Reason.code_ == "comic-book-changed" || Reason.code_ == "comic-info-changed"; }
        bool Locked(const std::optional<storage::Error>& Reason) { return Reason && QString::fromStdString(Reason->code_).contains("password"); }
        QString Names(const QList<const BookItem*>& Books)
        {
            QStringList Out;
            for (const auto* Book : Books.mid(0, 3)) Out << Book->FileName();
            return Out.join(QStringLiteral(", ")) + (Books.size() > 3 ? QObject::tr(" 외 %1개").arg(Books.size() - 3) : QString{});
        }
    }

    BookNotice::BookNotice(ComicSession* Session, ComicNotice* View) : QObject(View), session_(Session), view_(View)
    {
        connect(Session, &ComicSession::saveProgress, this, [this](int Done) { if (session_->Saving()) view_->SetProgress(Done); });
    }
    BookNotice::Now BookNotice::Refresh()
    {
        const auto Books = session_->Items();
        const auto Has = [&](auto Test) { return std::ranges::any_of(Books, [&](const auto* Book) { return Test(*Book); }); };
        auto Which = Now::None;
        if (session_->Saving()) Which = Now::Storing;
        else if (Has([](const auto& Book) { return Book.state_ == BookItem::State::Failed; })) Which = Now::Failed;
        else if (Has([](const auto& Book) { return Book.Damaged(); })) Which = Now::Damaged;
        else if (Has([](const auto& Book) { return Book.saveError_.has_value(); })) Which = Now::Problem;
        else if (Books.size() == 1 && Books.front()->Ready() && !Books.front()->book_.HasInfo() && !Books.front()->book_.nested_.isEmpty()
            && Books.front()->remove_.isEmpty() && !kept_.contains(Books.front()->path_)) Which = Now::Nested;

        // Another reason for the same books is another message.
        QString Shape = QString::number(int(Which));
        if (Which != Now::Storing) for (const auto* Book : Books) {
            const auto& Reason = Book->saveError_ ? Book->saveError_ : Book->error_;
            Shape += '|' + Book->path_ + (Reason ? QString::fromStdString(Reason->code_) : QString{});
        }
        if (Shape != shown_) {
            shown_ = Shape;
            if (Which != Now::None) { if (Books.size() == 1) single(*Books.front(), Which); else several(Which, Books); }
        }
        view_->setVisible(Which != Now::None);
        return Which;
    }
    void BookNotice::single(const BookItem& Book, Now Which)
    {
        using Kind = ComicNotice::Kind;
        const auto Path = Book.path_;
        switch (Which) {
        case Now::Storing:
            view_->Present(Kind::Info, tr("저장하는 중…"), {}); view_->SetProgress(0);
            view_->AddButton(tr("중지"), false, [this] { session_->CancelSave(); }); break;
        case Now::Failed:
            view_->Present(Kind::Warning, Book.error_ ? ErrorLine(*Book.error_) : QString{}, {});
            if (Locked(Book.error_)) view_->AddButton(tr("암호 입력…"), true, [this, Path] { emit passwordRequested(Path); });
            else view_->AddButton(tr("다시 시도"), false, [this, Path] { session_->Reload(Path); });
            break;
        case Now::Damaged:
            view_->Present(Kind::Warning, Book.book_.failure_.line_ > 0 ? tr("XML을 읽을 수 없습니다(%1번째 줄).").arg(Book.book_.failure_.line_) : tr("XML을 읽을 수 없습니다."),
                Book.book_.failure_.message_);
            view_->AddButton(tr("새로 만들기(이전 파일 보관)"), true, [this, Path] { session_->ReplaceDamaged(Path); emit continued(); });
            view_->AddButton(tr("XML 고치기"), false, [this, Path] { emit xmlRequested(Path); });
            break;
        case Now::Problem:
            view_->Present(Kind::Warning, ErrorLine(*Book.saveError_), {});
            if (Stale(*Book.saveError_)) view_->AddButton(tr("다시 읽고 저장"), true, [this, Path] {
                connect(session_, &ComicSession::read, this, [this] { emit saveRequested(); }, Qt::SingleShotConnection);
                session_->Reload(Path);
            });
            else view_->AddButton(tr("다시 시도"), true, [this] { emit saveRequested(); });
            break;
        case Now::Nested: {
            const auto Entry = Book.book_.nested_.first();
            view_->Present(Kind::Info, tr("ComicInfo.xml이 맨 위가 아니라 %1 안에 있습니다.").arg(Entry.left(Entry.lastIndexOf('/') + 1)), tr("Kavita는 맨 위에 있어야 읽습니다."));
            view_->AddButton(tr("맨 위로 옮기기"), true, [this, Path] { kept_.insert(Path); session_->MoveNestedUp(Path); });
            view_->AddButton(tr("그대로 두기"), false, [this, Path] { kept_.insert(Path); Refresh(); });
            break;
        }
        default: break;
        }
    }
    void BookNotice::several(Now Which, const QList<const BookItem*>& Books)
    {
        using Kind = ComicNotice::Kind;
        QList<const BookItem*> Hit; QStringList Paths;
        for (const auto* Book : Books)
            if (Which == Now::Failed ? Book->state_ == BookItem::State::Failed : Which == Now::Damaged ? Book->Damaged() : Book->saveError_.has_value()) { Hit << Book; Paths << Book->path_; }
        switch (Which) {
        case Now::Storing:
            view_->Present(Kind::Info, tr("%1개 파일에 저장하는 중…").arg(session_->Storing().size()), tr("중지하면 이미 저장한 파일은 그대로 남습니다.")); view_->SetProgress(0);
            view_->AddButton(tr("중지"), false, [this] { session_->CancelSave(); }); break;
        case Now::Failed:
            view_->Present(Kind::Warning, tr("%1개 파일을 읽지 못했습니다. %2").arg(Hit.size()).arg(Hit.front()->error_ ? ErrorLine(*Hit.front()->error_) : QString{}), Names(Hit));
            if (Locked(Hit.front()->error_)) view_->AddButton(tr("암호 입력…"), true, [this, Path = Paths.front()] { emit passwordRequested(Path); });
            else view_->AddButton(tr("다시 시도"), false, [this, Paths] { for (const auto& Path : Paths) session_->Reload(Path); });
            break;
        case Now::Damaged:
            view_->Present(Kind::Warning, tr("%1개 파일의 XML을 읽을 수 없습니다. 이 파일에는 저장하지 않습니다.").arg(Hit.size()), Names(Hit));
            view_->AddButton(tr("새로 만들기(이전 파일 보관)"), false, [this, Paths] { for (const auto& Path : Paths) session_->ReplaceDamaged(Path); emit continued(); });
            break;
        case Now::Problem:
            view_->Present(Kind::Warning, tr("%1개 파일에 저장하지 못했습니다. %2").arg(Hit.size()).arg(ErrorLine(*Hit.front()->saveError_)), Names(Hit));
            view_->AddButton(tr("다시 시도"), true, [this, Paths] {
                // Books which changed on the disk have to be read first.
                QStringList Changed;
                for (const auto& Path : Paths) if (const auto* Book = session_->Item(Path); Book && Book->saveError_ && Stale(*Book->saveError_)) Changed << Path;
                if (Changed.isEmpty()) { emit saveRequested(); return; }
                auto* Wait = new QObject(this); auto Left = std::make_shared<QStringList>(Changed);
                connect(session_, &ComicSession::read, Wait, [this, Wait, Left](const QString& Path) { Left->removeAll(Path); if (Left->isEmpty()) { Wait->deleteLater(); emit saveRequested(); } });
                for (const auto& Path : std::as_const(Changed)) session_->Reload(Path);
            });
            view_->AddButton(tr("건너뛰기"), false, [this, Paths] { session_->Dismiss(Paths); });
            break;
        default: break;
        }
    }

    QString SaveCaption(const ComicSession& Session)
    {
        const auto* Book = Session.Single();
        if (!Book) { const auto Count = Session.Pending().size(); return Count ? QObject::tr("%1개에 넣기").arg(Count) : QObject::tr("저장"); }
        if (!Book->Ready()) return QObject::tr("저장");
        if (Book->book_.kind_ == BookKind::Rar) return Session.AsksRar({Book->path_}) ? QObject::tr("저장…") : Session.Converts(*Book) ? QObject::tr("CBZ로 바꿔서 넣기") : QObject::tr("XML만 따로 저장");
        if (Book->book_.HasInfo()) return QObject::tr("저장");
        return Book->book_.kind_ == BookKind::Folder ? QObject::tr("폴더에 저장") : QObject::tr("%1에 넣기").arg(FormatName(Book->book_));
    }
    QString ChangeText(const ComicSession& Session)
    {
        const auto Books = Session.Items();
        if (Books.size() == 1) {
            const auto Count = Books.front()->Ready() ? Books.front()->ChangeCount() : 0;
            return Count ? QObject::tr("바뀐 항목 %1개").arg(Count) : QString{};
        }
        const auto Changed = Session.Pending().size();
        const auto Same = std::ranges::count_if(Books, [](const auto* Book) { return Book->Ready() && !Book->Damaged() && !Book->ChangeCount(); });
        QStringList Out;
        if (Changed) Out << QObject::tr("바뀌는 파일 %1개").arg(Changed);
        if (Same) Out << QObject::tr("바뀐 값 없음 %1개").arg(Same);
        return Out.join(QStringLiteral(" · "));
    }
    QString EffectText(const ComicSession& Session, const BookItem& Item)
    {
        if (Item.state_ == BookItem::State::Reading) return QObject::tr("읽는 중…");
        if (Item.state_ == BookItem::State::Failed) return QObject::tr("읽지 못함");
        if (Item.Damaged()) return QObject::tr("XML 오류");
        if (Item.saveError_) return QObject::tr("저장하지 못함");
        if (!Item.converted_.isEmpty() && !Item.touched_) return QObject::tr("CBZ로 저장함");
        if (!Item.ChangeCount()) return QObject::tr("바뀐 값 없음");
        if (Item.book_.kind_ == BookKind::Rar) return Session.AsksRar({Item.path_}) ? QObject::tr("저장할 때 고르기") : Session.Converts(Item) ? QObject::tr("CBZ로 바꿔서 넣기") : QObject::tr("XML만 따로 저장");
        if (!Item.book_.HasInfo() || Item.replace_) return QObject::tr("새로 넣기");
        const bool Fills = std::ranges::all_of(Item.Changed(), [&](Field Element) { return Item.base_.Value(Element).isEmpty(); });
        return Fills ? QObject::tr("빈 항목 채우기") : QObject::tr("값 바꾸기");
    }

    bool AskRar(QWidget* Parent, ComicSession& Session)
    {
        const auto Paths = Session.Pending(); if (!Session.AsksRar(Paths)) return true;
        const auto Count = std::ranges::count_if(Paths, [&](const QString& Path) { return Session.AsksRar({Path}); });
        const auto First = *std::ranges::find_if(Paths, [&](const QString& Path) { return Session.AsksRar({Path}); });
        hc::ui::MessageDialog Ask(QMessageBox::Question, QObject::tr("CBR · RAR에 저장"), (Count == 1 ? QObject::tr("%1에는 ComicInfo.xml을 넣을 수 없습니다.").arg(QFileInfo(First).fileName())
            : QObject::tr("CBR · RAR 파일 %1개에는 ComicInfo.xml을 넣을 수 없습니다.").arg(Count)) + QStringLiteral("\n\n") + QObject::tr("CBZ로 바꾸면 새 CBZ를 만들어 확인하고 원본은 그대로 둡니다. XML만 따로 저장하면 옆에 같은 이름의 XML 파일을 만듭니다. Komga와 Kavita는 옆에 있는 XML 파일을 읽지 않습니다."),
            QMessageBox::NoButton, Parent ? Parent->window() : nullptr);
        Ask.setObjectName("comicRar"); auto* Convert = Ask.addButton(QObject::tr("CBZ로 바꿔서 넣기"), QMessageBox::AcceptRole); auto* Beside = Ask.addButton(QObject::tr("XML만 따로 저장"), QMessageBox::ActionRole); Ask.addButton(QMessageBox::Cancel); Ask.setDefaultButton(Convert);
        auto* Always = new QCheckBox(QObject::tr("다음부터 묻지 않고 이 방법으로 저장")); Ask.setCheckBox(Always); Ask.exec();
        const auto* Chosen = Ask.clickedButton(); if (Chosen != Convert && Chosen != Beside) return false;
        const auto Policy = Chosen == Convert ? ComicSettings::RarPolicy::Convert : ComicSettings::RarPolicy::Sidecar;
        Session.SetRar(Policy, Always->isChecked()); return true;
    }
    bool SaveSelected(ComicSession& Session, const QList<ComicForm*>& Forms, const std::function<void(const QString&)>& Refuse)
    {
        for (auto* Form : Forms) Form->Commit();
        if (Session.Saving()) return false;
        const auto Paths = Session.Pending();
        for (const auto* Book : Session.Items()) {
            if (Book->invalid_.isEmpty()) continue;
            const auto Id = Book->invalid_.firstKey();
            Refuse((Session.Single() ? QString{} : Book->FileName() + QStringLiteral(" · ")) + Caption(Id) + QStringLiteral(": ") + Expected(Id));
            for (auto* Form : Forms) if (Form->FocusKey(Id)) break;
            return false;
        }
        return !Paths.isEmpty() && AskRar(Forms.isEmpty() ? nullptr : Forms.front(), Session) && Session.Save(Paths);
    }
    QString UnsavedText(const QStringList& Paths)
    {
        QStringList Shown;
        for (const auto& Path : Paths.mid(0, 5)) Shown << QFileInfo(Path).fileName();
        if (Paths.size() > 5) Shown << QStringLiteral("…");
        return Paths.size() == 1 ? QObject::tr("%1에 저장하지 않은 변경이 있습니다. 저장하시겠습니까?").arg(Shown.front())
            : QObject::tr("%1개 파일에 저장하지 않은 변경이 있습니다. 저장하시겠습니까?").arg(Paths.size()) + QStringLiteral("\n\n") + Shown.join('\n');
    }
    bool LeaveSession(QWidget* Parent, ComicSession& Session, QStringList* Thrown)
    {
        const auto Wait = [&] {
            if (!Session.Saving()) return;
            QEventLoop Loop;
            QObject::connect(&Session, &ComicSession::saved, &Loop, &QEventLoop::quit);
            QObject::connect(&Session, &QObject::destroyed, &Loop, &QEventLoop::quit);
            Loop.exec();
        };
        Wait();
        const auto Changed = Session.Touched();
        if (Changed.isEmpty()) return true;
        const auto Answer = hc::ui::MessageDialog::question(Parent ? Parent->window() : nullptr, QObject::tr("만화 정보"), UnsavedText(Changed),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (Answer == QMessageBox::Discard) { if (Thrown) *Thrown = Changed; else Session.Revert(Changed); return true; }
        if (Answer != QMessageBox::Save) return false;
        if (!Session.Valid(Changed) || !AskRar(Parent, Session) || !Session.Save(Changed)) return false;
        Wait();
        return Session.Touched().isEmpty();
    }
    bool KeepFileKeys(QEvent* Event)
    {
        if (Event->type() != QEvent::ShortcutOverride && Event->type() != QEvent::KeyPress) return false;
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->modifiers() != Qt::NoModifier || (Key->key() != Qt::Key_F5 && Key->key() != Qt::Key_F6 && Key->key() != Qt::Key_F8)) return false;
        Event->accept(); return true;
    }
    SegmentedControl* MakePlaces(OpenPlace Now, QWidget* Parent)
    {
        auto* Out = new SegmentedControl({QObject::tr("팝업"), QObject::tr("패널 아래"), QObject::tr("반대 패널")}, Parent); Out->setObjectName("comicPlace");
        Out->setSegmentSize(SegmentedControl::Compact); Out->setSingleTabStop(true); Out->setCurrentIndex(int(Now)); Out->setAccessibleName(QObject::tr("여는 위치"));
        return Out;
    }

    void ComicBand::paintEvent(QPaintEvent*)
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Paint(this);
        Paint.fillRect(rect(), Colors[fill_]);
        if (line_ != Edge::None) Paint.fillRect(0, line_ == Edge::Top ? 0 : height() - 1, width(), 1, Colors[Token::Line]);
    }

    ComicBar::ComicBar(std::shared_ptr<ComicSession> Session, QWidget* Parent) : QWidget(Parent), session_(std::move(Session))
    {
        setObjectName("comicBar"); setAccessibleName(tr("만화 정보"));
        const auto& Settings = session_->Settings();
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        // The list above takes what the grip gives back.
        grip_ = new QWidget; grip_->setObjectName("comicBarGrip"); grip_->setFixedHeight(5); grip_->setCursor(Qt::SplitVCursor); grip_->installEventFilter(this);
        grip_->setToolTip(tr("끌어서 높이를 바꿉니다."));
        Root->addWidget(grip_);

        auto* Head = new ComicBand(Token::Head, ComicBand::Edge::Bottom); Head->setFixedHeight(32);
        auto* Line = new QHBoxLayout(Head); Line->setContentsMargins(16, 0, 8, 1); Line->setSpacing(8);
        detail_ = new Label({}, Label::Meta); detail_->setObjectName("comicDetail"); detail_->setElideMode(Qt::ElideRight);
        places_ = MakePlaces(OpenPlace::Below, Head);
        auto* Shut = new Button; Shut->setObjectName("comicClose"); Shut->setGlyph(glyph::Close); Shut->setCompact(true); Shut->setFixedSize(24, 24);
        Shut->setToolTip(tr("만화 정보 닫기")); Shut->setAccessibleName(tr("만화 정보 닫기"));
        auto* Name = new Label(tr("만화 정보"), Label::Heading); Name->setWordWrap(false); Name->setMinimumWidth(Name->sizeHint().width());
        Line->addWidget(Name); Line->addWidget(detail_, 1); Line->addWidget(places_); Line->addWidget(Shut);
        Root->addWidget(Head);

        auto* Body = new QWidget; auto* Column = new QVBoxLayout(Body); Column->setContentsMargins(16, 8, 16, 8); Column->setSpacing(8);
        notice_ = new ComicNotice; notice_->hide(); Column->addWidget(notice_);
        empty_ = new Label(tr("만화 파일(CBZ · CB7 · CBR · ZIP · 7Z · RAR)이나 이미지 폴더를 선택하세요."), Label::Description); empty_->setObjectName("comicEmpty"); empty_->hide();
        Column->addWidget(empty_);
        finder_ = ComicFinder::Need(*session_);
        bar_ = new FinderBar(finder_); Column->addWidget(bar_);
        results_ = new FinderResults(finder_, CandidateList::Look::Cards); Column->addWidget(results_);
        form_ = new ComicForm(session_.get());
        scroll_ = new QScrollArea; scroll_->setFrameShape(QFrame::NoFrame); scroll_->setWidgetResizable(true); scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll_->setFocusPolicy(Qt::NoFocus); scroll_->setWidget(form_); scroll_->viewport()->setAutoFillBackground(false); form_->setAutoFillBackground(false);
        Column->addWidget(scroll_, 1);
        Root->addWidget(Body, 1);

        auto* Foot = new ComicBand(Token::Foot, ComicBand::Edge::Top);
        auto* Actions = new QHBoxLayout(Foot); Actions->setContentsMargins(16, 5, 16, 4); Actions->setSpacing(8);
        more_ = new Button; more_->setObjectName("comicMore"); more_->setRole(Button::Subtle); more_->setCompact(true); more_->setLayoutDirection(Qt::RightToLeft);
        state_ = new Label({}, Label::Meta); state_->setObjectName("comicState"); state_->setElideMode(Qt::ElideRight);
        revert_ = new Button(tr("되돌리기")); revert_->setObjectName("comicRevert");
        save_ = new Button; save_->setObjectName("comicSave"); save_->setRole(Button::Primary); save_->setToolTip(tr("Ctrl+S"));
        for (auto* Item : {revert_, save_}) Item->setMinimumHeight(32);
        Actions->addWidget(more_); Actions->addWidget(state_, 1); Actions->addWidget(revert_); Actions->addWidget(save_);
        Root->addWidget(Foot);
        wanted_ = Settings.bottomHeight_; setFixedHeight(qMax(MinimumBar, wanted_));

        messages_ = new BookNotice(session_.get(), notice_);
        connect(messages_, &BookNotice::saveRequested, this, &ComicBar::Save);
        connect(messages_, &BookNotice::xmlRequested, this, &ComicBar::xmlRequested);
        connect(messages_, &BookNotice::passwordRequested, this, [this](const QString& Path) { session_->Reload(Path, true); });
        connect(messages_, &BookNotice::continued, this, &ComicBar::FocusForm);
        connect(places_, &SegmentedControl::currentIndexChanged, this, [this](int At) { if (At != int(OpenPlace::Below)) { form_->Commit(); emit placeRequested(OpenPlace(At)); } });
        connect(Shut, &Button::clicked, this, [this] { form_->Commit(); emit closeRequested(); });
        connect(more_, &Button::clicked, this, [this] { ShowMore(!all_); });
        connect(revert_, &Button::clicked, this, [this] { refused_.clear(); session_->Revert(session_->Selected()); form_->Refresh(true); });
        connect(save_, &Button::clicked, this, &ComicBar::Save);
        connect(form_, &ComicForm::validity, this, [this](const QString& Text) { refused_ = Text; refresh(); });
        connect(results_, &FinderResults::manual, form_, &ComicForm::FocusFirst);
        connect(results_, &FinderResults::settingsRequested, this, &ComicBar::settingsRequested);
        connect(finder_, &ComicFinder::changed, this, &ComicBar::refresh);
        auto* Store = new QShortcut(QKeySequence(defaults::AuxiliaryShortcut("comic.save")), this); Store->setContext(Qt::WidgetWithChildrenShortcut);
        connect(Store, &QShortcut::activated, this, &ComicBar::Save);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
        ShowMore(false);
    }
    void ComicBar::ShowMore(bool On)
    {
        all_ = On;
        using Cell = ComicForm::Cell;
        QList<Cell> Cells{{Key::Series, 0, 0, 2}, {Key::Volume, 0, 2}, {Key::Count, 0, 3}, {Key::Writer, 1, 0}, {Key::Penciller, 1, 1}, {Key::Publisher, 1, 2}, {Key::Date, 1, 3},
            {Key::Topics, 2, 0, 2}, {Key::AgeRating, 2, 2}, {Key::Manga, 2, 3}};
        if (On) Cells << QList<Cell>{{Key::Title, 3, 0, 2}, {Key::Translator, 3, 2}, {Key::Format, 3, 3}, {Key::Gtin, 4, 0}, {Key::Web, 4, 1}, {Key::Language, 4, 2}, {Key::BlackAndWhite, 4, 3}, {Key::Summary, 5, 0, 4}};
        form_->Commit(); form_->SetCells(Cells);
        more_->setText(On ? tr("항목 줄이기") : tr("항목 더 보기")); more_->setGlyph(On ? glyph::ChevronUp : glyph::ChevronDown);
        refresh();
    }
    void ComicBar::refresh()
    {
        const auto Books = session_->Items();
        const auto Which = messages_->Refresh();
        const bool One = Books.size() == 1;
        QSet<QString> Works; for (const auto* Book : Books) if (Book->Ready()) Works.insert(Book->Value(Field::Series));
        detail_->setText(Books.isEmpty() ? QString{} : One ? Books.front()->FileName() + QStringLiteral(" · ") + Describe(*Books.front())
            : session_->Reading() ? tr("선택 %1개 · 읽는 중…").arg(Books.size()) : tr("선택 %1개 · %2").arg(Books.size()).arg(Works.size() == 1 ? tr("한 작품") : tr("작품 %1개").arg(Works.size())));
        empty_->setVisible(Books.isEmpty());
        scroll_->setVisible(!Books.isEmpty() && !(One && (Which == BookNotice::Now::Failed || Which == BookNotice::Now::Damaged)));
        if (session_->Valid(session_->Selected())) refused_.clear();
        state_->setText(refused_.isEmpty() ? ChangeText(*session_) : refused_); state_->setTone(refused_.isEmpty() ? Label::Default : Label::Danger);
        const bool Usable = scroll_->isVisibleTo(this); bar_->setVisible(Usable); if (!Usable) results_->hide();
        const bool Pending = !session_->Pending().isEmpty() && !finder_->Undecided();
        save_->setText(SaveCaption(*session_)); save_->setEnabled(Pending && !session_->Saving() && !session_->Reading());
        revert_->setEnabled(!session_->Saving() && std::ranges::any_of(session_->Touched(), [&](const auto& Path) { return session_->Selected().contains(Path); }));
        places_->setEnabled(!session_->Saving()); more_->setVisible(Usable);
        // Only for the books the place was opened with: moving through a list asks nothing.
        if (!asked_ && !Books.isEmpty() && !session_->Reading()) { asked_ = true; finder_->SearchOnce(); }
        // Who moved on in the meantime stays where he is.
        if (early_ && !session_->Reading()) { if (early_ == QApplication::focusWidget() && earlyFor_ == session_->Selected()) QTimer::singleShot(0, form_, &ComicForm::FocusFirst); early_ = nullptr; }
        emit statusChanged();
    }
    QString ComicBar::Status() const { const auto Count = session_->Touched().size(); return Count ? tr("만화 정보 바뀜 %1개").arg(Count) : QString{}; }
    void ComicBar::Save()
    {
        SaveSelected(*session_, {form_}, [this](const QString& Text) { refused_ = Text; state_->setText(Text); state_->setTone(Label::Danger); });
    }
    void ComicBar::FocusForm()
    {
        form_->FocusFirst(); if (session_->Reading() && !isAncestorOf(QApplication::focusWidget())) { early_ = QApplication::focusWidget(); earlyFor_ = session_->Selected(); }
    }

    void ComicBar::fit() { setFixedHeight(qBound(MinimumBar, wanted_, qMax(MinimumBar, parentWidget() ? parentWidget()->height() - ListRemains : wanted_))); }
    bool ComicBar::event(QEvent* Event)
    {
        if (Event->type() == QEvent::ParentAboutToChange && parentWidget()) parentWidget()->removeEventFilter(this);
        if (Event->type() == QEvent::ParentChange && parentWidget()) { parentWidget()->installEventFilter(this); fit(); }
        return KeepFileKeys(Event) || QWidget::event(Event);
    }
    bool ComicBar::eventFilter(QObject* Object, QEvent* Event)
    {
        if (Object == parentWidget() && Event->type() == QEvent::Resize) fit();
        if (Object != grip_) return QWidget::eventFilter(Object, Event);
        if (Event->type() == QEvent::MouseButtonPress) {
            const auto* Mouse = static_cast<QMouseEvent*>(Event);
            if (Mouse->button() == Qt::LeftButton) { pressed_ = int(Mouse->globalPosition().y()); before_ = height(); return true; }
        } else if (Event->type() == QEvent::MouseMove && pressed_ >= 0) {
            wanted_ = before_ + pressed_ - int(static_cast<QMouseEvent*>(Event)->globalPosition().y()); fit();
            return true;
        } else if (Event->type() == QEvent::MouseButtonRelease && pressed_ >= 0) {
            pressed_ = -1; wanted_ = height(); emit heightChosen(wanted_); return true;
        } else if (Event->type() == QEvent::Paint) {
            QPainter Paint(grip_); Paint.fillRect(0, 0, grip_->width(), 1, fm::style::themeColorsFor(this)[Token::Line]); return true;
        }
        return QWidget::eventFilter(Object, Event);
    }
    void ComicBar::paintEvent(QPaintEvent*) { QPainter(this).fillRect(rect(), fm::style::themeColorsFor(this)[Token::Surface]); }
}
