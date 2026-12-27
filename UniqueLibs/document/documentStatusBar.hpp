#pragma once
#include <QWidget>
#include <QLabel>
#include <QPointer>
#include <QToolButton>
#include <QResizeEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QFontInfo>
#include <QFontMetrics>
#include <QStringList>
#include <QList>
#include <QCoreApplication>
#include <fmstyle/ThemeColors.h>
#include <fmstyle/ThemeManager.h>
#include <QStyleOption>
#include <QStylePainter>
#include <functional>

namespace hc::document
{
    struct DocumentStatusField
    {
        QString id_, text_, compact_, detail_, command_;
        bool essential_ = true, trailing_ = false;
        // A picker opens a popover through DocumentStatusBar::pickerRequested_ instead of running command_.
        // Kept last so existing aggregate initialisations keep their meaning.
        bool picker_ = false;
        // 주의 색(주황, 테마의 Warn). SQLite 의 ‘커밋 대기’ · ‘트랜잭션 열림’.
        bool warning_ = false;
        // Alternate labels can reserve their width before the field changes state.
        QStringList widthSamples_;
        bool operator==(const DocumentStatusField&) const = default;
    };
    // A status field that runs a command or opens a picker. A picker keeps room for its chevron in
    // the measured width, so showing the cue on hover or focus never moves another field.
    // The chevron is drawn, not written: no UI font has '⌄', and looking for a fallback font loaded
    // the whole system font collection (about 0.5 s) before the first document could be painted.
    class DocumentStatusButton final : public QToolButton
    {
    public:
        using QToolButton::QToolButton;
        // Horizontal padding on each side; DocumentStatusBar measures text + 2 * Padding.
        static constexpr int Padding = 9;
        // The prototype draws the cue at 10 px beside 12 px text (.sf.pick::after): a 6 × 3 px chevron.
        static int ChevronWidth(const QFont& Font) { return qMax(5, qRound(QFontInfo(Font).pixelSize() / 2.0)); }
        // Width a picker adds to its field: the 4 px gap and the cue.
        static int PickerReserve(const QFont& Font) { return 4 + ChevronWidth(Font); }
        bool IsPicker() const { return picker_; }
        void SetPicker(bool Picker) { if (picker_ == Picker) return; picker_ = Picker; update(); }
        bool IsGlyphVisible() const { return picker_ && isEnabled() && (underMouse() || hasFocus()); }
    protected:
        void paintEvent(QPaintEvent* Event) override
        {
            if (!picker_) { QToolButton::paintEvent(Event); return; }
            QStylePainter Painter(this);
            QStyleOptionToolButton Option; initStyleOption(&Option);
            // The panel (hover, focus) covers the whole field; the label stays centred left of the cue.
            auto Panel = Option; Panel.text.clear(); Panel.icon = QIcon();
            Painter.drawComplexControl(QStyle::CC_ToolButton, Panel);
            const int Frame = style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &Option, this);
            auto Label = Option; Label.rect = rect().adjusted(Frame, Frame, -Frame - PickerReserve(font()), -Frame);
            Painter.drawControl(QStyle::CE_ToolButtonLabel, Label);
            if (!IsGlyphVisible()) return;
            const qreal Width = ChevronWidth(font()), Height = Width / 2.0;
            const qreal Left = width() - Padding - Width, Top = (height() - Height) / 2.0;
            auto Color = Option.palette.color(QPalette::ButtonText); Color.setAlphaF(Color.alphaF() * 0.8);
            Painter.setRenderHint(QPainter::Antialiasing);
            Painter.setPen(QPen(Color, qMax(1.0, Width / 6.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            Painter.drawPolyline(QPolygonF{{Left + 0.5, Top}, {Left + Width / 2.0, Top + Height}, {Left + Width - 0.5, Top}});
        }
    private:
        bool picker_ = false;
    };
    // A measured layout: optional fields are ordered from highest to lowest priority.
    // Core fields never disappear; exceptionally narrow windows use another row.
    class DocumentStatusBar final : public QWidget
    {
    public:
        explicit DocumentStatusBar(QWidget* Parent = nullptr) : QWidget(Parent)
        {
            setObjectName("documentStatusBar");
            setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            setMinimumHeight(30);
        }
        std::function<void(const QString&)> activated_;
        // Picker fields: the field id and its button, which anchors the popover.
        std::function<void(const QString& Id, QWidget* Anchor)> pickerRequested_;
        std::function<void()> returnFocus_;
        // Reflow remote paths when the first row is partly occupied by progress.
        void WatchProgress(QWidget* Progress)
        {
            progress_ = Progress;
            Progress->installEventFilter(this);
        }
        void SetFields(const QList<DocumentStatusField>& Fields)
        {
            if (fields_ == Fields) return;
            fields_ = Fields;
            // Reuse controls so cursor-only updates preserve keyboard focus.
            while (items_.size() > Fields.size()) delete items_.takeLast();
            for (qsizetype I = 0; I < Fields.size(); ++I) {
                const auto& Field = Fields[I];
                const bool Button = !Field.command_.isEmpty() || Field.picker_;
                if (I < items_.size() && bool(qobject_cast<QToolButton*>(items_[I])) != Button) {
                    delete items_[I]; items_[I] = nullptr;
                }
                if (I == items_.size()) items_.append(nullptr);
                if (!items_[I]) {
                    if (Button) {
                        auto* Control = new DocumentStatusButton(this); Control->setAutoRaise(true);
                        Control->setFocusPolicy(Qt::StrongFocus);
                        connect(Control, &QToolButton::clicked, this, [this, Control] { trigger(Control); });
                        items_[I] = Control;
                    } else {
                        auto* Label = new QLabel(this); Label->setTextFormat(Qt::PlainText);
                        Label->setAlignment(Qt::AlignVCenter | Qt::AlignLeft); items_[I] = Label;
                        // 단추와 같은 여백이라야 앞 구분선에 글자가 붙지 않는다.
                        Label->setIndent(DocumentStatusButton::Padding);
                    }
                    items_[I]->installEventFilter(this);
                }
                auto* Item = items_[I]; Item->setObjectName("status." + Field.id_);
                Item->setProperty("statusId", Field.id_);
                Item->setProperty("statusCommand", Field.command_);
                if (auto* Control = dynamic_cast<DocumentStatusButton*>(Item)) Control->SetPicker(Field.picker_);
                Item->setAccessibleName(Field.text_);
                Item->setAccessibleDescription(Field.picker_
                    ? QCoreApplication::translate("hc::document::DocumentStatusBar", "눌러서 변경") : QString());
                Item->setToolTip(Field.id_ == "serverPath" || Field.detail_.isEmpty() ? Field.text_ : Field.detail_);
                if (Field.warning_ || Item->property("statusWarning").toBool()) {
                    auto Palette = Field.warning_ ? Item->palette() : QPalette();
                    if (Field.warning_) {
                        const auto Warn = fm::style::themeColorsFor(this)[fm::style::Token::Warn];
                        Palette.setColor(QPalette::WindowText, Warn);
                        Palette.setColor(QPalette::ButtonText, Warn);
                    }
                    Item->setPalette(Palette);
                    Item->setProperty("statusWarning", Field.warning_);
                }
            }
            QStringList Details;
            for (const auto& Field : Fields) {
                const auto& Detail = Field.id_ == "serverPath" || Field.detail_.isEmpty() ? Field.text_ : Field.detail_;
                if (!Detail.isEmpty()) Details << Detail;
            }
            setToolTip(Details.join("\n")); arrange();
        }
        QList<DocumentStatusField> Fields() const { return fields_; }
        QSize sizeHint() const override { return {640, height()}; }
    protected:
        void resizeEvent(QResizeEvent* Event) override { QWidget::resizeEvent(Event); arrange(); }
        void changeEvent(QEvent* Event) override
        {
            QWidget::changeEvent(Event);
            if (Event->type() == QEvent::FontChange || Event->type() == QEvent::StyleChange) arrange();
        }
        bool eventFilter(QObject* Object, QEvent* Event) override
        {
            if (Object == progress_) {
                if (Event->type() == QEvent::Show || Event->type() == QEvent::Hide ||
                    Event->type() == QEvent::Resize || Event->type() == QEvent::Move) arrange();
                return false;
            }
            if (Event->type() == QEvent::KeyPress) {
                const auto* Key = static_cast<QKeyEvent*>(Event);
                if (Key->key() == Qt::Key_Escape) {
                    if (returnFocus_) returnFocus_(); return true;
                }
                // Enter runs a command field or opens a picker, as Space and a click do.
                if ((Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) && !(Key->modifiers() & ~Qt::KeypadModifier))
                    if (auto* Control = qobject_cast<QToolButton*>(Object)) { if (!Key->isAutoRepeat()) Control->click(); return true; }
            }
            return QWidget::eventFilter(Object, Event);
        }
        void paintEvent(QPaintEvent*) override
        {
            QPainter Painter(this); Painter.setPen(palette().color(QPalette::Mid));
            Painter.drawLine(0, 0, width(), 0);
            // 선은 이웃한 두 항목 사이에만 긋는다. 왼쪽 묶음의 끝과 오른쪽 끝에는 없다.
            const QWidget* Before = nullptr;
            for (const auto* Item : items_) {
                if (Item->isHidden()) continue;
                if (Before && Before->y() == Item->y() && Before->geometry().right() + 1 == Item->x())
                    Painter.drawLine(Item->x() - 1, Item->y() + 6, Item->x() - 1, Item->geometry().bottom() - 6);
                Before = Item;
            }
        }
    private:
        void trigger(DocumentStatusButton* Control)
        {
            if (Control->IsPicker() && pickerRequested_) { pickerRequested_(Control->property("statusId").toString(), Control); return; }
            // A host that does not offer pickers still gets the field's command, so the field never goes dead.
            const auto Command = Control->property("statusCommand").toString();
            if (activated_ && !Command.isEmpty()) activated_(Command);
        }
        void arrange()
        {
            if (arranging_) return;
            arranging_ = true;
            // 종이색 상태 표시줄 24(Carbon 시안 .sbar xs — 위 선 1 + 줄 23, 12 px 글자), 다른 디자인은 30 · 글자 + 12
            const bool Paper = fm::style::themeColorsFor(this).isPaperFluent();
            const auto Metrics = fontMetrics(); const int Row = Paper ? qMax(23, Metrics.height() + 7) : qMax(30, Metrics.height() + 12);
            qsizetype Path = -1;
            for (qsizetype I = 0; I < fields_.size(); ++I)
                if (fields_[I].id_ == "serverPath") { Path = I; break; }
            const int Left = Path >= 0 && progress_ && !progress_->isHidden() ? progress_->geometry().right() + 7 : 6;
            const int Available = qMax(1, width() - Left - 6);
            const int Reserve = DocumentStatusButton::PickerReserve(font());
            QList<int> Widths; QStringList Texts; QList<bool> Visible;
            auto Measure = [&](bool Compact, bool LimitNames) {
                Widths.clear(); Texts.clear(); Visible.clear(); int Total = 0;
                for (const auto& Field : fields_) {
                    auto Text = Compact && !Field.compact_.isEmpty() ? Field.compact_ : Field.text_;
                    const auto Fit = [&](const QString& Label) {
                        return LimitNames && !Field.essential_ ? Metrics.elidedText(Label, Qt::ElideMiddle, 160) : Label;
                    };
                    Text = Fit(Text);
                    int TextWidth = Metrics.horizontalAdvance(Text);
                    for (const auto& Sample : Field.widthSamples_)
                        TextWidth = qMax(TextWidth, Metrics.horizontalAdvance(Fit(Sample)));
                    // A picker always reserves its cue, shown or not, so hover and focus keep the layout.
                    const int Width = TextWidth + 2 * DocumentStatusButton::Padding + (Field.picker_ ? Reserve : 0);
                    Texts << Text; Widths << Width; Visible << true; Total += Width;
                }
                if (Path >= 0 && Total > Available) {
                    const auto& Field = fields_.at(Path);
                    const auto Prefix = !Field.detail_.isEmpty() && Field.text_.startsWith(Field.detail_ + "  ")
                        ? Field.detail_ + "  " : QString{};
                    const int Padding = 2 * DocumentStatusButton::Padding;
                    const int Room = Available - (Total - Widths[Path]) - Padding - Metrics.horizontalAdvance(Prefix);
                    const auto Short = Metrics.elidedText(Field.text_.mid(Prefix.size()), Qt::ElideMiddle, qMax(96, Room));
                    Texts[Path] = Prefix + Short;
                    Total -= Widths[Path];
                    Widths[Path] = Metrics.horizontalAdvance(Texts.at(Path)) + Padding;
                    Total += Widths[Path];
                }
                return Total;
            };
            int Total = Measure(false, false);
            if (Total > Available) Total = Measure(false, true);
            if (Total > Available) Total = Measure(true, true);
            for (qsizetype I = fields_.size(); I-- > 0 && Total > Available;)
                if (!fields_[I].essential_) { Visible[I] = false; Total -= Widths[I]; }
            int X = Left, Y = 1;
            for (qsizetype I = 0; I < items_.size(); ++I) {
                auto* Item = items_[I];
                if (!Visible[I]) {
                    if (Item->hasFocus() && returnFocus_) returnFocus_();
                    Item->hide(); continue;
                }
                if (fields_[I].trailing_ && Total <= Available) {
                    int Tail = 0; for (qsizetype J = I; J < items_.size(); ++J) if (Visible[J]) Tail += Widths[J];
                    X = qMax(X, width() - 6 - Tail);
                }
                if (X > 6 && X + Widths[I] > width() - 6) { X = 6; Y += Row; }
                if (auto* Button = qobject_cast<QToolButton*>(Item)) Button->setText(Texts[I]);
                else {
                    auto *Label = static_cast<QLabel*>(Item);
                    const bool Server = fields_[I].id_ == "serverPath" && Texts[I].startsWith(QStringLiteral("● "));
                    Label->setTextFormat(Server ? Qt::RichText : Qt::PlainText);
                    if (Server) {
                        const auto Color = fm::style::themeColorsFor(this)[fm::style::Token::Ok];
                        Label->setText(QStringLiteral("<span style=\"color:%1\">●</span> %2")
                            .arg(Color.name(), Texts[I].mid(2).toHtmlEscaped()));
                    } else Label->setText(Texts[I]);
                }
                Item->setGeometry(X, Y, Widths[I], Row - 1); Item->show(); X += Widths[I];
            }
            const int Height = Y + Row;
            if (minimumHeight() != Height) { setFixedHeight(Height); updateGeometry(); }
            arranging_ = false; update();
        }
        QPointer<QWidget> progress_;
        QList<DocumentStatusField> fields_;
        QList<QWidget*> items_;
        bool arranging_ = false;
    };
}
