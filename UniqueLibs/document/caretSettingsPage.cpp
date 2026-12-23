#include "stdafx.h"
#include "caretSettingsPage.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/InputIndicator.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/WrapCheckBox.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document {

namespace
{
    // The values stored in caretInsert/caretOverwrite, caretHangul and caretLanguage.
    enum Shape { NoCaret = 0, LineCaret = 1, BarCaret = 2, BlockCaret = 3 };
    using Options = fm::ui::InputIndicatorOptions;

    constexpr int StripHeight = 30;
    constexpr int SideWidth = 168;
    constexpr int ThicknessWidth = 84;

    QColor paperFor(const QColor& Ink) { return Ink.lightness() > 145 ? QColor("#101820") : QColor(Qt::white); }
}

// Four samples in a row: insert mode, overwrite mode, a composition in the editor and one in an input field.
class CaretSettingsPage::Preview final : public QWidget
{
public:
    struct Strip {
        QString title_, text_, tag_;
        int position_ = 0, shape_ = NoCaret, thickness_ = 1;
        int composed_ = 0;       // characters before position_ that are being composed
        int composition_ = 0;    // Options::Composition, 0 = the system's own dashed underline
        bool korean_ = false, colored_ = false, selected_ = false;
    };
    QList<Strip> strips_;
    Strip field_;
    bool dark_ = false;

    explicit Preview(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("caretPreview");
        setMinimumWidth(320);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QSize sizeHint() const override { return {480, fontMetrics().height() + 8 + 20 + StripHeight + 20}; }
    QSize minimumSizeHint() const override { return {320, sizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::ThemeManager::instance().colors(dark_ ? fm::style::Variant::Dark : fm::style::Variant::Light);
        const QColor Paper(dark_ ? "#192538" : "#ffffff"), Text(dark_ ? "#e6eff9" : "#21364e");
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Colors[fm::style::Token::Line]);
        Painter.setBrush(Paper);
        Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 4, 4);
        Painter.setRenderHint(QPainter::Antialiasing, false);

        const int Gap = 12, Count = int(strips_.size()) + 1;
        const int Width = (width() - 2 * Gap - (Count - 1) * Gap) / Count;
        for (int I = 0; I < Count; ++I) {
            const bool Field = I + 1 == Count;
            const auto& Item = Field ? field_ : strips_[I];
            const int Left = Gap + I * (Width + Gap);
            const QRect Strip(Left, height() - Gap - StripHeight, Width, StripHeight);
            Painter.setFont(font());
            Painter.setPen(Text);
            Painter.drawText(QRect(Left, 8, Width, Painter.fontMetrics().height()), Qt::AlignLeft | Qt::AlignVCenter,
                Painter.fontMetrics().elidedText(Item.title_, Qt::ElideRight, Width));
            Painter.save();
            Painter.setClipRect(Strip.adjusted(0, -24, 0, 0));
            if (Field) drawField(Painter, Item, Strip, Colors);
            else drawStrip(Painter, Item, Strip, Text);
            Painter.restore();
        }
    }

private:
    QColor ink(const Strip& Item, const QColor& Text) const
    {
        using fm::ui::InputIndicator;
        using fm::ui::InputLanguage;
        return Item.colored_ ? InputIndicator::languageColor(Item.korean_ ? InputLanguage::Hangul : InputLanguage::Latin, dark_) : Text;
    }
    // Draws the text, its composition and its caret from Origin. Returns the left edge for the tag.
    int drawText(QPainter& Painter, const Strip& Item, QPoint Origin, int Height, const QColor& Text)
    {
        const auto Metrics = Painter.fontMetrics();
        const auto X = [&](int Position) { return Origin.x() + Metrics.horizontalAdvance(Item.text_.left(Position)); };
        const int Base = Origin.y() + (Height - Metrics.height()) / 2 + Metrics.ascent();
        const QColor Ink = ink(Item, Text);
        const int Caret = X(Item.position_), Start = X(Item.position_ - Item.composed_);
        const int Cell = Item.position_ < Item.text_.size() ? X(Item.position_ + 1) - Caret : Metrics.horizontalAdvance('A');
        Painter.setPen(Text);
        Painter.drawText(Origin.x(), Base, Item.text_);
        const auto Inverse = [&](int Left, int Right, const QString& Letter) {
            Painter.fillRect(Left, Origin.y(), Right - Left, Height, Ink);
            Painter.setPen(paperFor(Ink));
            Painter.drawText(Left, Base, Letter);
        };
        if (Item.composed_ && Item.composition_ == Options::Block)
            Inverse(Start, Caret, Item.text_.mid(Item.position_ - Item.composed_, Item.composed_));
        if (Item.composed_ && (Item.composition_ == Options::UnderlineCaret || Item.composition_ == Options::Underline))
            Painter.fillRect(Start, Origin.y() + Height - 2, Caret - Start, 2, Ink);
        if (Item.composed_ && !Item.composition_) {
            Painter.setPen(QPen(Text, 1, Qt::DashLine));
            Painter.drawLine(Start, Origin.y() + Height - 2, Caret, Origin.y() + Height - 2);
        }
        if (Item.shape_ == LineCaret) Painter.fillRect(Caret, Origin.y(), Item.thickness_, Height, Ink);
        if (Item.shape_ == BarCaret) Painter.fillRect(Caret, Origin.y() + Height - Item.thickness_, Cell, Item.thickness_, Ink);
        if (Item.shape_ == BlockCaret) Inverse(Caret, Caret + Cell, Item.text_.mid(Item.position_, 1));
        return Item.composed_ && Item.composition_ == Options::Block ? Start : Caret;
    }
    void drawStrip(QPainter& Painter, const Strip& Item, const QRect& Area, const QColor& Text)
    {
        Painter.setFont(fm::style::monoFont(17));
        Painter.fillRect(Area, QColor(dark_ ? "#23354e" : "#edf5ff"));
        const int Left = Area.left() + 6;
        if (Item.selected_)
            Painter.fillRect(Left, Area.top(), Painter.fontMetrics().horizontalAdvance(Item.text_.left(Item.position_)), Area.height(), QColor(dark_ ? "#365e87" : "#bcdcff"));
        const int At = drawText(Painter, Item, {Left, Area.top()}, Area.height(), Text);
        if (Item.tag_.isEmpty()) return;
        // The editor's own tag: square corners, the interface font.
        const QRect Tag(At, Area.top() - 20, 21, 20);
        const QColor Ink = ink(Item, Text);
        Painter.fillRect(Tag, Ink);
        Painter.setFont(font());
        Painter.setPen(paperFor(Ink));
        Painter.drawText(Tag, Qt::AlignCenter, Item.tag_);
    }
    void drawField(QPainter& Painter, const Strip& Item, const QRect& Area, const fm::style::ThemeColors& Colors)
    {
        using Token = fm::style::Token;
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Colors[Token::Accent]);
        Painter.setBrush(Colors[Token::Surface]);
        Painter.drawRoundedRect(QRectF(Area).adjusted(.5, .5, -.5, -.5), 4, 4);
        Painter.setRenderHint(QPainter::Antialiasing, false);
        Painter.setFont(font());
        const int Height = Painter.fontMetrics().height();
        const int Top = Area.top() + (Area.height() - Height) / 2;
        const QColor Text = Colors[Token::Fg];
        const int At = drawText(Painter, Item, {Area.left() + 9, Top}, Height, Text);
        if (Item.tag_.isEmpty()) return;
        constexpr int Size = fm::ui::InputIndicator::kBadgeSize;
        const QColor Ink = ink(Item, Text);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Qt::NoPen);
        Painter.setBrush(Ink);
        const QRect Tag(At, Top - Size, Size, Size);
        Painter.drawRoundedRect(Tag, 3, 3);
        auto Font = font();
        Font.setPixelSize(12);
        Font.setBold(true);
        Painter.setFont(Font);
        Painter.setPen(paperFor(Ink));
        Painter.drawText(Tag, Qt::AlignCenter, Item.tag_);
    }
};

template<class T> T* CaretSettingsPage::field(T* Field, const char* Suffix)
{
    Field->setObjectName(QStringLiteral("documentViews/textView/caret") + QLatin1String(Suffix));
    fields_.append(Field);
    return Field;
}

CaretSettingsPage::CaretSettingsPage(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("caretPage");
    auto* Layout = new QVBoxLayout(this);
    Layout->setContentsMargins(0, 0, 0, 0);
    Layout->setSpacing(16);
    auto* Cards = new QHBoxLayout;
    Cards->setSpacing(16);
    Layout->addLayout(Cards);
    const auto Card = [&](const QString& Title, int Spacing) {
        auto* Group = new QGroupBox(Title);
        auto* Column = new QVBoxLayout(Group);
        Column->setContentsMargins(16, 12, 16, 16);
        Column->setSpacing(Spacing);
        Cards->addWidget(Group, 1);
        return Column;
    };

    auto* Modes = Card(tr("삽입 · 덮어쓰기 모드"), 12);
    const auto AddMode = [&](Mode& Target, const QString& Title, const char* Key) {
        auto* Grid = new QGridLayout;
        Grid->setHorizontalSpacing(8);
        Grid->setVerticalSpacing(4);
        Grid->setColumnStretch(0, 1);
        Modes->addLayout(Grid);
        addMode(Grid, Target, Title, Key);
    };
    AddMode(insert_, tr("삽입 모드"), "Insert");
    AddMode(overwrite_, tr("덮어쓰기 모드"), "Overwrite");
    auto* Edits = new QVBoxLayout;
    Edits->setSpacing(2);
    Modes->addLayout(Edits);
    after_ = field(new fm::ui::WrapCheckBox(tr("선택 영역 뒤에 블록 표시")), "After");
    hidden_ = field(new fm::ui::WrapCheckBox(tr("캐럿 숨김")), "Hidden");
    Edits->addWidget(after_);
    Edits->addWidget(hidden_);
    Modes->addStretch(1);

    auto* Ime = Card(tr("IME"), 12);
    auto* Form = new QGridLayout;
    Form->setHorizontalSpacing(12);
    Form->setVerticalSpacing(8);
    Form->setColumnStretch(1, 1);
    Ime->addLayout(Form);
    const auto List = [&](const char* Name, const QString& Title, const QStringList& Items, QLabel*& Label) {
        auto* Combo = field(new QComboBox, Name);
        for (const auto& Item : Items) Combo->addItem(Item, Combo->count() + 1);
        Label = new QLabel(Title);
        Label->setBuddy(Combo);
        const int Row = Form->rowCount();
        Form->addWidget(Label, Row, 0);
        Form->addWidget(Combo, Row, 1);
        return Combo;
    };
    hangul_ = List("Hangul", tr("IME 조합 중 표시"), {tr("밑줄 + 세로선"), tr("블록"), tr("밑줄"), tr("일반 캐럿")}, hangulName_);
    language_ = List("Language", tr("한영 표시"), {tr("색상 + 가/A"), tr("색상만"), tr("가/A만"), tr("표시 안 함")}, languageName_);
    auto* Programs = new QVBoxLayout;
    Programs->setSpacing(4);
    Ime->addLayout(Programs);
    Programs->addWidget(new QLabel(tr("입력 칸에도 표시")));
    auto* Checks = new QGridLayout;
    Checks->setHorizontalSpacing(16);
    Checks->setVerticalSpacing(2);
    Checks->setColumnStretch(0, 1);
    Checks->setColumnStretch(1, 1);
    Programs->addLayout(Checks);
    const auto Program = [&](const char* Suffix, const QString& Name) {
        auto* Box = field(new fm::ui::WrapCheckBox(Name), Suffix);
        const int Index = int(programs_.size());
        Checks->addWidget(Box, Index / 2, Index % 2, Qt::AlignLeft | Qt::AlignTop);
        programs_.append(Box);
    };
    Program("InputCommander", QStringLiteral("HyperCommander"));
    Program("InputSearch", QStringLiteral("HyperSearch"));
    Program("InputDocument", QStringLiteral("HyperEditor · Viewer"));
    Program("InputCompare", QStringLiteral("HyperCompare"));
    Ime->addStretch(1);

    auto* Group = new QGroupBox(tr("미리보기"));
    Layout->addWidget(Group);
    Layout->addStretch(1);
    auto* Row = new QHBoxLayout(Group);
    Row->setContentsMargins(16, 12, 16, 16);
    Row->setSpacing(16);
    preview_ = new Preview(Group);
    Row->addWidget(preview_, 1);
    auto* Side = new QVBoxLayout;
    Side->setSpacing(8);
    Row->addLayout(Side);
    theme_ = new QComboBox;
    theme_->setObjectName("caret/theme");
    theme_->setAccessibleName(tr("미리보기 테마"));
    theme_->setFixedWidth(SideWidth);
    theme_->addItems({tr("라이트"), tr("다크")});
    theme_->setCurrentIndex(fm::style::ThemeManager::instance().colors().isDark() ? 1 : 0);
    Side->addWidget(theme_);
    auto* Examples = new QVBoxLayout;
    Examples->setSpacing(2);
    Side->addLayout(Examples);
    korean_ = new fm::ui::WrapCheckBox(tr("한글 입력"));
    korean_->setObjectName("caret/korean");
    selection_ = new fm::ui::WrapCheckBox(tr("영역 선택 예시"));
    selection_->setObjectName("caret/selection");
    Examples->addWidget(korean_);
    Examples->addWidget(selection_);
    Side->addStretch(1);

    for (auto* Field : {insert_.shape_, overwrite_.shape_, hangul_, language_, theme_})
        connect(Field, &QComboBox::currentIndexChanged, this, &CaretSettingsPage::refresh);
    for (auto* Field : {insert_.line_, insert_.bar_, overwrite_.line_, overwrite_.bar_})
        connect(Field, &QSpinBox::valueChanged, this, &CaretSettingsPage::refresh);
    for (auto* Field : QList<QCheckBox*>{after_, hidden_, korean_, selection_} + programs_)
        connect(Field, &QCheckBox::toggled, this, &CaretSettingsPage::refresh);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &CaretSettingsPage::refreshGlyphs);
    refreshGlyphs();
    refresh();
}

void CaretSettingsPage::addMode(QGridLayout* Grid, Mode& Target, const QString& Title, const char* Key)
{
    const QStringList Shapes{tr("세로선"), tr("밑줄"), tr("블록")};
    Target.title_ = Title;
    Target.name_ = new QLabel(Title);
    Target.thickness_ = new QLabel(tr("두께"));
    Grid->addWidget(Target.name_, 0, 0);
    Grid->addWidget(Target.thickness_, 0, 1);
    // One value in the dialog's JSON binding, shown as joined buttons.
    Target.shape_ = field(new QComboBox(this), Key);
    Target.shape_->hide();
    for (const auto& Name : Shapes) Target.shape_->addItem(Name, Target.shape_->count() + 1);
    auto* Segments = Target.segments_ = new fm::ui::SegmentedControl(Shapes);
    Segments->setObjectName(QStringLiteral("caret/shape") + QLatin1String(Key));
    Segments->setAccessibleName(Title);
    Segments->setExpanding(true);
    Segments->setSingleTabStop(true);
    Segments->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    Grid->addWidget(Segments, 1, 0);
    connect(Segments, &fm::ui::SegmentedControl::currentIndexChanged, Target.shape_, &QComboBox::setCurrentIndex);
    connect(Target.shape_, &QComboBox::currentIndexChanged, Segments, &fm::ui::SegmentedControl::setCurrentIndex);

    auto* Sizes = Target.sizes_ = new QStackedWidget;
    Sizes->setFixedWidth(ThicknessWidth);
    Sizes->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    const auto Thickness = [&](const char* Suffix, int Maximum) {
        auto* Value = field(new QSpinBox, (QByteArray(Key) + Suffix).constData());
        Value->setRange(1, Maximum);
        Value->setSuffix(" px");
        Value->setAccessibleName(Title + " " + tr("두께"));
        Sizes->addWidget(Value);
        return Value;
    };
    Target.line_ = Thickness("Line", 20);
    Target.bar_ = Thickness("Bar", 6);
    auto* Fit = new QLabel(tr("글자 폭"));
    Fit->setIndent(12);
    Sizes->addWidget(Fit);
    Grid->addWidget(Sizes, 1, 1);
    connect(Target.shape_, &QComboBox::currentIndexChanged, Sizes, &QStackedWidget::setCurrentIndex);
}

void CaretSettingsPage::refreshGlyphs()
{
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    const QColor Accent = Colors[fm::style::Token::Accent];
    for (const auto* Target : {&insert_, &overwrite_}) {
        for (int I = 0; I < 3; ++I) {
            QPixmap Icon(QSize(11, 18) * devicePixelRatioF());
            Icon.setDevicePixelRatio(devicePixelRatioF());
            Icon.fill(Qt::transparent);
            QPainter Painter(&Icon);
            Painter.setFont(fm::style::monoFont(14));
            if (I == 0) Painter.fillRect(0, 0, 2, 18, Accent);
            if (I == 1) Painter.fillRect(0, 16, 11, 2, Accent);
            if (I == 2) Painter.fillRect(0, 0, 11, 18, Accent);
            Painter.setPen(I == 2 ? paperFor(Accent) : Colors[fm::style::Token::Fg]);
            Painter.drawText(QRect(0, 0, 11, 18), Qt::AlignCenter, "B");
            Painter.end();
            auto* Button = Target->segments_->button(I);
            Button->setIcon(QIcon(Icon));
            Button->setIconSize(QSize(11, 18));
        }
    }
    preview_->update();
}

void CaretSettingsPage::refresh()
{
    const bool Show = !hidden_->isChecked();
    const bool Fields = std::ranges::any_of(programs_, [](const QCheckBox* Box) { return Box->isChecked(); });
    const int Language = language_->currentData().toInt(), Composition = hangul_->currentData().toInt();
    const bool Colored = Language == Options::ColorAndTag || Language == Options::Color;
    const bool Tagged = Language == Options::ColorAndTag || Language == Options::Tag;
    const bool Korean = korean_->isChecked();
    const auto Shape = [](const Mode& Source) { return Source.shape_->currentData().toInt(); };
    const auto Width = [&](const Mode& Source) { return Shape(Source) == BarCaret ? Source.bar_->value() : Source.line_->value(); };

    for (const auto* Target : {&insert_, &overwrite_})
        for (QWidget* Field : QList<QWidget*>{Target->name_, Target->thickness_, Target->segments_, Target->sizes_}) Field->setEnabled(Show);
    after_->setEnabled(Show && (Shape(insert_) == BlockCaret || Shape(overwrite_) == BlockCaret));
    // 캐럿 숨김은 편집기에만 적용된다. 입력 칸에 표시하는 프로그램이 있으면 IME 설정은 계속 쓰인다.
    for (QWidget* Field : QList<QWidget*>{hangul_, language_, hangulName_, languageName_}) Field->setEnabled(Show || Fields);

    preview_->dark_ = theme_->currentIndex() == 1;
    preview_->strips_.clear();
    for (const auto* Target : {&insert_, &overwrite_}) {
        Preview::Strip Item;
        Item.title_ = Target->title_;
        Item.text_ = Korean ? QStringLiteral("텍스트 편집기") : QStringLiteral("HyperEditor");
        Item.shape_ = Show ? Shape(*Target) : int(NoCaret);
        Item.thickness_ = Width(*Target);
        Item.position_ = (Korean ? 4 : 5) - int(selection_->isChecked() && Shape(*Target) == BlockCaret && !after_->isChecked());
        Item.korean_ = Korean;
        Item.colored_ = Colored;
        Item.selected_ = selection_->isChecked();
        if (Show && Tagged) Item.tag_ = Korean ? QStringLiteral("가") : QStringLiteral("A");
        preview_->strips_.append(Item);
    }
    const auto Compose = [&](const QString& Title, const QString& Text, int Position, bool On) {
        Preview::Strip Item;
        Item.title_ = Title;
        Item.text_ = Text;
        Item.position_ = Position;
        Item.composed_ = 1;
        Item.composition_ = On ? Composition : 0;
        Item.korean_ = true;
        Item.colored_ = On && Colored;
        if (On && Tagged) Item.tag_ = QStringLiteral("가");
        if (On && Composition == Options::UnderlineCaret) Item.shape_ = LineCaret;
        return Item;
    };
    auto Editor = Compose(tr("한글 조합 중"), QStringLiteral("안녕히 "), 3, Show);
    if (!Show) Editor.composed_ = 0;
    if (Show && Composition == Options::Plain) {
        Editor.shape_ = Shape(insert_);
        Editor.thickness_ = Width(insert_);
    }
    preview_->strips_.append(Editor);
    preview_->field_ = Compose(tr("입력 칸"), QStringLiteral("회의록"), 3, Fields);
    if (!Fields || Composition == Options::Plain) preview_->field_.shape_ = LineCaret;
    preview_->update();
}

}
