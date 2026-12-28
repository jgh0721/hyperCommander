#include "stdafx.h"
#include "comicDetailView.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicCover.hpp"
#include "comicMatch.hpp"
#include "comicPages.hpp"
#include "comicTabs.hpp"
#include "UniqueLibs/productDefaults.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <fmstyle/Glyphs.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicDetailView, "hc.comic.detailView")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr QSize CoverSize{112, 161};
        QScrollArea* Scrolled(QWidget* Content)
        {
            auto* Out = new QScrollArea; Out->setFrameShape(QFrame::NoFrame); Out->setWidgetResizable(true); Out->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); Out->setFocusPolicy(Qt::NoFocus);
            Out->setWidget(Content); Out->viewport()->setAutoFillBackground(false); Content->setAutoFillBackground(false);
            return Out;
        }
    }

    ComicDetailView::ComicDetailView(std::shared_ptr<ComicSession> Session, const QString& Place, QWidget* Parent) : CViewT(Parent), session_(std::move(Session)), place_(Place)
    {
        viewMode_ = VM_DETAIL; setObjectName("comicDetail"); setAccessibleName(tr("만화 정보"));
        auto* Outer = new QVBoxLayout(this); Outer->setContentsMargins(0, 0, 0, 0);
        auto* Board = new ComicBand(Token::Surface, ComicBand::Edge::None); Outer->addWidget(Board);
        auto* Root = new QVBoxLayout(Board); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);

        auto* Head = new QHBoxLayout; Head->setContentsMargins(16, 8, 16, 8); Head->setSpacing(8);
        auto* About = new QVBoxLayout; About->setSpacing(0);
        title_ = new Label({}, Label::Heading); title_->setObjectName("comicTitle"); title_->setElideMode(Qt::ElideMiddle);
        detail_ = new Label({}, Label::Meta); detail_->setObjectName("comicDetailText"); detail_->setElideMode(Qt::ElideRight);
        About->addWidget(title_); About->addWidget(detail_); Head->addLayout(About, 1);
        places_ = MakePlaces(OpenPlace::Opposite, Board); Head->addWidget(places_); Root->addLayout(Head);

        auto* Strip = new ComicBand(Token::Surface, ComicBand::Edge::Bottom); auto* Tabs = new QHBoxLayout(Strip); Tabs->setContentsMargins(16, 0, 16, 1); Tabs->setSpacing(8);
        tabs_ = new QTabBar; tabs_->setObjectName("comicTabs"); tabs_->setDrawBase(false); tabs_->setExpanding(false); tabs_->setAccessibleName(tr("만화 정보"));
        for (const auto& Name : {tr("매칭"), tr("정보"), tr("쪽"), QStringLiteral("XML")}) tabs_->addTab(Name);
        note_ = new Label(tr("쪽과 XML은 한 권만 고르면 열림"), Label::Minor); note_->setObjectName("comicTabNote"); note_->setElideMode(Qt::ElideRight); note_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        Tabs->addWidget(tabs_, 0, Qt::AlignBottom); Tabs->addWidget(note_, 1); Root->addWidget(Strip);

        auto* Messages = new QWidget; auto* MessageLine = new QVBoxLayout(Messages); MessageLine->setContentsMargins(16, 8, 16, 0); notice_ = new ComicNotice; MessageLine->addWidget(notice_); notice_->hide(); Root->addWidget(Messages);
        empty_ = new Label(tr("만화 파일(CBZ · CB7 · CBR · ZIP · 7Z · RAR)이나 이미지 폴더를 선택하세요."), Label::Description); empty_->setObjectName("comicEmpty"); empty_->setContentsMargins(16, 8, 16, 8); empty_->hide(); Root->addWidget(empty_);

        stack_ = new QStackedWidget; info_ = new QStackedWidget;
        info_->addWidget(Scrolled(makeSingle())); info_->addWidget(Scrolled(makeSeveral()));
        pages_ = new PageTab(session_.get()); xml_ = new XmlTab(session_.get());
        finder_ = ComicFinder::Need(*session_); match_ = new MatchTab(session_.get(), finder_);
        stack_->addWidget(Scrolled(match_)); stack_->addWidget(info_); stack_->addWidget(pages_); stack_->addWidget(xml_); Root->addWidget(stack_, 1);

        auto* Foot = new ComicBand(Token::Foot, ComicBand::Edge::Top); auto* Actions = new QHBoxLayout(Foot); Actions->setContentsMargins(16, 9, 16, 8); Actions->setSpacing(8);
        check_ = new QLabel; check_->setObjectName("comicValid"); check_->setFixedSize(16, 16);
        state_ = new Label({}, Label::Meta); state_->setObjectName("comicState"); state_->setElideMode(Qt::ElideRight);
        revert_ = new Button(tr("되돌리기")); revert_->setObjectName("comicRevert"); save_ = new Button; save_->setObjectName("comicSave"); save_->setRole(Button::Primary); save_->setToolTip(tr("Ctrl+S"));
        for (auto* Item : {revert_, save_}) Item->setMinimumHeight(32);
        Actions->addWidget(check_); Actions->addWidget(state_, 1); Actions->addWidget(revert_); Actions->addWidget(save_); Root->addWidget(Foot);

        messages_ = new BookNotice(session_.get(), notice_);
        connect(messages_, &BookNotice::saveRequested, this, &ComicDetailView::Save);
        connect(messages_, &BookNotice::xmlRequested, this, [this](const QString& Path) { ShowTab(Tab::Xml); emit editRequested(Path); });
        connect(messages_, &BookNotice::passwordRequested, this, [this](const QString& Path) { session_->Reload(Path, true); });
        connect(messages_, &BookNotice::continued, this, [this] { ShowTab(Tab::Info); EnsureKeyboardFocusOnView(); });
        connect(places_, &SegmentedControl::currentIndexChanged, this, [this](int At) { if (At != int(OpenPlace::Opposite)) { Commit(); emit placeRequested(OpenPlace(At)); } });
        connect(match_, &MatchTab::changed, this, &ComicDetailView::refresh);
        connect(match_, &MatchTab::rulesRequested, this, &ComicDetailView::rulesRequested);
        connect(match_, &MatchTab::settingsRequested, this, &ComicDetailView::settingsRequested);
        connect(match_->Results(), &FinderResults::manual, this, [this] { ShowTab(Tab::Info); EnsureKeyboardFocusOnView(); });
        connect(tabs_, &QTabBar::tabBarClicked, this, [this] { settled_ = true; });
        connect(tabs_, &QTabBar::currentChanged, this, [this](int At) { stack_->setCurrentIndex(At); if (At == int(Tab::Pages)) pages_->Shown(); if (At == int(Tab::Xml)) xml_->Shown(); refresh(); });
        connect(xml_, &XmlTab::editRequested, this, &ComicDetailView::editRequested);
        connect(xml_, &XmlTab::changed, this, &ComicDetailView::refresh);
        connect(volumes_, &VolumeTable::refused, this, [this](const QString& Text) { refused_ = Text; refresh(); });
        for (auto* Form : single_ + several_) connect(Form, &ComicForm::validity, this, [this](const QString& Text) { refused_ = Text; refresh(); });
        connect(revert_, &Button::clicked, this, [this] { refused_.clear(); session_->Revert(session_->Selected()); for (auto* Form : forms()) Form->Refresh(true); });
        connect(save_, &Button::clicked, this, &ComicDetailView::act);
        connect(session_.get(), &ComicSession::read, this, [this](const QString& Path) {
            const auto* Book = session_->Single(); if (!Book || Book->path_ != Path) return;
            coverOf_.clear(); if (CurrentTab() == Tab::Pages) pages_->Shown(); else if (CurrentTab() == Tab::Xml) xml_->Shown();
        });
        auto* Store = new QShortcut(QKeySequence(defaults::AuxiliaryShortcut("comic.save")), this); Store->setContext(Qt::WidgetWithChildrenShortcut); connect(Store, &QShortcut::activated, this, &ComicDetailView::Save);
        refresh();
    }

    QWidget* ComicDetailView::makeSingle()
    {
        using Cell = ComicForm::Cell;
        auto* Out = new QWidget; auto* Root = new QVBoxLayout(Out); Root->setContentsMargins(16, 8, 16, 8); Root->setSpacing(8);
        const auto Add = [this](QList<Cell> Cells) { auto* Form = new ComicForm(session_.get()); Form->SetCells(Cells); single_ << Form; return Form; };
        auto* Top = new QHBoxLayout; Top->setSpacing(16);
        cover_ = new QLabel; cover_->setObjectName("comicCover"); cover_->setFixedSize(CoverSize); cover_->setAlignment(Qt::AlignCenter); cover_->setAccessibleName(tr("표지"));
        auto* Beside = new QVBoxLayout; Beside->setSpacing(8);
        Beside->addWidget(Add({{Key::Series, 0, 0, 3}, {Key::Format, 0, 3}, {Key::Title, 1, 0, 2}, {Key::Volume, 1, 2}, {Key::Count, 1, 3}}));
        covers_ = new QHBoxLayout; auto* Covers = covers_; Covers->setSpacing(8);
        pick_ = new Button(tr("표지로 쓸 쪽 고르기…")); pick_->setObjectName("comicCoverPick"); pick_->setAccessibleName(tr("표지로 쓸 쪽 고르기")); insert_ = new Button(tr("표지 넣기…")); insert_->setObjectName("comicCoverInsert");
        coverPage_ = new Label({}, Label::Minor); coverPage_->setObjectName("comicCoverPage");
        for (auto* Item : {pick_, insert_}) Item->setCompact(true);
        for (QWidget* Item : {static_cast<QWidget*>(pick_), static_cast<QWidget*>(coverPage_), static_cast<QWidget*>(insert_)}) Covers->addWidget(Item, 0, Qt::AlignLeft); Covers->addStretch(); Beside->addLayout(Covers); Beside->addStretch();
        Top->addWidget(cover_, 0, Qt::AlignTop); Top->addLayout(Beside, 1); Root->addLayout(Top);
        Root->addWidget(new Label(tr("사람 · 출판"), Label::Heading));
        Root->addWidget(Add({{Key::Writer, 0, 0}, {Key::Penciller, 0, 1}, {Key::Translator, 0, 2}, {Key::Publisher, 0, 3}, {Key::Date, 1, 0}, {Key::Gtin, 1, 1}, {Key::Web, 1, 2, 2}}));
        Root->addWidget(new Label(tr("분류 · 읽기"), Label::Heading));
        Root->addWidget(Add({{Key::Genre, 0, 0, 2}, {Key::Tags, 0, 2, 2}, {Key::AgeRating, 1, 0}, {Key::Language, 1, 1}, {Key::Manga, 1, 2}, {Key::BlackAndWhite, 1, 3}, {Key::Summary, 2, 0, 4}}));
        Root->addStretch();
        connect(pick_, &Button::clicked, this, &ComicDetailView::pickPage); connect(insert_, &Button::clicked, this, &ComicDetailView::addCover);
        return Out;
    }
    QWidget* ComicDetailView::makeSeveral()
    {
        auto* Out = new QWidget; auto* Root = new QVBoxLayout(Out); Root->setContentsMargins(16, 8, 16, 8); Root->setSpacing(8);
        const auto Title = [&](const QString& Text, const QString& Hint, const char* Name) {
            auto* Line = new QHBoxLayout; Line->setSpacing(8); auto* About = new Label(Hint, Label::Description); About->setObjectName(Name);
            Line->addWidget(new Label(Text, Label::Heading)); Line->addWidget(About, 1); Root->addLayout(Line);
        };
        Title(tr("공통 값"), {}, "comicCommonHint");
        auto* Form = new ComicForm(session_.get()); several_ << Form;
        Form->SetCells({{Key::Series, 0, 0, 2}, {Key::Title, 0, 2, 2}, {Key::Writer, 1, 0}, {Key::Penciller, 1, 1}, {Key::Translator, 1, 2}, {Key::Publisher, 1, 3},
            {Key::Genre, 2, 0, 2}, {Key::Tags, 2, 2, 2}, {Key::Count, 3, 0}, {Key::AgeRating, 3, 1}, {Key::Language, 3, 2}, {Key::Manga, 3, 3}});
        Root->addWidget(Form); Root->addSpacing(8);
        Title(tr("권별 값"), tr("칸을 눌러 파일마다 고침"), "comicVolumeHint");
        volumes_ = new VolumeTable(session_.get()); Root->addWidget(volumes_); Root->addStretch();
        return Out;
    }
    QList<ComicForm*> ComicDetailView::forms() const { return session_->Selected().size() > 1 ? several_ : single_; }
    ComicInput* ComicDetailView::InputFor(Key Id) const { for (auto* Form : forms()) if (auto* Input = Form->InputFor(Id)) return Input; return nullptr; }
    ComicDetailView::Tab ComicDetailView::CurrentTab() const { return Tab(tabs_->currentIndex()); }
    void ComicDetailView::ShowTab(Tab Which) { settled_ = true; if (tabs_->isTabEnabled(int(Which))) tabs_->setCurrentIndex(int(Which)); }

    void ComicDetailView::refresh()
    {
        const auto Books = session_->Items(); const bool Many = Books.size() > 1; const auto* Book = session_->Single();
        const auto Which = messages_->Refresh(); notice_->parentWidget()->setVisible(Which != BookNotice::Now::None);
        // A tab which the selection does not have is left before it is disabled.
        if (Many && tabs_->currentIndex() > int(Tab::Info)) { tabs_->setCurrentIndex(int(Tab::Info)); return; }
        // A book without a document starts with the lookup.
        if (!settled_ && !Books.isEmpty() && !session_->Reading()) {
            settled_ = true; const bool Known = std::ranges::all_of(Books, [](const BookItem* One) { return One->book_.HasInfo() || !One->book_.sidecar_.isEmpty() || !One->Ready(); });
            if (const auto First = int(Known ? Tab::Info : Tab::Match); tabs_->currentIndex() != First) { tabs_->setCurrentIndex(First); return; }
        }
        if (!asked_ && !Books.isEmpty() && !session_->Reading()) { asked_ = true; finder_->SearchOnce(); }
        for (const auto At : {Tab::Pages, Tab::Xml}) if (tabs_->isTabEnabled(int(At)) == Many) tabs_->setTabEnabled(int(At), !Many);
        note_->setVisible(Many); info_->setCurrentIndex(Many ? 1 : 0);
        const auto Follows = place_.isEmpty() ? tr("목록을 닫아 선택을 따라가지 않음") : tr("%1의 %2").arg(place_, Many ? tr("선택을 따라감") : tr("커서를 따라감"));
        if (Books.isEmpty()) { title_->setText(tr("만화 정보")); detail_->setText(Follows); }
        else if (Book) {
            title_->setText(Book->FileName());
            const auto Facts = Describe(*Book);
            detail_->setText(Book->Ready() && Book->ChangeCount() ? Facts.section(QStringLiteral(" · "), 0, 1) + tr(" · 저장하지 않은 변경 %1개").arg(Book->ChangeCount()) : Facts + QStringLiteral(" · ") + Follows);
        } else {
            QStringList Works; int With = 0, Without = 0, Waiting = 0;
            for (const auto* One : Books) {
                if (!One->Ready()) { ++Waiting; continue; }
                if (const auto Series = One->Value(Field::Series); !Series.isEmpty() && !Works.contains(Series)) Works << Series;
                ++(One->book_.HasInfo() ? With : Without);
            }
            title_->setText(tr("파일 %1개").arg(Books.size()) + (Works.isEmpty() ? QString{} : QStringLiteral(" · ") + Works.front() + (Works.size() > 1 ? tr(" 외 %1작품").arg(Works.size() - 1) : QString{})));
            detail_->setText((session_->Reading() ? tr("읽는 중… %1 / %2").arg(Books.size() - Waiting).arg(Books.size()) : tr("ComicInfo 있음 %1, 없음 %2").arg(With).arg(Without)) + QStringLiteral(" · ") + Follows);
            if (auto* Hint = findChild<Label*>("comicCommonHint")) Hint->setText(tr("고치면 %1개에 모두 들어감").arg(Books.size()));
            volumes_->Refresh();
        }
        empty_->setVisible(Books.isEmpty());
        stack_->setVisible(!Books.isEmpty() && !(Book && (Which == BookNotice::Now::Failed || (Which == BookNotice::Now::Damaged && CurrentTab() != Tab::Xml))));

        const bool Ready = Book && Book->Ready() && !Book->Damaged() && !session_->Saving();
        const bool Rar = Ready && Book->book_.kind_ == BookKind::Rar;
        pick_->setEnabled(Ready && !Book->book_.images_.isEmpty() && !Book->cover_); insert_->setEnabled(Ready && !Rar && !Book->book_.images_.isEmpty());
        insert_->setText(Book && Book->cover_ ? tr("넣을 표지 바꾸기…") : tr("표지 넣기…")); insert_->setToolTip(Rar ? tr("이 형식에는 그림을 넣을 수 없습니다.") : QString{});
        int Front = 0;
        if (Ready && !Book->cover_) for (const auto& One : session_->Pages(Book->path_)) if (One.type_ == "FrontCover") { Front = One.image_; break; }
        coverPage_->setText(!Ready ? QString{} : Book->cover_ ? tr("새 그림") : tr("%1쪽").arg(Front + 1));
        const auto Wanted = Ready ? Book->path_ + '|' + QString::number(Front) + '|' + (Book->cover_ ? QString::number(Book->cover_->bytes_.size()) : QString{}) : QString{};
        if (Ready ? Wanted != coverOf_ : !Book || !Book->Ready()) { coverOf_ = Wanted; readCover(); }

        if (session_->Valid(session_->Selected())) refused_.clear();
        auto State = refused_.isEmpty() ? ChangeText(*session_) : refused_; bool Good = false;
        if (refused_.isEmpty() && Ready && CurrentTab() == Tab::Pages) State = pages_->Summary();
        if (refused_.isEmpty() && Ready && CurrentTab() == Tab::Xml) { Good = xml_->Issue().isEmpty(); State = Good ? tr("ComicInfo 2.1 형식에 맞음") : xml_->Issue(); }
        check_->setVisible(Good); if (Good) check_->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Check, fm::style::themeColorsFor(this)[Token::Ok], 16).pixmap(16, 16));
        state_->setText(State); state_->setTone(refused_.isEmpty() ? Label::Default : Label::Danger);
        const bool Matching = CurrentTab() == Tab::Match;
        if (Matching) { State = match_->Summary(); state_->setText(State); state_->setTone(Label::Default); check_->hide(); }
        save_->setText(Matching ? tr("정보에 적용") : SaveCaption(*session_)); save_->setEnabled(Matching ? match_->CanApply() : !session_->Pending().isEmpty() && !session_->Saving() && !session_->Reading()); save_->setToolTip(Matching ? QString{} : tr("Ctrl+S"));
        revert_->setEnabled(!session_->Saving() && std::ranges::any_of(session_->Touched(), [&](const auto& Path) { return session_->Selected().contains(Path); }));
        places_->setEnabled(!session_->Saving());
        if (early_ && !session_->Reading()) { early_ = false; if (tabs_->hasFocus()) QTimer::singleShot(0, this, [this] { if (tabs_->hasFocus()) EnsureKeyboardFocusOnView(); }); }
        emit statusChanged();
    }
    void ComicDetailView::readCover()
    {
        const auto Ratio = devicePixelRatioF(); const auto* Book = session_->Single();
        cover_->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Image, fm::style::themeColorsFor(this)[Token::Fg3]).pixmap(40, 40));
        if (!Book || !Book->Ready() || Book->book_.images_.isEmpty()) return;
        const auto Put = [this, Ratio](QImage Image) { if (Image.isNull()) return; Image.setDevicePixelRatio(Ratio); cover_->setPixmap(QPixmap::fromImage(Image)); };
        if (Book->cover_) { Put(DecodePage(Book->cover_->bytes_, CoverSize * Ratio)); return; }
        const int Front = coverOf_.section('|', -2, -2).toInt();
        auto* Watch = new QFutureWatcher<QImage>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Put, For = coverOf_] { Watch->deleteLater(); if (For == coverOf_) Put(Watch->result()); });
        Watch->setFuture(QtConcurrent::run([Path = Book->path_, Entry = Book->book_.images_.value(Front, Book->book_.images_.front()).name_, Bound = CoverSize * Ratio] {
            const auto Read = ReadPage(Path, Entry, Bound); return Read.HasValue() ? Read.Value() : QImage{};
        }));
    }
    void ComicDetailView::addCover()
    {
        const auto* Book = session_->Single(); if (!Book || !Book->Ready()) return;
        const auto Path = Book->path_; QList<CoverOffer> Offers;
        for (const auto& [Service, Title, Url] : finder_->Covers(Path)) Offers << CoverOffer{Service, Title, [Finder = finder_, Url](QObject* Owner, std::function<void(const QByteArray&)> Done) { Finder->LoadPicture(Url, Owner, std::move(Done)); }};
        CoverDialog Ask(*Book, std::move(Offers), window());
        if (Ask.exec() == QDialog::Accepted && Ask.Cover()) session_->SetCover(Path, Ask.Cover());
    }
    void ComicDetailView::pickPage()
    {
        const auto* Book = session_->Single(); if (!Book || !Book->Ready()) return;
        const auto Path = Book->path_; int Front = 0; const auto Now = session_->Pages(Path);
        for (const auto& One : Now) if (One.type_ == "FrontCover") { Front = One.image_; break; }
        PagePicker Ask(*Book, Front, window());
        if (Ask.exec() != QDialog::Accepted || Ask.Chosen() < 0 || Ask.Chosen() == Front) return;
        auto Next = Now;
        for (auto& One : Next) if (One.image_ == Ask.Chosen()) One.type_ = "FrontCover"; else if (One.type_ == "FrontCover") One.type_ = "InnerCover";
        session_->SetPages(Path, Next);
    }
    void ComicDetailView::act()
    {
        if (CurrentTab() != Tab::Match) { Save(); return; }
        if (!match_->CanApply()) return;
        match_->Apply(); ShowTab(Tab::Info); EnsureKeyboardFocusOnView();
    }
    void ComicDetailView::Save() { SaveSelected(*session_, forms(), [this](const QString& Text) { ShowTab(Tab::Info); refused_ = Text; state_->setText(Text); state_->setTone(Label::Danger); }); }
    void ComicDetailView::Commit() { for (auto* Form : forms()) Form->Commit(); }
    void ComicDetailView::showEvent(QShowEvent* Event) { CViewT::showEvent(Event); emit shown(); }
    bool ComicDetailView::event(QEvent* Event)
    {
        // Beside the cover there is no room for a row of buttons in a narrow panel.
        if (Event->type() == QEvent::Resize && covers_) {
            const bool Narrow = width() < 560;
            covers_->setDirection(Narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight); pick_->setText(Narrow ? tr("쪽 고르기…") : tr("표지로 쓸 쪽 고르기…"));
        }
        return KeepFileKeys(Event) || CViewT::event(Event);
    }
    bool ComicDetailView::RequestClose(QStringList* Thrown)
    {
        if (released_) return true;
        Commit();
        return LeaveSession(this, *session_, Thrown);
    }
    QString ComicDetailView::StatusLeft() const { return session_->Selected().isEmpty() ? tr("만화 정보") : tr("파일 %1개").arg(session_->Selected().size()); }
    QString ComicDetailView::StatusRight() const { const auto Count = session_->Touched().size(); return Count ? tr("저장하지 않은 파일 %1개").arg(Count) : QString{}; }
    void ComicDetailView::EnsureKeyboardFocusOnView() const
    {
        const auto Forms = forms();
        if (CurrentTab() == Tab::Match && stack_->isVisible() && match_->Bar()->Words()->isEnabled()) { match_->Bar()->Words()->setFocus(); return; }
        if (CurrentTab() == Tab::Info && !Forms.isEmpty() && stack_->isVisible() && InputFor(Key::Series)->Editor()->isEnabled()) { Forms.front()->FocusFirst(); return; }
        if (stack_->isVisible() && stack_->currentWidget()->focusProxy()) { stack_->currentWidget()->setFocus(); return; }
        early_ = session_->Reading(); tabs_->setFocus();
    }
    void ComicDetailView::ApplyColorScheme(const TyColorScheme&) { update(); coverOf_.clear(); refresh(); }
}
