#include "stdafx.h"
#include "comicBrowser.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFields.hpp"
#include "comicPanes.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDesktopServices>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>
#include <fmstyle/Glyphs.h>
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Glyph.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicBrowser, "hc.comic.browser")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr int SideWidth = 368, ListWidth = 240, PatienceMs = 25000;
        QString CountText(const FoundWork& Work)
        {
            const int Count = Work.count_.value_or(Work.highest_); if (Count <= 0) return {};
            return (Work.chapters_ ? QObject::tr("%1화") : QObject::tr("%1권")).arg(Count) + (Work.complete_ ? QObject::tr(" 완결") : QString{});
        }
        QScrollArea* Scrolled(QWidget* Content)
        {
            auto* Out = new QScrollArea; Out->setFrameShape(QFrame::NoFrame); Out->setWidgetResizable(true); Out->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); Out->setFocusPolicy(Qt::NoFocus);
            Out->setWidget(Content); Out->viewport()->setAutoFillBackground(false); Content->setAutoFillBackground(false); return Out;
        }
    }

    ComicBrowser::ComicBrowser(QWidget* Surface, Sender Send, QWidget* Parent) : QDialog(Parent), send_(std::move(Send)), surface_(Surface)
    {
        setObjectName("comicBrowser"); setWindowTitle(tr("리디북스에서 고르기")); setWindowFlags(windowFlags() | Qt::WindowMinMaxButtonsHint);
        const auto Room = (Parent ? Parent->screen() : screen())->availableGeometry().size(); resize(QSize(1200, 868).boundedTo(Room * .92)); setMinimumSize(760, 480);
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        auto* Bar = new ComicBand(Token::Win, ComicBand::Edge::Bottom); Bar->setFixedHeight(49); auto* Tools = new QHBoxLayout(Bar); Tools->setContentsMargins(16, 8, 16, 9); Tools->setSpacing(8);
        const auto Tool = [&](glyph::Glyph Glyph, const QString& Name, const char* Id, const QString& Type) {
            auto* Out = new Button; Out->setObjectName(Id); Out->setGlyph(Glyph); Out->setRole(Button::Subtle); Out->setFixedSize(32, 32); Out->setToolTip(Name); Out->setAccessibleName(Name); Tools->addWidget(Out);
            connect(Out, &Button::clicked, this, [this, Type] { send_({{"type", Type}}); }); return Out; };
        back_ = Tool(glyph::Back, tr("뒤로"), "comicBack", "back"); forward_ = Tool(glyph::Forward, tr("앞으로"), "comicForward", "forward"); reload_ = Tool(glyph::Refresh, tr("새로 고침"), "comicReload", "reload");
        address_ = new QLineEdit; address_->setObjectName("comicAddress"); address_->setAccessibleName(tr("주소")); address_->setPlaceholderText(tr("리디북스 주소나 찾을 말")); address_->setMinimumHeight(32);
        QPixmap Globe(QSize(16, 16) * devicePixelRatioF()); Globe.setDevicePixelRatio(devicePixelRatioF()); Globe.fill(Qt::transparent);
        { QPainter Paint(&Globe); Paint.setRenderHint(QPainter::Antialiasing); fm::style::paintMenuIcon(&Paint, u"globe", QRectF(0, 0, 16, 16), fm::style::themeColorsFor(this)[Token::Fg2]); }
        address_->addAction(QIcon(Globe), QLineEdit::LeadingPosition); Tools->addWidget(address_, 1);
        auto* Outside = new Button(tr("기본 브라우저로 열기")); Outside->setObjectName("comicOutside"); Outside->setMinimumHeight(32); Tools->addWidget(Outside); Root->addWidget(Bar);
        progress_ = new ProgressBar; progress_->setThickness(ProgressBar::ThinBar); progress_->setTextVisible(false); progress_->setRange(0, 0); progress_->setFixedHeight(3); progress_->hide();

        auto* Body = new QHBoxLayout; Body->setContentsMargins(0, 0, 0, 0); Body->setSpacing(0); Root->addLayout(Body, 1);
        side_ = new ComicBand(Token::Surface, ComicBand::Edge::None); side_->setFixedWidth(ListWidth); auto* Left = new QVBoxLayout(side_); Left->setContentsMargins(16, 16, 8, 16); Left->setSpacing(8);
        listHead_ = new Label({}, Label::Meta); listHead_->setObjectName("comicWorksHead"); works_ = new QListWidget; works_->setObjectName("comicWorks"); works_->setAccessibleName(tr("고를 작품")); works_->setFrameShape(QFrame::NoFrame); works_->setWordWrap(false);
        Left->addWidget(new Label(tr("고를 작품"), Label::Heading)); Left->addWidget(listHead_); Left->addWidget(works_, 1); Body->addWidget(side_); side_->hide();
        auto* Middle = new QVBoxLayout; Middle->setContentsMargins(0, 0, 0, 0); Middle->setSpacing(0); Middle->addWidget(progress_); Surface->setMinimumSize(200, 200); Middle->addWidget(Surface, 1); Body->addLayout(Middle, 1);

        auto* Line = new QFrame; Line->setFrameShape(QFrame::VLine); Line->setFixedWidth(1); Body->addWidget(Line);
        auto* Panel = new ComicBand(Token::Surface, ComicBand::Edge::None); Panel->setFixedWidth(SideWidth - 1); auto* Right = new QVBoxLayout(Panel); Right->setContentsMargins(0, 0, 0, 16); Right->setSpacing(8); Body->addWidget(Panel);
        auto* Texts = new QWidget; auto* Column = new QVBoxLayout(Texts); Column->setContentsMargins(16, 16, 16, 0); Column->setSpacing(4);
        Column->addWidget(new Label(tr("이 페이지에서 읽은 값"), Label::Heading));
        auto* State = new QHBoxLayout; State->setSpacing(8); icon_ = new QLabel; icon_->setFixedSize(16, 16); state_ = new Label({}, Label::Body); state_->setObjectName("comicPageState"); state_->setWordWrap(true); State->addWidget(icon_, 0, Qt::AlignTop); State->addWidget(state_, 1); Column->addLayout(State); Column->addSpacing(8);
        facts_ = new QWidget; auto* Grid = new QGridLayout(facts_); Grid->setContentsMargins(0, 0, 0, 0); Grid->setHorizontalSpacing(8); Grid->setVerticalSpacing(4); Grid->setColumnMinimumWidth(0, 104); Grid->setColumnStretch(1, 1);
        for (const auto& Name : {tr("작품"), tr("글 · 그림"), tr("글"), tr("그림"), tr("번역"), tr("출판사"), tr("권수"), tr("장르"), tr("키워드"), tr("이용 연령"), tr("책 소개")}) {
            auto* Head = new Label(Name, Label::Description); auto* Value = new Label({}, Label::Body); Value->setWordWrap(true); Value->setTextInteractionFlags(Qt::TextSelectableByMouse); const int Row = int(rows_.size()); Grid->addWidget(Head, Row, 0, Qt::AlignTop); Grid->addWidget(Value, Row, 1); rows_.append(std::pair(Head, Value));
        }
        Column->addWidget(facts_); Column->addSpacing(8);
        match_ = new Label({}, Label::Description); match_->setObjectName("comicMatchText"); match_->setWordWrap(true); auto* Box = new ComicBand(Token::Foot, ComicBand::Edge::None); auto* Inside = new QHBoxLayout(Box); Inside->setContentsMargins(16, 8, 16, 8); Inside->addWidget(match_); Column->addWidget(Box);
        volumeHead_ = new Label(tr("권별 값"), Label::Heading); volumes_ = new Label({}, Label::Body); volumes_->setObjectName("comicVolumesRead"); volumeHint_ = new Label(tr("출간일과 ISBN은 권별 페이지를 직접 열 때 읽습니다. 열지 않은 권은 비워 둡니다."), Label::Help); volumeHint_->setWordWrap(true);
        Column->addSpacing(8); Column->addWidget(volumeHead_); Column->addWidget(volumes_); Column->addWidget(volumeHint_); Column->addStretch(); Right->addWidget(Scrolled(Texts), 1);
        auto* Below = new QVBoxLayout; Below->setContentsMargins(16, 0, 16, 0); Below->setSpacing(16); auto* Promise = new Label(tr("읽은 값은 “이 작품 사용”을 누를 때만 넘깁니다. 로그인 정보와 쿠키는 읽지 않습니다."), Label::Help); Promise->setWordWrap(true); Below->addWidget(Promise);
        auto* Actions = new QHBoxLayout; Actions->setSpacing(8); cancel_ = new Button(tr("취소")); skip_ = new Button(tr("이 작품 건너뛰기")); skip_->setObjectName("comicSkip"); use_ = new Button; use_->setObjectName("comicUse"); use_->setRole(Button::Primary);
        for (auto* One : {cancel_, skip_, use_}) { One->setMinimumHeight(32); Actions->addWidget(One, 1); } Below->addLayout(Actions); Right->addLayout(Below);

        connect(cancel_, &Button::clicked, this, &QDialog::reject); connect(use_, &Button::clicked, this, &ComicBrowser::take); connect(skip_, &Button::clicked, this, [this] { if (at_ < subjects_.size()) { subjects_[at_].state_ = Subject::State::Skipped; emit skipped(at_); next(); } });
        connect(Outside, &Button::clicked, this, [this] { if (url_.isValid()) QDesktopServices::openUrl(url_); }); connect(address_, &QLineEdit::returnPressed, this, &ComicBrowser::enter);
        connect(works_, &QListWidget::currentRowChanged, this, [this](int Row) { if (Row >= 0 && Row != at_) go(Row); });
        patience_.setSingleShot(true); patience_.setInterval(PatienceMs); connect(&patience_, &QTimer::timeout, this, [this] { if (quiet_) emit blocked(RidiPage::Kind::Other); });
        // Enter in the address line opens a page, no button.
        for (auto* One : findChildren<QPushButton*>()) One->setAutoDefault(false);
        refresh();
    }
    void ComicBrowser::showEvent(QShowEvent* Event) { QDialog::showEvent(Event); surface_->setFocus(); }
    void ComicBrowser::Open(QList<Subject> Subjects)
    {
        quiet_ = false; patience_.stop(); subjects_ = std::move(Subjects); if (subjects_.isEmpty()) return;
        side_->setVisible(subjects_.size() > 1); skip_->setVisible(subjects_.size() > 1); cancel_->setVisible(subjects_.size() == 1);
        int First = 0; while (First < subjects_.size() - 1 && subjects_[First].state_ != Subject::State::Open) ++First;
        go(First);
    }
    void ComicBrowser::ReadSearch(const Subject& Wanted) { subjects_ = {Wanted}; quiet_ = true; at_ = 0; books_.clear(); patience_.start(); open(RidiSearch(Wanted.query_)); }
    void ComicBrowser::go(int Subject)
    {
        at_ = Subject; books_.clear(); page_ = {}; const auto& Now = subjects_[at_];
        list(); open(Now.page_.isValid() && IsRidi(Now.page_) ? Now.page_ : RidiSearch(Now.query_));
    }
    void ComicBrowser::open(const QUrl& Url)
    {
        url_ = Url; page_ = {}; message_.clear(); loading_ = true; again_.clear(); address_->setText(Url.toDisplayString());
        send_({{"type", "reader"}, {"script", RidiReader()}}); send_({{"type", "open"}, {"url", Url.toString(QUrl::FullyEncoded)}}); refresh();
    }
    void ComicBrowser::enter()
    {
        const auto Text = address_->text().trimmed(); if (Text.isEmpty()) return;
        const QUrl Url(Text.contains("ridibooks.com") && !Text.contains("://") ? QStringLiteral("https://") + Text : Text);
        if (IsRidi(Url)) open(Url); else if (Text.contains("://")) { message_ = tr("리디북스 주소만 열 수 있습니다. 다른 사이트는 기본 브라우저에서 여세요."); refresh(); } else open(RidiSearch(Text));
        surface_->setFocus();
    }

    void ComicBrowser::Report(const QJsonObject& Message)
    {
        const auto Type = Message["type"].toString();
        if (Type == "escape") { reject(); return; }
        if (Type == "link") { QDesktopServices::openUrl(QUrl(Message["url"].toString())); return; }
        if (Type == "error") { loading_ = false; message_ = Message["message"].toString(); page_ = {}; if (quiet_) { patience_.stop(); emit blocked(RidiPage::Kind::Other); return; } refresh(); return; }
        if (Type == "loading") { loading_ = Message["on"].toBool(); if (loading_) { page_ = {}; message_.clear(); } else if (!Message["ok"].toBool()) message_ = tr("페이지를 열지 못했습니다. 인터넷 연결을 확인하고 새로 고치세요."); refresh(); return; }
        if (Type == "url") { url_ = QUrl(Message["url"].toString()); page_ = {}; if (!address_->hasFocus()) address_->setText(url_.toDisplayString()); refresh(); return; }
        if (Type != "page") return;
        loading_ = false; back_->setEnabled(Message["back"].toBool()); forward_->setEnabled(Message["forward"].toBool());
        url_ = QUrl(Message["url"].toString()); if (!address_->hasFocus()) address_->setText(url_.toDisplayString());
        read(url_, Message["values"].toObject());
    }
    void ComicBrowser::read(const QUrl& Url, const QJsonObject& Values)
    {
        page_ = ParseRidi(Url, Values);
        // The site showed the book without loading its page. The data comes with a load, once.
        if (page_.stale_ && again_ != Url) { again_ = Url; loading_ = true; send_({{"type", "reload"}}); refresh(); return; }
        if (quiet_) {
            patience_.stop();
            if (page_.kind_ == RidiPage::Kind::Search) emit results(page_.books_); else emit blocked(page_.kind_);
            return;
        }
        if (page_.kind_ == RidiPage::Kind::Work && !page_.books_.isEmpty()) {
            // Another volume of the same work adds its date and number.
            if (books_.isEmpty() || books_.first().url_ != page_.books_.first().url_) books_ = page_.books_;
            else for (const auto& One : std::as_const(page_.books_)) {
                const auto Known = std::ranges::find_if(books_, [&](const FoundBook& Book) { return Book.volume_ == One.volume_ && Book.id_ == One.id_; });
                if (Known == books_.end()) books_ << One; else if (Known->date_.isEmpty() && Known->isbn_.isEmpty() && One.volume_) *Known = One;
            }
        }
        refresh();
    }
    void ComicBrowser::take()
    {
        if (page_.kind_ != RidiPage::Kind::Work || books_.isEmpty() || at_ >= subjects_.size()) return;
        subjects_[at_].state_ = Subject::State::Used; emit used(at_, books_); next();
    }
    void ComicBrowser::next()
    {
        for (int Step = 1; Step <= subjects_.size(); ++Step) { const int At = (at_ + Step) % int(subjects_.size()); if (subjects_[At].state_ == Subject::State::Open) { go(At); return; } }
        accept();
    }

    void ComicBrowser::list()
    {
        const QSignalBlocker Block(works_); works_->clear(); int Done = 0;
        for (int I = 0; I < subjects_.size(); ++I) {
            const auto& One = subjects_[I]; Done += One.state_ != Subject::State::Open;
            const auto State = I == at_ ? tr("지금 고르는 중") : One.state_ == Subject::State::Used ? tr("골랐음") : One.state_ == Subject::State::Skipped ? tr("건너뜀") : tr("남음");
            auto* Item = new QListWidgetItem(One.title_ + '\n' + One.detail_ + QStringLiteral(" · ") + State, works_); Item->setSizeHint({0, 48}); Item->setToolTip(Item->text());
        }
        works_->setCurrentRow(at_); listHead_->setText(tr("%1개 중 %2개 완료").arg(subjects_.size()).arg(Done));
        setWindowTitle(subjects_.size() > 1 ? tr("리디북스에서 고르기 · 작품 %1 / %2").arg(at_ + 1).arg(subjects_.size()) : tr("리디북스에서 고르기"));
        bool More = false; for (int I = 0; I < subjects_.size(); ++I) More |= I != at_ && subjects_[I].state_ == Subject::State::Open;
        use_->setText(More ? tr("이 작품 사용하고 다음") : tr("이 작품 사용"));
    }
    void ComicBrowser::refresh()
    {
        using Kind = RidiPage::Kind; const bool Work = !loading_ && page_.kind_ == Kind::Work && !books_.isEmpty();
        const auto Text = !message_.isEmpty() ? message_ : loading_ ? tr("페이지를 여는 중…") : Work ? tr("작품 페이지입니다") : page_.kind_ == Kind::Search ? tr("검색 결과 페이지입니다. 작품을 누르면 값을 읽습니다.")
            : page_.kind_ == Kind::Adult ? tr("성인 확인이 필요한 작품입니다. 페이지에서 로그인하고 확인하면 값을 읽습니다.") : page_.kind_ == Kind::Check ? tr("리디북스가 사람 확인을 요청했습니다. 페이지에서 직접 확인하세요. HC가 대신 통과하지 않습니다.") : url_.isValid() ? tr("작품 페이지가 아닙니다. 작품을 찾아 누르세요.") : QString{};
        state_->setText(Text); progress_->setVisible(loading_); const bool Warning = !message_.isEmpty() || page_.kind_ == Kind::Adult || page_.kind_ == Kind::Check;
        const auto& Colors = fm::style::themeColorsFor(this); icon_->setVisible(!Text.isEmpty()); icon_->setPixmap(fm::style::glyphIcon(Work ? fm::style::Glyph::CheckCircle : Warning ? fm::style::Glyph::Warning : fm::style::Glyph::Info, Colors[Work ? Token::Ok : Warning ? Token::Warn : Token::Fg2], 16).pixmap(16, 16));
        QStringList Values; for (int I = 0; I < rows_.size(); ++I) Values << QString{};
        QString Match, Read;
        if (Work) if (auto Works = GroupWorks(books_); !Works.isEmpty()) {
            auto& One = Works.first(); const auto Value = [&](Key Id) { return One.values_.value(Id).text_; }; const auto Writer = Value(Key::Writer), Penciller = Value(Key::Penciller); const bool Same = !Writer.isEmpty() && Writer == Penciller;
            auto About = Value(Key::Summary).simplified(); if (About.size() > 90) About = About.left(90).trimmed() + QStringLiteral("…");
            auto Age = Value(Key::AgeRating); for (const auto& Choice : ChoicesOf(Key::AgeRating)) if (Choice.value_ == Age) Age = Choice.label_;
            Values = {One.title_, Same ? Writer : QString{}, Same ? QString{} : Writer, Same ? QString{} : Penciller, Value(Key::Translator), Value(Key::Publisher), CountText(One), Value(Key::Genre), Value(Key::Tags), Age, About};
            const auto& Subject = subjects_[at_]; Compare(One, Subject.wanted_);
            Match = tr("고른 파일: %1.").arg(Subject.files_) + ' ' + (One.score_ >= 100 ? tr("제목, 작가, 권수가 모두 같습니다.") : tr("일치율 %1%: %2").arg(One.score_).arg(One.reason_));
            int Opened = 0, Last = 0; for (const auto& Book : std::as_const(books_)) if (Book.volume_ && (!Book.date_.isEmpty() || !Book.isbn_.isEmpty())) { ++Opened; Last = Book.id_ == page_.id_ ? *Book.volume_ : Last ? Last : *Book.volume_; }
            const int All = One.count_.value_or(One.highest_); if (All > 0) Read = Opened ? (One.chapters_ ? tr("%1화 페이지까지 읽음 · %2 / %3") : tr("%1권 페이지까지 읽음 · %2 / %3")).arg(Last).arg(Opened).arg(All) : tr("읽은 권 없음 · 0 / %1").arg(All);
        }
        for (int I = 0; I < rows_.size(); ++I) { rows_[I].second->setText(Values[I]); for (auto* One : {rows_[I].first, rows_[I].second}) One->setVisible(!Values[I].isEmpty()); }
        match_->setText(Match); match_->parentWidget()->setVisible(!Match.isEmpty()); volumes_->setText(Read); for (QWidget* One : {static_cast<QWidget*>(volumeHead_), static_cast<QWidget*>(volumes_), static_cast<QWidget*>(volumeHint_)}) One->setVisible(!Read.isEmpty());
        use_->setEnabled(Work); reload_->setEnabled(!loading_); if (use_->text().isEmpty()) use_->setText(tr("이 작품 사용"));
    }
}
