#include "stdafx.h"
#include "bookReader.hpp"

/// 고유 라이브러리
#include "bookColors.hpp"
#include "documentViewPane.hpp"
#include "epubProcessView.hpp"
#include "imageReadingView.hpp"
#include "pdf/QPDFView.h"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QStyle>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionButton>
#include <QScrollArea>
#include <QSlider>
#include <QSvgRenderer>

namespace hc::document
{
    using namespace book;
    namespace
    {
        using fm::style::Token;
        using fm::style::themeColorsFor;
        using fm::style::pixelFont;

        void Icon(QPainter& Painter, QRect Rect, const QString& Name, QColor Color)
        {
            static const QHash<QString, QByteArray> Paths{
            {"first", "M4 3.500v9M12 4L7.500 8l4.500 4"},
            {"last", "M12 3.500v9M4 4l4.500 4L4 12"},
            {"left", "M10 4L6 8l4 4"},
            {"right", "M6 4l4 4-4 4"},
            {"minus", "M3.500 8h9"},
            {"plus", "M8 3v10M3 8h10"},
            {"two", "M2.500 3.500H8v9H2.500zM8 3.500h5.500v9H8z"},
            {"rtl", "M13.500 8h-11M6 4.500L2.500 8 6 11.500"},
            {"ltr", "M2.500 8h11M10 4.500L13.500 8 10 11.500"},
            {"mark", "M4.500 2.500h7v11L8 10.500l-3.500 3z"},
            {"down", "M4 6l4 4 4-4"},
            {"toc", "M5.500 4h8M5.500 8h8M5.500 12h8M2 3.5h1v1H2zM2 7.5h1v1H2zM2 11.5h1v1H2z"},
            {"rot", "M13 8a5 5 0 1 1-1.500-3.600M13 2.500v3h-3"},
            {"hl", "M4 10.500l5.500-7 3 2.400-5.500 7H4zM2.500 14h11"},
            {"search", "M7 2.500a4.500 4.500 0 1 0 0 9 4.500 4.500 0 0 0 0-9M10.500 10.500l3.500 3.500"},
            {"pen", "M3 13l.700-3L10.500 3.200l2.300 2.300L6 12.300z"},
            {"full", "M6.500 2.500h-4v4M9.500 13.500h4v-4M2.500 2.500l4.500 4.500M13.500 13.500L9 9"},
            {"warn", "M8 2.500l6 11H2zM8 6.500v3.500M8 11.500v1"},
            {"dots", "M3.500 8h.01M8 8h.01M12.500 8h.01"},
            {"star", "M8 1.8l1.9 4 4.3.6-3.1 3 .7 4.3L8 11.6l-3.8 2.1.7-4.3-3.1-3 4.3-.6z"}};
            const auto Ink = Color.name().toLatin1();
            const auto Paint = Name == "star" ? "fill='" + Ink + "'" : "fill='none' stroke='" + Ink + "' stroke-linejoin='round'";
            QSvgRenderer Svg(QByteArray("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><path d='" + Paths.value(Name) + "' " + Paint + "/></svg>"));
            Svg.render(&Painter, Rect);
        }

        class Strip final : public QWidget
        {
        public:
            explicit Strip(QWidget* Parent, bool Top) : QWidget(Parent), top_(Top)
            {
                setFixedHeight(Top ? 40 : 48);
                setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                auto* Row = new QHBoxLayout(this);
                Row->setSpacing(Top ? 4 : 12);
                Row->setContentsMargins(Top ? 8 : 12, Top ? 0 : 1, Top ? 8 : 12, Top ? 1 : 0);
            }
        protected:
            void paintEvent(QPaintEvent*) override
            {
                const auto& Colors = themeColorsFor(this);
                QPainter Painter(this);
                Painter.fillRect(rect(), Colors[Token::Win]);
                Painter.fillRect(0, top_ ? height() - 1 : 0, width(), 1, Colors[Token::Line]);
            }
        private:
            bool top_;
        };

        class Tool final : public QAbstractButton
        {
        public:
            Tool(QWidget* Parent, QString Id, QString Label, QString Glyph, bool Trailing = false)
                : QAbstractButton(Parent), glyph_(std::move(Glyph)), trailing_(Trailing)
            {
                setObjectName("book." + Id);
                setAccessibleName(Label);
                setToolTip(Label);
                setFont(pixelFont(font(), 12));
                setFocusPolicy(Qt::StrongFocus);
                setFixedHeight(24);
                setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
                setAttribute(Qt::WA_Hover);
            }
            QSize sizeHint() const override
            {
                if (text().isEmpty()) return {24, 24};
                return {18 + fontMetrics().horizontalAdvance(text()) + (glyph_.isEmpty() ? 0 : 24), 24};
            }
            void SetLabel(const QString& Text, const QString& Glyph)
            {
                glyph_ = Glyph;
                setText(Text);
                setAccessibleName(Text);
                update();
            }
        protected:
            void paintEvent(QPaintEvent*) override
            {
                QPainter Painter(this);
                Painter.setRenderHint(QPainter::Antialiasing);
                const auto& Colors = themeColorsFor(this);
                const auto Ink = Colors[!isEnabled() ? Token::BtnLine : property("secondary").toBool() ? Token::Fg2 : Token::Fg];
                const bool Star = glyph_ == "star";
                const bool Solid = property("volume").toBool();
                if (Solid) {
                    QStyleOptionButton Option;
                    Option.initFrom(this);
                    Option.state |= isDown() ? QStyle::State_Sunken : QStyle::State_Raised;
                    style()->drawPrimitive(QStyle::PE_PanelButtonCommand, &Option, &Painter, this);
                } else {
                    Painter.setPen(hasFocus() ? QPen(Colors[Token::Focus]) : QPen(Qt::NoPen));
                    Painter.setBrush(isDown() || (isChecked() && !Star) ? QBrush(Colors[Token::AccentSoft]) :
                        underMouse() ? QBrush(Colors[Token::Btn]) : QBrush(Qt::NoBrush));
                    Painter.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5), 6, 6);
                }
                if (Star) { Icon(Painter, {3,3,18,18}, glyph_, isChecked() ? Gold(this) : Colors[Token::BtnLine]); return; }
                const bool Short = width() < sizeHint().width() - 2 && !glyph_.isEmpty() && glyph_ != "down";
                const bool Only = text().isEmpty() || Short;
                if (!glyph_.isEmpty()) Icon(Painter, {Only ? (width()-16)/2 : trailing_ ? width()-25 : 9, 4, 16, 16}, glyph_, Ink);
                if (!Only) {
                    Painter.setPen(Ink);
                    const auto Area = glyph_.isEmpty() ? rect() : rect().adjusted(trailing_ ? 0 : 24, 0, trailing_ ? -24 : 0, 0);
                    Painter.drawText(Area, Qt::AlignCenter, fontMetrics().elidedText(text(), Qt::ElideRight, Area.width()));
                }
            }
        private:
            QString glyph_;
            bool trailing_;
        };

        class ProgressSlider final : public QSlider
        {
        public:
            explicit ProgressSlider(QWidget* Parent) : QSlider(Qt::Horizontal, Parent)
            {
                setObjectName("book.slider");
                setAccessibleName(tr("쪽 이동"));
                setFixedHeight(16);
                setMinimumWidth(16);
            }
        protected:
            void mousePressEvent(QMouseEvent* Event) override
            {
                if (Event->button() != Qt::LeftButton) return QSlider::mousePressEvent(Event);
                setSliderDown(true);
                mouseMoveEvent(Event);
            }
            void mouseMoveEvent(QMouseEvent* Event) override
            {
                if (isSliderDown()) setValue(QStyle::sliderValueFromPosition(minimum(), maximum(),
                    qRound(Event->position().x()) - 8, qMax(1, width()-16), isRightToLeft()));
            }
            void mouseReleaseEvent(QMouseEvent*) override { setSliderDown(false); }
            void paintEvent(QPaintEvent*) override
            {
                QPainter Painter(this);
                Painter.setRenderHint(QPainter::Antialiasing);
                const auto& Colors = themeColorsFor(this);
                const int X = 8 + QStyle::sliderPositionFromValue(minimum(), maximum(), value(), width()-16, isRightToLeft());
                Painter.setPen(Colors[hasFocus() ? Token::Focus : Token::BtnLine]);
                Painter.setBrush(Colors[Token::Alt]);
                Painter.drawRoundedRect(QRectF(1,4.5,width()-2,7),3,3);
                Painter.setPen(Qt::NoPen);
                Painter.setBrush(Colors[Token::Accent]);
                Painter.drawRoundedRect(QRectF(isRightToLeft()?X:1,4.5,isRightToLeft()?width()-1-X:X-1,7),3,3);
                Painter.drawEllipse(QPointF(X,8),7.5,7.5);
            }
        };

        class Card final : public QWidget
        {
        public:
            Card(QWidget* Parent, bool Damage) : QWidget(Parent), damage_(Damage) {}
        protected:
            void paintEvent(QPaintEvent*) override
            {
                const auto& Colors = themeColorsFor(this);
                QPainter Painter(this);
                Painter.setRenderHint(QPainter::Antialiasing);
                if (damage_) {
                    Painter.fillRect(rect(), Colors[Token::Surface]);
                    auto* Warning = findChild<QWidget*>("warning");
                    if (Warning) Icon(Painter, Warning->geometry(), "warn", Gold(this));
                    return;
                }
                QPainterPath Shape;
                Shape.addRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5), 8, 8);
                Painter.setClipPath(Shape);
                Painter.fillRect(rect(), Colors[Token::Surface]);
                Painter.fillRect(0,height()-65,width(),1,Colors[Token::Line]);
                Painter.fillRect(0,height()-64,width(),64,Colors[Token::Foot]);
                Painter.setClipping(false);
                Painter.setPen(Colors[Token::Line]);
                Painter.drawPath(Shape);
            }
        private:
            bool damage_;
        };
        void Tint(QWidget* Widget, QPalette::ColorRole Role, Token Color)
        {
            const auto Apply = [Widget,Role,Color] {
                auto Palette = Widget->palette();
                Palette.setColor(Role,themeColorsFor(Widget)[Color]);
                Widget->setPalette(Palette);
            };
            QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Widget, Apply);
            Apply();
        }

        QLabel* Label(QWidget* Parent, const QString& Text, int Size, bool Bold = false)
        {
            auto* Item = new QLabel(Parent);
            Item->setTextFormat(Qt::PlainText);
            Item->setText(Text);
            auto Font = pixelFont(Parent->font(), Size);
            Font.setBold(Bold);
            Item->setFont(Font);
            Tint(Item,QPalette::WindowText,Bold ? Token::Fg : Token::Fg2);
            return Item;
        }
        fm::ui::Button* Button(QWidget* Parent, const QString& Text, fm::ui::Button::Role Role)
        {
            auto* Item = new fm::ui::Button(Text, Parent);
            Item->setRole(Role);
            Item->setFont(pixelFont(Parent->font(), 15));
            Item->setFixedSize(Item->fontMetrics().horizontalAdvance(Text) + 34, 32);
            Item->setAccessibleName(Text);
            return Item;
        }
    }

    void BookReader::build()
    {
        if (!bottom_) {
            bottom_ = new Strip(pane_, false);
            bottom_->setObjectName("book.bottom");
            auto* Row = static_cast<QHBoxLayout*>(bottom_->layout());
            auto* Rows = static_cast<QVBoxLayout*>(pane_->layout());
            Rows->addWidget(bottom_);
            left_ = new Tool(bottom_, "volumeLeft", {}, "left");
            right_ = new Tool(bottom_, "volumeRight", {}, "right", true);
            for (auto* Item : {left_, right_}) {
                Item->setProperty("volume", true);
                Item->setFixedWidth(82);
                connect(Item, &QAbstractButton::clicked, this, [this, Item] { Step((Item == left_) == rtl_ ? 1 : -1); });
            }
            leftText_ = Label(bottom_, {}, 12);
            rightText_ = Label(bottom_, {}, 12);
            leftText_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            for (auto* Text : {leftText_, rightText_}) {
                Text->setFixedWidth(56);
                Tint(Text,QPalette::WindowText,Token::Fg);
            }
            slider_ = new ProgressSlider(bottom_);
            connect(slider_, &QSlider::valueChanged, this, [this](int Page) {
                if (!changing_ && pane_->reading_) pane_->reading_->GoTo(Page);
            });
            Row->addWidget(left_);
            Row->addWidget(leftText_);
            Row->addWidget(slider_, 1);
            Row->addWidget(rightText_);
            Row->addWidget(right_);
            if (auto* Pdf = pane_->pdf_) {
                Pdf->installEventFilter(this);
                if (auto* Canvas = Pdf->findChild<QScrollArea*>("canvasScrollArea")) {
                    Canvas->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                    Canvas->viewport()->installEventFilter(this);
                }
                // QBaseView는 빈 여백이 없다고 가정한다. 책 보기의 종이 밖도 다시 칠한다.
                Pdf->setAttribute(Qt::WA_NoSystemBackground, false);
                Pdf->setAttribute(Qt::WA_OpaquePaintEvent, false);
                Pdf->setAutoFillBackground(true);
            }
        }
        buildToolbar();
    }

    void BookReader::buildToolbar()
    {
        delete top_;
        top_ = new Strip(pane_, true);
        top_->setObjectName("book.toolbar");
        static_cast<QVBoxLayout*>(pane_->layout())->insertWidget(0, top_);
        auto* Row = static_cast<QHBoxLayout*>(top_->layout());
        const auto Add = [this, Row](QString Id, QString Name, QString Glyph = {}, bool Text = false) {
            auto* Item = new Tool(top_, Id, Name, Glyph, Glyph == "down");
            if (Text || Glyph.isEmpty() || Glyph == "down") Item->setText(Name);
            if (Id == "upscale" && !shownWebtoon_) Item->setText("AI");
            Item->setCheckable(Id == "two" || (Id == "bookmark" && kind_ != "epub") || Id == "annotations" || (Id == "toc" && kind_ == "pdf"));
            connect(Item, &QAbstractButton::clicked, this, [this, Id, Item] { action(Id, Item); });
            Row->addWidget(Item);
        };
        const auto Sep = [this, Row] {
            auto* Line = new QWidget(top_);
            Line->setFixedSize(1,16);
            Tint(Line,QPalette::Window,Token::Line);
            Line->setAutoFillBackground(true);
            Row->addSpacing(4);
            Row->addWidget(Line);
            Row->addSpacing(4);
        };
        shownWebtoon_ = webtoon();
        if (kind_ == "epub") {
            Add("back", tr("이전 위치"), "rot");
            Add("previous", tr("이전 화면"), "left");
            Add("next", tr("다음 화면"), "right");
            Sep();
            Add("toc", tr("목차"), "toc", true);
            Add("search", tr("검색"), "search", true);
            Add("bookmark", tr("책갈피"), "mark", true);
            Add("notes", tr("형광펜 · 메모"), "hl", true);
            Sep();
            Add("settings", tr("읽기 설정"));
        } else {
            const bool Comic = kind_ != "pdf" && !shownWebtoon_;
            const bool Episodes = shownWebtoon_ && session_.Config()[Episodic].toBool();
            if (Comic) Add("first", tr("첫 쪽"), "first");
            Add("previous", Comic ? tr("왼쪽으로 넘기기") : Episodes ? tr("이전 화") : tr("이전 쪽"), "left");
            Add("next", Comic ? tr("오른쪽으로 넘기기") : Episodes ? tr("다음 화") : tr("다음 쪽"), "right");
            if (Comic) Add("last", tr("마지막 쪽"), "last");
            Sep();
            Add("zoomOut", tr("축소"), "minus");
            Add("zoomIn", tr("확대"), "plus");
            Add("fit", Comic ? tr("창에 맞춤") : shownWebtoon_ ? tr("너비에 맞춤") : tr("폭 맞춤"), "down");
            if (kind_ == "pdf") {
                Add("layout", tr("연속 스크롤"), "down");
                Sep();
                Add("toc", tr("썸네일 · 목차"), "toc", true);
                Add("search", tr("검색"), "search", true);
                Add("annotations", tr("주석"), "pen", true);
            } else {
                Sep();
                if (Comic) {
                    Add("two", tr("두 쪽"), "two", true);
                    Add("direction", tr("오른쪽부터"), "rtl", true);
                    Sep();
                }
                Add("upscale", tr("AI 업스케일"), "down");
                Add("quality", tr("화질"));
                Add("watermark", tr("워터마크"), "down");
                Add("bookmark", tr("책갈피"), "mark", true);
            }
        }
        Row->addStretch();
        Add("fullscreen", tr("전체 화면 (F11)"), "full");
    }

    QString BookReader::LayoutText() const
    {
        return !pane_->pdf_ ? QString{} : QStringList{tr("한 쪽"),tr("연속 스크롤"),tr("두 쪽")}.value(pane_->pdf_->viewMode());
    }

    void BookReader::action(const QString& Id, QWidget* Anchor)
    {
        auto* Reader = pane_->reading_;
        auto* Pdf = pane_->pdf_;
        if (Id == "fullscreen") { emit pane_->FullscreenRequested(); return; }
        if (auto* Epub = pane_->epub_) {
            if ((Id == "previous" || Id == "back") && DismissEnd()) return;
            if (Id == "next" && atEnd_) { TurnEnd(); return; }
            const auto Action = Id == "bookmark" ? QString("bookmark-add") :
                Id == "back" || Id == "next" || Id == "previous" ? Id : "toggle-" + Id;
            Epub->ReaderAction(Action);
            return;
        }
        if (Id == "zoomIn" || Id == "zoomOut") pane_->RunViewCommand("view." + Id);
        else if (Id == "first" || Id == "last") Reader->RunCommand("image." + Id);
        else if (Id == "previous" || Id == "next") {
            const int Sign = Id == "previous" ? -1 : 1;
            if (Pdf) pane_->RunViewCommand(Sign < 0 ? "pdf.pagePrevious" : "pdf.pageNext");
            else if (shownWebtoon_ && session_.Config()[Episodic].toBool()) Step(Sign);
            else if (shownWebtoon_) Reader->Move(Sign, true);
            else Reader->Move(rtl_ ? -Sign : Sign);
        } else if (Id == "fit" || Id == "layout") {
            auto* Menu = new QMenu(Anchor);
            Menu->setAttribute(Qt::WA_DeleteOnClose);
            const auto Names = Id == "layout" ? QStringList{tr("한 쪽"),tr("연속 스크롤"),tr("두 쪽")} :
                Pdf ? QStringList{tr("폭 맞춤"),tr("높이 맞춤"),tr("쪽 맞춤")} :
                QStringList{tr("원본 크기"),tr("창에 맞춤"),tr("너비에 맞춤"),tr("높이 맞춤")}.mid(0,shownWebtoon_ ? 3 : 4);
            for (int I = 0; I < Names.size(); ++I) Menu->addAction(Names[I], this, [this, I, Id, Reader, Pdf] {
                if (Reader) Reader->SetFit(I);
                else if (Id == "layout") Pdf->setViewMode(QPDFView::ViewMode(I));
                else Pdf->setZoomMode(QPDFView::ZoomMode(I));
                updateState();
            });
            Menu->popup(Anchor->mapToGlobal(QPoint(0,Anchor->height())));
        } else if (Id == "two") Reader->SetMode(Reader->State()["mode"].toInt() == ImageReadingView::Comic
            ? ImageReadingView::Single : ImageReadingView::Comic);
        else if (Id == "direction") Reader->SetRightToLeft(!rtl_);
        else if (Id == "upscale") pane_->openQualityPicker("upscale", Anchor);
        else if (Id == "quality") pane_->RunViewCommand("image.qualityPanel");
        else if (Id == "watermark") {
            auto* Menu = Reader->WatermarkMenu(Anchor);
            Menu->setAttribute(Qt::WA_DeleteOnClose);
            Menu->popup(Anchor->mapToGlobal(QPoint(0,Anchor->height())));
        } else if (Id == "bookmark") Reader->ToggleBookmark();
        else if (Id == "search") Pdf->FocusSearchField();
        else if (Id == "toc") Pdf->setSidebarPosition(Pdf->sidebarPosition() == QPDFView::SidebarHidden
            ? QPDFView::SidebarLeft : QPDFView::SidebarHidden);
        else if (Id == "annotations") {
            const bool Open = !Pdf->AnnotationToolBarShown();
            Pdf->setProperty("hc.compactPreview", !Open);
            Pdf->ShowAnnotationToolBar(Open);
        }
        refresh_.start(0);
    }

    void BookReader::updateControls()
    {
        if (!top_) return;
        if (shownWebtoon_ != webtoon()) buildToolbar();
        top_->setVisible(!damaged_ && !fullscreen_);
        bottom_->setVisible(!damaged_ && !fullscreen_ && pane_->reading_ && !shownWebtoon_);
        const auto Find = [this](QString Id) { return top_->findChild<QAbstractButton*>("book." + Id); };
        if (auto* Reader = pane_->reading_) {
            const auto State = Reader->State();
            const auto Index = State["page"].toInt();
            Find("bookmark")->setChecked(State["bookmark"].toObject()["page"].toInt(-1) == Index);
            Find("fit")->setText(QStringList{tr("원본 크기"),tr("창에 맞춤"),tr("너비에 맞춤"),tr("높이 맞춤")}.value(State["fit"].toInt()));
            const auto CanStep = [this, Reader](int Delta) {
                return Reader->AdjacentChapter(Delta) >= 0 || hasNext(Delta);
            };
            if (shownWebtoon_) {
                const bool Episodes = session_.Config()[Episodic].toBool();
                Find("previous")->setEnabled(Episodes ? CanStep(-1) : Index > 0);
                Find("next")->setEnabled(Episodes ? CanStep(1) : Index + 1 < State[PageCount].toInt() || atEnd_);
            } else {
                Find("two")->setChecked(State["mode"].toInt() == ImageReadingView::Comic);
                static_cast<Tool*>(Find("direction"))->SetLabel(rtl_ ? tr("오른쪽부터") : tr("왼쪽부터"), rtl_ ? "rtl" : "ltr");
                const int Count = partial_ ? readable_ : State[PageCount].toInt();
                const int Last = State[LastPage].toInt();
                const auto Range = Last > Index ? tr("%1–%2").arg(Index + 1).arg(Last + 1) : QString::number(Index + 1);
                left_->setText(rtl_ ? tr("다음 권") : tr("이전 권"));
                right_->setText(rtl_ ? tr("이전 권") : tr("다음 권"));
                for (auto* Item : {left_, right_}) {
                    Item->setAccessibleName(Item->text());
                    Item->setEnabled(CanStep((Item == left_) == rtl_ ? 1 : -1));
                }
                leftText_->setText(rtl_ ? QString::number(Count) : Range);
                rightText_->setText(rtl_ ? Range : QString::number(Count));
                slider_->setLayoutDirection(rtl_ ? Qt::RightToLeft : Qt::LeftToRight);
                slider_->setRange(0, qMax(0, Count - 1));
                if (!slider_->isSliderDown()) slider_->setValue(Index);
            }
        } else if (auto* Pdf = pane_->pdf_) {
            auto Colors = Pdf->palette();
            if (Colors.color(QPalette::Window) != Stage(Pdf)) {
                Colors.setColor(QPalette::Window, Stage(Pdf));
                Pdf->setPalette(Colors);
            }
            const bool Inset = !fullscreen_ && Pdf->zoomMode() == QPDFView::FitWidth
                && Pdf->sidebarPosition() == QPDFView::SidebarHidden && !Pdf->AnnotationToolBarShown();
            const int Side = Inset ? qBound(0, (pane_->width() - 700) / 2, 55) : 0;
            Pdf->setContentsMargins(Side, Inset ? 16 : 0, Side, 0);
            Find("layout")->setText(LayoutText());
            Find("fit")->setText(QStringList{tr("폭 맞춤"),tr("높이 맞춤"),tr("쪽 맞춤"),tr("사용자 지정")}.value(Pdf->zoomMode()));
            Find("toc")->setChecked(Pdf->sidebarPosition() != QPDFView::SidebarHidden);
            Find("annotations")->setChecked(Pdf->AnnotationToolBarShown());
        }
        if (pane_->epub_) Find("bookmark")->setEnabled(!privateReading());
        if (card_) for (auto* Item : card_->findChildren<QAbstractButton*>()) {
            const int Value = Item->property("rating").toInt();
            if (Value > 0) Item->setChecked(Value <= rating_);
        }
        Arrange();
    }

    void BookReader::clearCard()
    {
        if (!card_) return;
        if (primary_) qApp->removeEventFilter(this);
        primary_ = nullptr;
        card_->hide();
        card_->deleteLater();
        card_ = nullptr;
    }

    void BookReader::showEnd()
    {
        clearCard();
        const auto& Config = session_.Config();
        const auto After = Config[Next].toObject();
        const bool Has = hasNext(1);
        const auto Name = After[Title].toString();
        auto Number = Name.section(' ', -1);
        if (!Number.isEmpty() && Number.back().isDigit()) Number += tr("권");
        if (Number.isEmpty() || Number.size() > 12) Number = tr("다음 권");
        card_ = new Card(pane_, false);
        card_->setObjectName("book.end");
        card_->setFixedSize(qMin(480, pane_->width()), 250);
        auto* Shadow = new QGraphicsDropShadowEffect(card_);
        Shadow->setBlurRadius(16);
        Shadow->setOffset(0,4);
        const auto RefreshShadow = [Shadow,Card=card_] { Shadow->setColor(themeColorsFor(Card)[Token::Shadow]); };
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Shadow, RefreshShadow);
        RefreshShadow();
        card_->setGraphicsEffect(Shadow);
        const auto Encoded = (Has ? After : Config)[Cover].toString().toLatin1();
        int X = 25;
        if (!Encoded.isEmpty() && Encoded.size() <= 384*1024) {
            auto Data = QByteArray::fromBase64(Encoded);
            QBuffer Buffer(&Data);
            Buffer.open(QIODevice::ReadOnly);
            QImageReader Image(&Buffer,"png");
            const auto Size = Image.size();
            if (Size.isValid() && Size.width() <= 1024 && Size.height() <= 1536) {
                auto Pixmap = QPixmap::fromImage(Image.read());
                if (!Pixmap.isNull()) {
                    auto* Preview = new QLabel(card_);
                    Preview->setGeometry(25,25,96,137);
                    Preview->setAlignment(Qt::AlignCenter);
                    Preview->setPixmap(Pixmap.scaled(96,137,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation));
                    X += 112;
                }
            }
        }
        auto* TitleLabel = Label(card_, tr("%1을 다 읽었습니다").arg(Config[Title].toString()),20,true);
        TitleLabel->setGeometry(X,25,card_->width()-X-20,28);
        TitleLabel->setToolTip(TitleLabel->text());
        TitleLabel->setText(TitleLabel->fontMetrics().elidedText(TitleLabel->text(),Qt::ElideMiddle,TitleLabel->width()));
        Label(card_, Has ? tr("다음은 %1입니다.").arg(Number) : tr("마지막 권입니다."), 15)->setGeometry(X,61,card_->width()-X-20,22);
        Label(card_,tr("별점"),12)->setGeometry(X,91,32,24);
        for (int I = 1; I <= 5; ++I) {
            auto* Star = new Tool(card_, "rate" + QString::number(I),tr("%1점").arg(I),"star");
            Star->setCheckable(true);
            Star->setProperty("rating",I);
            Star->setGeometry(X+32+(I-1)*24,91,24,24);
            connect(Star, &QAbstractButton::clicked, this, [this,I] { rate(I); });
        }
        auto* Shelf = Button(card_,tr("책장으로"),fm::ui::Button::Normal);
        Shelf->setObjectName("book.shelf");
        connect(Shelf,&QAbstractButton::clicked,this,[this] { push(ShelfAction); });
        primary_ = Shelf;
        int Right = card_->width()-17;
        if (Has) {
            auto* Read = Button(card_,tr("%1 읽기").arg(Number),fm::ui::Button::Primary);
            primary_ = Read;
            Read->setObjectName("book.readNext");
            Read->setToolTip(Name);
            Read->move(Right-Read->width(),202);
            Right -= Read->width()+8;
            connect(Read,&QAbstractButton::clicked,this,[this] { Step(1); });
        }
        Shelf->move(Right-Shelf->width(),202);
        card_->show();
        card_->raise();
        if (pane_->epub_) pane_->ReleaseNativeFocus();
        card_->setFocusPolicy(Qt::StrongFocus);
        qApp->installEventFilter(this);
        card_->setFocus(Qt::OtherFocusReason);
        updateControls();
    }

    void BookReader::showDamage()
    {
        card_ = new Card(pane_, true);
        card_->setObjectName("book.damaged");
        auto* Column = new QVBoxLayout(card_);
        Column->setSpacing(16);
        Column->setContentsMargins(8, 15, 8, 11);
        Column->addStretch();
        auto* Warning = new QWidget(card_);
        Warning->setObjectName("warning");
        Warning->setFixedSize(32,32);
        Column->addWidget(Warning,0,Qt::AlignHCenter);
        auto* Text = new QVBoxLayout;
        Text->setSpacing(8);
        Text->addWidget(Label(card_,tr("일부 쪽을 읽을 수 없습니다"),20,true),0,Qt::AlignHCenter);
        const int Total = session_.Config()[Position].toObject()[PageCount].toInt();
        const auto Range = Total > readable_ ? tr("%1쪽 가운데 ").arg(Total) : QString{};
        auto* Body = Label(card_,tr("압축 파일의 뒷부분이 손상됐습니다. %1–%2쪽은 읽을 수 있습니다. 원본 파일은 바꾸지 않았습니다.")
            .arg(Range + "1",QString::number(readable_)),15);
        Body->setObjectName("book.damageMessage");
        Body->setWordWrap(true);
        Body->setFixedWidth(qBound(240, pane_->width() - 32, 490));
        Body->setMinimumHeight(qMax(44, Body->heightForWidth(Body->width())));
        Body->setAlignment(Qt::AlignCenter);
        Text->addWidget(Body,0,Qt::AlignHCenter);
        Column->addLayout(Text);
        auto* Row = new QHBoxLayout;
        Row->setSpacing(8);
        Row->addStretch();
        auto* Read = Button(card_,tr("%1쪽까지 읽기").arg(readable_),fm::ui::Button::Primary);
        Read->setObjectName("book.readPartial");
        auto* Retry = Button(card_,tr("다시 읽기"),fm::ui::Button::Normal);
        auto* Folder = new Tool(card_, "folder", tr("책이 있는 폴더 열기"), {});
        Folder->setProperty("secondary", true);
        Folder->setFont(pixelFont(card_->font(), 15));
        Folder->setText(Folder->accessibleName());
        Folder->setFixedSize(Folder->fontMetrics().horizontalAdvance(Folder->text()) + 34, 32);
        Row->addWidget(Read);
        Row->addWidget(Retry);
        Row->addWidget(Folder);
        Row->addStretch();
        auto* Actions = new QVBoxLayout;
        Actions->setSpacing(12);
        Actions->addLayout(Row);
        Column->addLayout(Actions);
        connect(Read,&QAbstractButton::clicked,this,[this] {
            clearCard();
            damaged_ = false;
            updateState();
            pane_->Focus();
        });
        connect(Retry,&QAbstractButton::clicked,this,[this] { push(RetryAction); });
        connect(Folder,&QAbstractButton::clicked,this,[this] { push(FolderAction); });
        auto* Detail = new Tool(card_, "details",tr("세부 정보"),"right");
        Detail->setText(tr("세부 정보"));
        Detail->setProperty("secondary", true);
        Actions->addWidget(Detail,0,Qt::AlignHCenter);
        auto* Code = Label(card_, "image-recovery-partial-directory",12);
        Code->hide();
        Column->addWidget(Code,0,Qt::AlignHCenter);
        connect(Detail,&QAbstractButton::clicked,this,[Code] { Code->setVisible(Code->isHidden()); });
        Column->addStretch();
        card_->show();
        card_->raise();
        Arrange();
    }
}
