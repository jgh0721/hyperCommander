#include "stdafx.h"
#include "comicMatch.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicForm.hpp"
#include "comicTable.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QFileIconProvider>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QScopedValueRollback>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QStyleOption>
#include <QVBoxLayout>
#include <set>
#include <fmstyle/Glyphs.h>
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicMatch, "hc.comic.match")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr int CandidateHeight = 56, CardHeight = 76, HeaderHeight = 32, ScoreBar = 48;
        QColor Shade(const QWidget* Of, Token Name) { return fm::style::themeColorsFor(Of)[Name]; }
        QFont Small(const QWidget* Of) { auto Out = Of->font(); Out.setPixelSize(12); return Out; }

        class CandidatePainter final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
            {
                const auto* List = static_cast<const CandidateList*>(parent());
                return List->Kind() == CandidateList::Look::Cards ? List->gridSize() : QSize(100, CandidateHeight);
            }
            void paint(QPainter* Paint, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                const auto* List = static_cast<const CandidateList*>(parent()); const auto& Work = List->At(Index.row());
                const bool Cards = List->Kind() == CandidateList::Look::Cards, On = Index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
                const bool Square = fm::style::squareCorners(fm::style::themeColorsFor(List)); const auto Accent = Shade(List, Token::Accent), Line = Shade(List, Token::Line);
                Paint->save(); Paint->setRenderHint(QPainter::Antialiasing);
                auto Box = QRectF(Option.rect); if (Cards) Box.adjust(Index.row() % 2 ? 4 : 0, 0, Index.row() % 2 ? 0 : -4, -8);
                const auto Frame = Box.adjusted(.5, .5, -.5, -.5); const qreal Radius = Square ? 0 : Cards ? 6 : 0;
                // The pages have different backgrounds, the table does not.
                if (List->Kind() == CandidateList::Look::Table && !On) Paint->fillRect(Option.rect, Shade(List, Token::Surface));
                if (Cards || On) {
                    Paint->setPen(On ? QPen(Accent, Cards ? 1 : 2) : QPen(Line)); Paint->setBrush(On ? Shade(List, Token::AccentSoft) : Shade(List, Token::Surface));
                    Paint->drawRoundedRect(On && !Cards ? Box.adjusted(1, 1, -1, -1) : Frame, Radius, Radius);
                }
                if (!Cards && !On && Index.row() + 1 < Index.model()->rowCount()) { Paint->setPen(Line); Paint->drawLine(Frame.bottomLeft(), Frame.bottomRight()); }
                if (List->hasFocus() && List->currentIndex() == Index && !On) { Paint->setBrush(Qt::NoBrush); Paint->setPen(QPen(Shade(List, Token::Focus), 1, Qt::DotLine)); Paint->drawRect(Box.adjusted(2.5, 2.5, -2.5, -2.5)); }

                const QSizeF Size = Cards ? QSizeF(40, 57) : QSizeF(32, 46); const QRectF Place(Box.left() + (List->Marks() ? 40 : 9), Box.top() + (Box.height() - Size.height()) / 2, Size.width(), Size.height());
                if (List->Marks()) {
                    QStyleOptionButton Mark; Mark.palette = Option.palette; Mark.rect = QRect(int(Box.left()) + 16, int(Box.center().y()) - 8, 16, 16); Mark.state = QStyle::State_Enabled | (On ? QStyle::State_On : QStyle::State_Off);
                    List->style()->drawPrimitive(QStyle::PE_IndicatorRadioButton, &Mark, Paint, List);
                }
                QPainterPath Clip; Clip.addRoundedRect(Place, Square ? 0 : 2, Square ? 0 : 2);
                if (const auto Picture = List->Cover(Index.row()); !Picture.isNull()) {
                    Paint->save(); Paint->setClipPath(Clip); Paint->setRenderHint(QPainter::SmoothPixmapTransform);
                    const auto Fit = QSizeF(Picture.size()).scaled(Size, Qt::KeepAspectRatioByExpanding); Paint->drawPixmap(QRectF(Place.center() - QPointF(Fit.width() / 2, Fit.height() / 2), Fit), Picture, QRectF(Picture.rect())); Paint->restore();
                } else { Paint->fillPath(Clip, Shade(List, Token::Foot)); fm::style::glyphIcon(fm::style::Glyph::Image, Shade(List, Token::Fg3), 16).paint(Paint, QRectF(Place.center() - QPointF(8, 8), QSizeF(16, 16)).toRect()); }

                const auto Name = Option.font, Little = Small(List); const QFontMetricsF Large(Name), Tiny(Little);
                const qreal Left = Place.right() + 9, Right = Box.right() - 9;
                const auto Text = [&](const QFont& Font, const QFontMetricsF& Size, Token Colour, qreal X, qreal Y, qreal End, const QString& What) {
                    if (End <= X) return; Paint->setFont(Font); Paint->setPen(Shade(List, Colour)); Paint->drawText(QRectF(X, Y, End - X, Size.height()), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, Size.elidedText(What, Qt::ElideRight, End - X)); };
                const auto Score = [&](qreal X, qreal Y) {
                    const auto Value = QObject::tr("%1%").arg(Work.score_); const qreal Wide = Large.horizontalAdvance(QStringLiteral("100%"));
                    Text(Name, Large, Token::Fg, X, Y, X + Wide + 2, Value);
                    const QRectF Track(X + Wide + 9, Y + Large.height() / 2 - 2, ScoreBar, 4); const qreal Round = Square ? 0 : 2;
                    Paint->setPen(Qt::NoPen); Paint->setBrush(Shade(List, Token::Line)); Paint->drawRoundedRect(Track, Round, Round);
                    // The colour repeats the number, it is not the only sign.
                    Paint->setBrush(Shade(List, Work.score_ >= 90 ? Token::Ok : Work.score_ >= 60 ? Token::Warn : Token::Danger)); Paint->drawRoundedRect(QRectF(Track.topLeft(), QSizeF(Track.width() * Work.score_ / 100, 4)), Round, Round);
                };
                const auto Title = Work.title_ + (Work.chapters_ ? QObject::tr(" [연재]") : QString{});
                if (Cards) {
                    const qreal Top = Box.top() + (Box.height() - 2 * Large.height() - Tiny.height()) / 2;
                    Text(Name, Large, Token::Fg, Left, Top, Right, Title); Text(Little, Tiny, Token::Fg2, Left, Top + Large.height(), Right, Work.Detail(false)); Score(Left, Top + Large.height() + Tiny.height());
                } else {
                    // The second column starts where the header puts it.
                    const qreal Half = Box.left() + std::max(Box.width() * .5, Box.width() - (List->Marks() ? 321 : 201)); const qreal Top = Box.top() + (Box.height() - Large.height() - Tiny.height()) / 2;
                    Text(Name, Large, Token::Fg, Left, Top, Half - 8, Title); Text(Little, Tiny, Token::Fg2, Left, Top + Large.height(), Half - 8, Work.Detail());
                    Score(Half, Top); Text(Little, Tiny, Token::Fg2, Half, Top + Large.height(), Right, Work.reason_);
                }
                Paint->restore();
            }
        };

        // A light header, as the ones of the tables.
        class ResultHeader final : public QWidget
        {
        public:
            explicit ResultHeader(QWidget* Parent) : QWidget(Parent) { setFixedHeight(HeaderHeight); }
            QString left_;
            bool whole_ = false;
        protected:
            void paintEvent(QPaintEvent*) override
            {
                QPainter Paint(this); Paint.setRenderHint(QPainter::Antialiasing); const auto& Colors = fm::style::themeColorsFor(this); const qreal Radius = fm::style::squareCorners(Colors) ? 0 : 6;
                QPainterPath Shape; const auto Box = QRectF(rect()).adjusted(.5, .5, -.5, 0); Shape.moveTo(Box.bottomLeft()); Shape.lineTo(Box.left(), Box.top() + Radius);
                if (Radius) Shape.quadTo(Box.topLeft(), {Box.left() + Radius, Box.top()});
                Shape.lineTo(Box.right() - Radius, Box.top()); if (Radius) Shape.quadTo(Box.topRight(), {Box.right(), Box.top() + Radius});
                Shape.lineTo(Box.bottomRight()); Paint.setBrush(Colors[Token::Head]); Paint.setPen(Colors[Token::Line]); Paint.drawPath(Shape);
                const int Half = std::max(width() / 2, width() - (whole_ ? 321 : 201)); Paint.setPen(Colors[Token::Fg]); Paint.drawText(QRect(17, 0, Half - 25, height()), Qt::AlignVCenter, left_); Paint.drawText(QRect(Half, 0, width() - Half, height()), Qt::AlignVCenter, whole_ ? QObject::tr("일치율과 이유") : QObject::tr("일치율"));
                Paint.setPen(Colors[Token::Line]); Paint.drawLine(QPointF(Half - 8.5, 1), QPointF(Half - 8.5, height()));
            }
        };

        void StyleTable(QTableWidget* Table)
        {
            DressTable(Table); Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
            Table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); Table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
        // The page scrolls, not the table.
        void FitTable(QTableWidget* Table) { Table->setFixedHeight(TableHeight(Table, Table->rowCount())); }
    }

    FinderBar::FinderBar(ComicFinder* Finder, QWidget* Parent) : QWidget(Parent), finder_(Finder)
    {
        setObjectName("comicFinderBar");
        auto* Lines = new QGridLayout(this); Lines->setContentsMargins(0, 0, 0, 0); Lines->setSpacing(8);
        words_ = new QLineEdit; words_->setObjectName("comicWords"); words_->setAccessibleName(tr("찾을 말")); words_->setPlaceholderText(tr("제목과 작가")); words_->setMinimumHeight(32); words_->setClearButtonEnabled(false);
        words_->addAction(fm::style::glyphIcon(fm::style::Glyph::Search, Shade(this, Token::Fg2), 16), QLineEdit::LeadingPosition);
        where_ = new QComboBox; where_->setObjectName("comicWhere"); where_->setAccessibleName(tr("찾을 곳")); where_->setFixedWidth(120); where_->setMinimumHeight(32); where_->addItems({tr("공식 API"), tr("리디북스")});
        find_ = new Button(tr("찾기")); find_->setObjectName("comicFind"); find_->setMinimumHeight(32); find_->setMinimumWidth(64);
        arrange(false); setTabOrder(words_, where_); setTabOrder(where_, find_);
        connect(find_, &Button::clicked, this, &FinderBar::Start);
        connect(where_, &QComboBox::activated, this, [this](int At) { finder_->SetWhere(At ? ComicSettings::Finder::Ridi : ComicSettings::Finder::Services); });
        connect(finder_, &ComicFinder::changed, this, &FinderBar::refresh); refresh();
    }
    void FinderBar::arrange(bool Narrow)
    {
        if (narrow_ == Narrow) return;
        narrow_ = Narrow; auto* Lines = static_cast<QGridLayout*>(layout()); for (QWidget* One : {static_cast<QWidget*>(words_), static_cast<QWidget*>(where_), static_cast<QWidget*>(find_)}) Lines->removeWidget(One);
        Lines->addWidget(words_, 0, 0, 1, Narrow ? 3 : 1); Lines->addWidget(where_, Narrow, Narrow ? 0 : 1); Lines->addWidget(find_, Narrow, Narrow ? 1 : 2);
        Lines->setColumnStretch(0, !Narrow); Lines->setColumnStretch(2, Narrow); updateGeometry();
    }
    void FinderBar::resizeEvent(QResizeEvent* Event) { QWidget::resizeEvent(Event); arrange(width() < 360); }
    void FinderBar::Start() { shown_ = words_->text().simplified(); words_->setModified(false); finder_->Search(shown_); }
    void FinderBar::refresh()
    {
        const bool One = finder_->OneWork(); const auto Text = One ? finder_->Query() : QString{};
        // What the user types stays until another book is selected.
        if (Text != shown_ && !(One && words_->hasFocus() && words_->isModified() && Text.isEmpty())) { shown_ = Text; words_->setText(Text); }
        words_->setEnabled(One); where_->setEnabled(One); find_->setEnabled(One && finder_->Now() != ComicFinder::State::Searching);
        words_->setPlaceholderText(One ? tr("제목과 작가") : tr("한 작품만 선택하면 찾을 수 있습니다"));
        const int At = finder_->Where() == ComicSettings::Finder::Ridi ? 1 : 0; if (where_->currentIndex() != At) where_->setCurrentIndex(At);
    }
    void FinderBar::keyPressEvent(QKeyEvent* Event)
    {
        // Enter looks up here; everywhere else in the forms it saves.
        if ((Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) && !(Event->modifiers() & ~Qt::KeypadModifier) && words_->hasFocus()) { if (find_->isEnabled()) Start(); Event->accept(); return; }
        QWidget::keyPressEvent(Event);
    }

    CandidateList::CandidateList(ComicFinder* Finder, Look Kind, QWidget* Parent) : QListView(Parent), finder_(Finder), look_(Kind), model_(new QStandardItemModel(this))
    {
        setObjectName("comicCandidates"); setAccessibleName(tr("후보")); setModel(model_); setItemDelegate(new CandidatePainter(this)); setFrameShape(QFrame::NoFrame);
        setEditTriggers(NoEditTriggers); setSelectionMode(NoSelection); setVerticalScrollMode(ScrollPerPixel); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); viewport()->setAutoFillBackground(false); setMouseTracking(true);
        if (Kind == Look::Cards) { setViewMode(IconMode); setMovement(Static); setFlow(LeftToRight); setWrapping(true); setResizeMode(Adjust); setSpacing(0); }
        else setViewportMargins(1, Kind == Look::Table ? 0 : 1, 1, 1);
        connect(this, &QListView::clicked, this, [this](const QModelIndex& At) { emit chosen(At.row()); });
        connect(finder_, &ComicFinder::coverLoaded, viewport(), qOverload<>(&QWidget::update));
    }
    void CandidateList::Refresh()
    {
        works_ = finder_->Works(); const int Chosen = finder_->Chosen(), Current = currentIndex().row();
        const int Before = model_->rowCount(); model_->setRowCount(int(works_.size())); model_->setColumnCount(1);
        for (int I = 0; I < works_.size(); ++I) {
            const auto At = model_->index(I, 0); const auto& Work = works_[I];
            // The text is for screen readers and the search by typing.
            model_->setData(At, tr("%1, %2, 일치율 %3%, %4").arg(Work.title_, Work.Detail()).arg(Work.score_).arg(Work.reason_), Qt::DisplayRole); model_->setData(At, I == Chosen ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
            model_->setData(At, Work.reason_, Qt::ToolTipRole);
        }
        if (Chosen >= 0 && Chosen != Current) setCurrentIndex(model_->index(Chosen, 0)); else if (!currentIndex().isValid() && !works_.isEmpty()) setCurrentIndex(model_->index(0, 0));
        grid(); if (Before != works_.size()) updateGeometry();
        viewport()->update();
    }
    QSize CandidateList::sizeHint() const
    {
        const int Count = std::max(1, int(works_.size()));
        if (look_ == Look::Cards) return {400, CardHeight + 8};
        return {400, CandidateHeight * std::min(Count, look_ == Look::Rows ? 2 : 4) + (look_ == Look::Table ? 1 : 2)};
    }
    void CandidateList::grid() { if (look_ == Look::Cards) { const QSize Size(std::max(120, viewport()->width() / 2), CardHeight + 8); if (gridSize() != Size) setGridSize(Size); } }
    void CandidateList::resizeEvent(QResizeEvent* Event) { QListView::resizeEvent(Event); grid(); }
    void CandidateList::keyPressEvent(QKeyEvent* Event)
    {
        const bool Take = Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter || Event->key() == Qt::Key_Space;
        // Enter on the chosen one goes on to the form, which saves.
        if (Take && !(Event->modifiers() & ~Qt::KeypadModifier) && currentIndex().isValid() && (Event->key() == Qt::Key_Space || currentIndex().row() != finder_->Chosen())) { emit chosen(currentIndex().row()); Event->accept(); return; }
        if (Take) { Event->ignore(); return; }
        QListView::keyPressEvent(Event);
    }
    void CandidateList::paintEvent(QPaintEvent* Event)
    {
        QListView::paintEvent(Event);
        if (look_ == Look::Cards) return;
        QPainter Paint(viewport()); Paint.setPen(Shade(this, Token::Line)); const auto Box = viewport()->rect().adjusted(0, look_ == Look::Table ? -2 : 0, -1, -1); Paint.drawRect(Box);
    }

    FinderResults::FinderResults(ComicFinder* Finder, CandidateList::Look Kind, QWidget* Parent) : QWidget(Parent), finder_(Finder)
    {
        setObjectName("comicResults");
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        notice_ = new ComicNotice; notice_->setObjectName("comicFinderNotice"); Root->addWidget(notice_);
        header_ = new ResultHeader(this); Root->addWidget(header_); list_ = new CandidateList(Finder, Kind); Root->addWidget(list_);
        warning_ = new Label({}, Label::Minor); warning_->setObjectName("comicFinderWarning"); warning_->setWordWrap(true); warning_->setContentsMargins(0, 4, 0, 0); Root->addWidget(warning_);
        credit_ = new Label({}, Label::Minor); credit_->setObjectName("comicCredit"); credit_->setTextFormat(Qt::RichText); credit_->setOpenExternalLinks(true); credit_->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard); credit_->setContentsMargins(0, 4, 0, 0); Root->addWidget(credit_);
        count_ = nullptr;
        connect(list_, &CandidateList::chosen, this, [this](int Index) { finder_->Choose(Index, fill_); });
        connect(finder_, &ComicFinder::changed, this, &FinderResults::refresh); refresh();
    }
    void FinderResults::SetMarks(bool On) { list_->SetMarks(On); static_cast<ResultHeader*>(header_)->whole_ = On; header_->update(); }
    void FinderResults::refresh()
    {
        using State = ComicFinder::State; const auto Now = finder_->Now(); const auto Query = finder_->Query();
        const auto Key = QString::number(int(Now)) + '|' + Query + '|' + finder_->Reason() + '|' + finder_->LinkedPage().toString() + '|' + QString::number(finder_->Wanted().volumes_.value(0)) + (later_ ? "l" : "");
        const bool Message = finder_->OneWork() && Now != State::Idle && Now != State::Found && !(Now == State::Check && later_);
        if (Now != State::Check) later_ = false;
        if (Message && Key != shown_) {
            const auto Browser = [this](const QString& Text, bool Primary) {
                auto* Go = notice_->AddButton(Text, Primary, [this] { finder_->OpenBrowser(false); }); Go->setObjectName("comicBrowser");
                QPixmap Globe(QSize(16, 16) * devicePixelRatioF()); Globe.setDevicePixelRatio(devicePixelRatioF()); Globe.fill(Qt::transparent);
                { QPainter Paint(&Globe); Paint.setRenderHint(QPainter::Antialiasing); fm::style::paintMenuIcon(&Paint, u"globe", QRectF(0, 0, 16, 16), Shade(this, Primary ? Token::OnAccent : Token::Fg2)); }
                Go->setIcon(QIcon(Globe)); Go->setIconSize({16, 16}); };
            const auto Manual = [this](const QString& Text) { notice_->AddButton(Text, false, [this] { emit manual(); })->setObjectName("comicManual"); };
            using Kind = ComicNotice::Kind; const bool Ridi = finder_->Where() == ComicSettings::Finder::Ridi;
            switch (Now) {
            case State::Pick: notice_->Present(Kind::Browser, tr("리디북스 페이지에서 작품을 고르세요"), tr("내장 브라우저에 “%1” 검색 결과를 엽니다. 작품 페이지에서 “이 작품 사용”을 누르면 값이 여기에 채워집니다.").arg(Query)); Browser(tr("리디북스에서 고르기"), true); Manual(tr("직접 입력")); break;
            case State::Searching: notice_->Present(Kind::Search, Ridi ? tr("리디북스에서 찾는 중…") : tr("만화규장각과 YES24에서 찾는 중…"), tr("검색어: %1").arg(Query)); notice_->SetProgress(1001); notice_->AddButton(tr("중지"), false, [this] { finder_->Stop(); }); break;
            case State::Nothing: notice_->Present(Kind::Search, Ridi ? tr("리디북스에 같은 작품이 없습니다") : tr("만화규장각과 YES24에 같은 작품이 없습니다"), tr("검색어를 줄이거나 리디북스에서 고르세요. 이름에서 추정한 값만으로도 만들 수 있습니다.")); Browser(tr("리디북스에서 고르기"), false); Manual(tr("추정한 값으로 만들기")); break;
            case State::NoKey: notice_->Present(Kind::Info, tr("공식 API로 찾으려면 키가 필요합니다"), tr("만화규장각이나 YES24에서 받은 키를 온라인 서비스 설정에 넣으세요. 키 없이도 리디북스 페이지에서 고르거나 직접 입력할 수 있습니다.")); Browser(tr("리디북스에서 고르기"), true); notice_->AddButton(tr("온라인 서비스 설정"), false, [this] { emit settingsRequested(); })->setObjectName("comicOnlineSettings"); break;
            case State::Failed: notice_->Present(Kind::Warning, tr("찾지 못했습니다"), finder_->Reason()); notice_->AddButton(tr("다시 찾기"), true, [this, Query] { finder_->Search(Query); }); Browser(tr("리디북스에서 고르기"), false); break;
            case State::Check: notice_->Present(Kind::Warning, tr("리디북스가 사람 확인을 요청했습니다"), tr("브라우저에서 직접 확인을 마치면 계속합니다. HC가 대신 통과하지 않습니다.")); Browser(tr("브라우저에서 확인"), true); notice_->AddButton(tr("나중에"), false, [this] { later_ = true; refresh(); }); break;
            case State::Linked: {
                const auto Volume = finder_->Wanted().volumes_.value(0); const bool Known = IsRidi(finder_->LinkedPage()), Several = finder_->Wanted().volumes_.size() > 1;
                notice_->Present(Kind::Link, Volume && !Several ? tr("%1 %2권으로 연결되어 있습니다").arg(finder_->Wanted().title_).arg(Volume) : tr("%1에 연결되어 있습니다").arg(finder_->Wanted().title_), tr("저장된 상품 주소로 바로 연결했습니다. 찾기와 매칭을 건너뜁니다."));
                if (Known) Browser(tr("리디북스에서 다시 가져오기"), false); else notice_->AddButton(tr("다시 가져오기"), false, [this] { finder_->Unlink(); });
                notice_->AddButton(tr("다른 작품으로 바꾸기"), false, [this] { finder_->Unlink(); }); break;
            }
            default: break;
            }
        }
        shown_ = Message ? Key : QString{};
        const bool Found = finder_->OneWork() && Now == State::Found && !finder_->Works().isEmpty();
        notice_->setVisible(Message); list_->setVisible(Found); header_->setVisible(Found && list_->Kind() == CandidateList::Look::Table);
        if (Found) { list_->Refresh(); static_cast<ResultHeader*>(header_)->left_ = tr("후보 %1개").arg(finder_->Works().size()); header_->update(); }
        const auto Warning = !Found ? QString{} : finder_->Undecided() ? tr("일치율 차이가 5% 미만입니다. 직접 고르세요.") : finder_->Chosen() < 0 ? tr("확실한 후보가 없습니다. 맞는 작품을 고르세요.") : finder_->Reason();
        warning_->setText(Warning); warning_->setTone(finder_->Chosen() < 0 ? Label::Warn : Label::Muted); warning_->setVisible(!Warning.isEmpty());
        // YES24 wants its name and a link to the product beside its values.
        const auto* Work = Found ? finder_->Work() : nullptr; QString Credit;
        if (Work) {
            const auto Numbers = finder_->Wanted().volumes_; auto Page = Work->Address(Numbers.isEmpty() ? std::nullopt : std::optional(Numbers.first()));
            if (Page.isEmpty()) for (const auto& Books : Work->volumes_) for (const auto& Book : Books) if (Page.isEmpty()) Page = Book.url_;
            Credit = tr("출처: %1").arg(Work->services_.join(QStringLiteral(" · ")).toHtmlEscaped()) + (Page.isEmpty() ? QString{} : QStringLiteral(" · <a href=\"%1\">%2</a>").arg(Page.toHtmlEscaped(), tr("상품 페이지 열기")));
        }
        credit_->setText(Credit); credit_->setVisible(!Credit.isEmpty());
        setVisible(Message || Found); updateGeometry(); emit sized();
    }

    NameParts::NameParts(QWidget* Parent) : QWidget(Parent) { setObjectName("comicNameParts"); auto Policy = sizePolicy(); Policy.setHeightForWidth(true); Policy.setHorizontalPolicy(QSizePolicy::Expanding); setSizePolicy(Policy); }
    void NameParts::SetParts(QList<Part> Parts)
    {
        if (Parts == parts_) return;
        parts_ = std::move(Parts); QStringList Texts; for (const auto& One : std::as_const(parts_)) Texts << One.role_ + QStringLiteral(": ") + One.text_;
        setAccessibleName(tr("이름 분석")); setAccessibleDescription(Texts.join(QStringLiteral(", "))); updateGeometry(); update();
    }
    QFont NameParts::big() const { auto Out = font(); Out.setPixelSize(17); return Out; }
    int NameParts::place(int Width, QPainter* Paint) const
    {
        const auto Large = big(), Little = Small(this); const QFontMetrics Up(Large), Down(Little); const int Row = Up.height() + 6 + Down.height(); int X = 0, Y = 0;
        for (const auto& One : parts_) {
            const int Wide = std::min(std::max(Up.horizontalAdvance(One.text_), Down.horizontalAdvance(One.role_)) + 8, std::max(Width, 40));
            if (X && X + Wide > Width) { X = 0; Y += Row + 4; }
            if (Paint) {
                Paint->setFont(Large); Paint->setPen(Shade(this, Token::Fg)); Paint->drawText(QRect(X, Y, Wide, Up.height()), Qt::AlignCenter, Up.elidedText(One.text_, Qt::ElideRight, Wide - 4));
                Paint->fillRect(QRect(X, Y + Up.height() + 1, Wide, 2), Shade(this, Token::Accent)); Paint->setFont(Little); Paint->setPen(Shade(this, Token::Fg2)); Paint->drawText(QRect(X, Y + Up.height() + 5, Wide, Down.height()), Qt::AlignCenter, One.role_);
            }
            X += Wide + 4;
        }
        return Y + Row;
    }
    QSize NameParts::sizeHint() const { return {400, place(width() > 60 ? width() : 400, nullptr)}; }
    int NameParts::heightForWidth(int Width) const { return place(Width, nullptr); }
    void NameParts::paintEvent(QPaintEvent*) { QPainter Paint(this); place(width(), &Paint); }

    QList<NameParts::Part> PartsOf(const QList<const BookItem*>& Books)
    {
        QList<NameParts::Part> Out; if (Books.isEmpty() || !Books.first()->Ready()) return Out;
        const auto& Name = Books.first()->name_; const auto From = [](bool Folder) { return Folder ? QObject::tr(" · 폴더") : QString{}; };
        const auto Files = WantedOf([&] { QList<BookName> Names; for (const auto* Book : Books) if (Book->Ready()) Names << Book->name_; return Names; }());
        if (!Name.authors_.isEmpty()) Out << NameParts::Part{'[' + Name.authors_.join(QStringLiteral(", ")) + ']', QObject::tr("작가") + From(Name.authorsFromFolder_)};
        Out << NameParts::Part{Name.title_.isEmpty() ? QObject::tr("(찾지 못함)") : Name.title_, QObject::tr("제목") + From(Name.titleFromFolder_)};
        if (!Name.edition_.isEmpty() && !Name.title_.contains(Name.edition_)) Out << NameParts::Part{Name.edition_, QObject::tr("판")};
        if (Name.season_) Out << NameParts::Part{QString::number(*Name.season_), QObject::tr("시즌")};
        const auto Unit = Files.chapters_ ? QObject::tr("화") : QObject::tr("권"); const auto Two = [](int Number) { return QStringLiteral("%1").arg(Number, 2, 10, QChar('0')); };
        if (Files.volumes_.size() > 1) Out << NameParts::Part{Two(Files.volumes_.first()) + QStringLiteral("–") + Two(Files.volumes_.last()) + Unit, QObject::tr("%1 범위").arg(Unit)};
        else if (!Name.number_.isEmpty() && !Files.chapters_ && !Name.volume_) Out << NameParts::Part{Name.number_, QObject::tr("번호")};
        else if (!Files.volumes_.isEmpty()) Out << NameParts::Part{(Name.unmarked_ ? Name.number_ : Two(Files.volumes_.first()) + Unit), Unit};
        else if (!Name.number_.isEmpty()) Out << NameParts::Part{Name.number_ + Unit, Unit};
        if (Name.special_) Out << NameParts::Part{QStringLiteral("SP%1").arg(*Name.special_), QObject::tr("특별편")};
        if (!Name.publisher_.isEmpty()) Out << NameParts::Part{'[' + Name.publisher_ + ']', QObject::tr("출판사")};
        if (Files.complete_) Out << NameParts::Part{QObject::tr("(완)"), QObject::tr("완결")};
        return Out;
    }

    MatchTab::MatchTab(ComicSession* Session, ComicFinder* Finder, QWidget* Parent) : QWidget(Parent), session_(Session), finder_(Finder)
    {
        setObjectName("comicMatch");
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(16, 16, 16, 16); Root->setSpacing(16);
        auto* Top = top_ = new QVBoxLayout; Top->setSpacing(8); auto* Line = line_ = new QHBoxLayout; Line->setSpacing(8);
        rules_ = new Button(tr("규칙 바꾸기")); rules_->setObjectName("comicRules"); rules_->setRole(Button::Subtle); rules_->setCompact(true);
        fix_ = new Button(tr("직접 고치기")); fix_->setObjectName("comicFix"); fix_->setMinimumHeight(32); fix_->hide();
        heading_ = new Label(tr("이름 분석"), Label::Heading); Line->addWidget(heading_, 1); Line->addWidget(rules_); Line->addWidget(fix_); Top->addLayout(Line); parts_ = new NameParts; Top->addWidget(parts_); Root->addLayout(Top);
        fixer_ = new QWidget; fixer_->hide(); auto* Fix = new QHBoxLayout(fixer_); Fix->setContentsMargins(0, 0, 0, 0); Fix->setSpacing(8);
        const auto Word = [&](const QString& Name, const char* Id, int Stretch) { auto* Input = new QLineEdit; Input->setObjectName(Id); Input->setPlaceholderText(Name); Input->setAccessibleName(Name); Input->setMinimumHeight(32); Fix->addWidget(Input, Stretch); return Input; };
        title_ = Word(tr("작품 제목"), "comicFixTitle", 3); author_ = Word(tr("작가"), "comicFixAuthor", 2); auto *Use = new Button(tr("이 이름으로 찾기")), *Back = new Button(tr("취소")); Use->setObjectName("comicFixUse"); Use->setMinimumHeight(32); Back->setMinimumHeight(32); Fix->addWidget(Use); Fix->addWidget(Back); Root->addWidget(fixer_);
        const auto Close = [this] { fixer_->hide(); fix_->setEnabled(true); };
        const auto Accept = [this, Close] { const auto Title = title_->text().trimmed(); if (Title.isEmpty()) { title_->setFocus(); return; } Close(); emit renamed(Title, author_->text().trimmed()); };
        connect(fix_, &Button::clicked, this, [this] { const auto Now = finder_->Wanted(); title_->setText(Now.title_); author_->setText(Now.authors_.join(QStringLiteral(", "))); fixer_->show(); fix_->setEnabled(false); title_->setFocus(); title_->selectAll(); });
        connect(Use, &Button::clicked, this, Accept); connect(Back, &Button::clicked, this, Close); connect(title_, &QLineEdit::returnPressed, this, Accept); connect(author_, &QLineEdit::returnPressed, this, Accept);
        bar_ = new FinderBar(Finder); Root->addWidget(bar_); results_ = new FinderResults(Finder, CandidateList::Look::Table); results_->SetFill(false); Root->addWidget(results_);
        auto* Below = new QVBoxLayout; Below->setSpacing(8);
        linkHead_ = new QWidget; auto* Linked = new QHBoxLayout(linkHead_); Linked->setContentsMargins(0, 0, 0, 0); Linked->setSpacing(8);
        linkState_ = new Label({}, Label::Description); linkState_->setObjectName("comicLinkState"); shift_ = new Button(tr("한 칸씩 밀기")); shift_->setObjectName("comicShift"); shift_->setCompact(true); shift_->setToolTip(tr("모든 파일을 다음 권에 연결합니다. 마지막 권을 넘으면 1권부터 다시 연결합니다."));
        Linked->addWidget(new Label(tr("권 연결"), Label::Heading)); Linked->addWidget(linkState_, 1); Linked->addWidget(shift_); Below->addWidget(linkHead_);
        values_ = new QTableWidget; values_->setObjectName("comicValues"); values_->setAccessibleName(tr("넣을 항목")); values_->setColumnCount(3); values_->setHorizontalHeaderLabels({tr("넣을 항목"), tr("지금 값"), tr("새 값")}); StyleTable(values_);
        values_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed); values_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch); values_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch); values_->setColumnWidth(0, 152);
        links_ = new QTableWidget; links_->setObjectName("comicLinks"); links_->setAccessibleName(tr("권 연결")); links_->setColumnCount(4); links_->setHorizontalHeaderLabels({tr("파일"), tr("찾은 책"), tr("출간일"), tr("상태")}); StyleTable(links_);
        links_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed); links_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch); links_->setColumnWidth(1, 104); links_->setColumnWidth(2, 120); links_->setColumnWidth(3, 104);
        Below->addWidget(values_); Below->addWidget(links_); Root->addLayout(Below); Root->addStretch(1);
        connect(rules_, &Button::clicked, this, &MatchTab::rulesRequested); connect(shift_, &Button::clicked, finder_, &ComicFinder::Shift); connect(results_, &FinderResults::settingsRequested, this, &MatchTab::settingsRequested);
        connect(finder_, &ComicFinder::changed, this, &MatchTab::refresh);
        connect(values_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* Item) { if (filling_ || Item->column() || Item->row() >= rows_.size()) return; picks_[rows_[Item->row()]] = Item->checkState() == Qt::Checked; emit changed(); });
        refresh();
    }
    void MatchTab::SetWhole(bool On)
    {
        whole_ = On; fix_->setVisible(On); rules_->setVisible(!On); heading_->setVisible(!On);
        // The window has a title for the whole page: the name comes first, with its button beside it.
        top_->removeWidget(parts_); line_->removeWidget(parts_); if (On) line_->insertWidget(0, parts_, 1); else top_->addWidget(parts_); line_->setAlignment(fix_, On ? Qt::AlignTop : Qt::Alignment{});
        results_->SetFill(On); results_->SetMarks(On); layout()->setContentsMargins(On ? 24 : 16, 16, On ? 24 : 16, On ? 24 : 16); columns(); refresh();
    }
    // The file has the rest. The name of the work is in the second column of the window for several works.
    void MatchTab::columns()
    {
        const int Wide = whole_ ? width() - 48 : 0;
        links_->setColumnWidth(1, qBound(104, Wide * 27 / 100, 264)); links_->setColumnWidth(2, qBound(whole_ ? 104 : 120, Wide * 14 / 100, 136)); links_->setColumnWidth(3, qBound(104, Wide * 17 / 100, 168));
    }
    void MatchTab::resizeEvent(QResizeEvent* Event) { QWidget::resizeEvent(Event); if (whole_) columns(); }
    void MatchTab::refresh()
    {
        const auto Books = session_->Items(); parts_->SetParts(PartsOf(Books)); parts_->setVisible(!parts_->Parts().isEmpty());
        const auto* Work = finder_->Work(); const auto Name = Work ? Work->title_ + '|' + Work->services_.join(',') + (Work->chapters_ ? "c" : "v") : QString{};
        if (Name != of_) { of_ = Name; picks_.clear(); }
        const bool Many = Books.size() > 1 || whole_, On = Work && finder_->Now() == ComicFinder::State::Found;
        values_->setVisible(On && !Many); links_->setVisible(On && Many); linkHead_->setVisible(On && Many);
        const QScopedValueRollback<bool> Guard(filling_, true);
        if (On && !Many && !Books.isEmpty()) showValues(*Books.first()); else rows_.clear();
        if (On && Many) showLinks(Books);
        emit changed();
    }
    void MatchTab::showValues(const BookItem& Book)
    {
        const auto Offers = finder_->Offers(Book.path_); values_->setRowCount(int(Offers.size())); rows_.clear();
        const bool Chapter = Book.name_.unit_ == BookName::Unit::Chapter;
        for (int Row = 0; Row < Offers.size(); ++Row) {
            const auto& [Id, Value] = Offers[Row]; rows_ << Id;
            const auto Put = [&](int Column, const QString& Text, const QString& Tip) { auto* Cell = values_->item(Row, Column); if (!Cell) { Cell = new QTableWidgetItem; values_->setItem(Row, Column, Cell); } Cell->setText(Text); Cell->setToolTip(Tip); return Cell; };
            auto* First = Put(0, Caption(Id, Chapter), {}); First->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable); First->setCheckState(picks_.value(Id, finder_->Wants(Id)) ? Qt::Checked : Qt::Unchecked);
            const auto Now = Compose(Id, [&](Field Element) { return Book.base_.Value(Element); }, Book.Target(session_->Settings()));
            auto* Old = Put(1, Now.isEmpty() ? tr("없음") : Now.simplified(), Now); Old->setForeground(Now.isEmpty() ? QBrush(Shade(this, Token::Fg3)) : QBrush());
            auto Text = Value.text_; if (Id == Key::AgeRating) for (const auto& One : ChoicesOf(Id)) if (One.value_ == Text) Text = One.label_;
            Put(2, Text.simplified(), Value.label_.isEmpty() ? Text : Text + QStringLiteral("\n") + Value.label_);
        }
        FitTable(values_);
    }
    void MatchTab::showLinks(const QList<const BookItem*>& Books)
    {
        const auto& Work = *finder_->Work(); static const QFileIconProvider Icons; int Linked = 0;
        // With several works also the volumes between the files which have none.
        struct Line { const BookItem* book_; std::optional<int> volume_; }; QList<Line> Lines; for (const auto* Book : Books) Lines << Line{Book, finder_->VolumeOf(Book->path_)};
        if (whole_) {
            std::set<int> Own; for (const auto& One : std::as_const(Lines)) if (One.volume_) Own.insert(*One.volume_);
            for (auto At = Work.volumes_.cbegin(); At != Work.volumes_.cend(); ++At) if (!Own.empty() && At.key() > *Own.begin() && At.key() < *Own.rbegin() && !Own.contains(At.key()))
                Lines.insert(std::ranges::find_if(Lines, [&](const Line& One) { return One.volume_ && *One.volume_ > At.key(); }), Line{nullptr, At.key()});
        }
        links_->setRowCount(int(Lines.size()));
        for (int Row = 0; Row < Lines.size(); ++Row) {
            const auto Volume = Lines[Row].volume_; const bool Known = Volume && Work.volumes_.contains(*Volume), Beyond = Volume && !Known && (*Volume < 1 || (Work.count_ && *Volume > *Work.count_));
            const auto Put = [&](int Column, const QString& Text, Token Colour = Token::Fg) { auto* Cell = links_->item(Row, Column); if (!Cell) { Cell = new QTableWidgetItem; links_->setItem(Row, Column, Cell); } Cell->setText(Text); Cell->setToolTip(Text); Cell->setForeground(Shade(this, Colour)); return Cell; };
            const auto* Book = Lines[Row].book_; const auto Number = !Volume ? tr("번호 없음") : Work.chapters_ ? tr("%1화").arg(*Volume) : tr("%1권").arg(*Volume);
            Put(0, Book ? Book->FileName() : tr("파일 없음"), Book ? Token::Fg : Token::Fg3)->setIcon(Book ? Icons.icon(QFileInfo(Book->path_)) : QIcon{});
            Put(1, whole_ && Volume ? Work.title_ + ' ' + Number : Number, Known ? Token::Fg : Token::Fg3);
            const auto Date = Volume ? Work.ValueOf(*Volume, Key::Date).text_ : QString{}; Put(2, Date.isEmpty() ? tr("모름") : Date, Date.isEmpty() ? Token::Fg3 : Token::Fg);
            if (!Book) { Put(3, tr("건너뜀"), Token::Fg3)->setIcon(DashIcon(Shade(this, Token::Fg3))); continue; }
            Linked += Known;
            auto* State = Put(3, Known ? tr("연결됨") : Beyond || !Volume ? tr("책 없음") : tr("작품 값만"), Known ? Token::Fg : Token::Fg2);
            State->setIcon(fm::style::glyphIcon(Known ? fm::style::Glyph::CheckCircle : fm::style::Glyph::Info, Shade(this, Known ? Token::Ok : Token::Warn), 16)); State->setToolTip(Known || Beyond || !Volume ? State->text() : tr("이 권의 출간일과 ISBN은 찾지 못했습니다. 작품에 공통인 값만 넣습니다."));
        }
        if (whole_) {
            const int Books_ = std::max(int(Work.volumes_.size()), Work.count_.value_or(0));
            linkState_->setText(tr("파일 %1개를 책 %2권 가운데 %3권에 연결했습니다").arg(Books.size()).arg(Books_).arg(Linked)); shift_->setEnabled(!finder_->Wanted().volumes_.isEmpty()); FitTable(links_); return;
        }
        linkState_->setText(Linked == Books.size() ? tr("%1개 모두 연결").arg(Linked) : tr("%1개 중 %2개 연결").arg(Books.size()).arg(Linked)); shift_->setEnabled(!finder_->Wanted().volumes_.isEmpty()); FitTable(links_);
    }
    QString MatchTab::Summary() const
    {
        if (!finder_->OneWork()) return session_->Selected().size() > 1 ? tr("한 작품의 파일만 선택하세요") : QString{};
        if (!finder_->Work()) return {};
        if (session_->Selected().size() > 1) return tr("작품은 한 번만 고릅니다");
        const auto On = std::ranges::count_if(rows_, [this](Key Id) { return picks_.value(Id, finder_->Wants(Id)); });
        return tr("넣을 항목 %1개 중 %2개 선택").arg(rows_.size()).arg(On);
    }
    bool MatchTab::CanApply() const { return finder_->Work() && finder_->Now() == ComicFinder::State::Found && !session_->Saving() && !session_->Reading() && (session_->Selected().size() > 1 || std::ranges::any_of(rows_, [this](Key Id) { return picks_.value(Id, finder_->Wants(Id)); })); }
    void MatchTab::Apply()
    {
        if (!CanApply()) return;
        QSet<Key> Without; for (int I = 0; I <= int(Key::Rating); ++I) if (!picks_.value(Key(I), finder_->Wants(Key(I)))) Without << Key(I);
        finder_->Fill(Without);
    }
}
