#include "stdafx.h"
#include "currentLineSettingsPage.hpp"

/// 모듈
#include "text/ScintillaEditorSettings.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/TextLexerRegistry.h"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFormLayout>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document {

CurrentLineSettingsPage::CurrentLineSettingsPage(QWidget* Parent) : QWidget(Parent)
{
    auto* Layout = new QVBoxLayout(this);
    Layout->setContentsMargins(0, 0, 0, 0);
    auto* Top = new QHBoxLayout;
    enabled_ = new QCheckBox(tr("현재 줄 강조"));
    enabled_->setObjectName("documentViews/textView/currentLineStyle/enabled");
    enabled_->setChecked(true);
    preset_ = new QComboBox;
    preset_->setObjectName("currentLine/preset");
    preset_->setAccessibleName(tr("강조 스타일"));
    preset_->addItems({tr("위·아래 선 + 줄 번호"), tr("중립 띠"), tr("등휘도 강조색 띠"),
        tr("페이드"), tr("1px 프레임"), tr("프레임 + 채움"), tr("밑줄"), tr("위·아래 헤어라인"),
        tr("인셋 캡슐"), tr("왼쪽 강조선"), tr("줄 번호와 본문"), tr("줄 번호만"), tr("읽기 자"), tr("사용자 지정")});
    Top->addWidget(enabled_);
    Top->addStretch();
    Top->addWidget(preset_);
    Layout->addLayout(Top);
    auto* Columns = new QHBoxLayout;
    Layout->addLayout(Columns);
    fields_ = new QWidget;
    Columns->addWidget(fields_, 4);
    auto* Form = new QFormLayout(fields_);
    Form->setContentsMargins(0,0,6,0);
    Form->setVerticalSpacing(5);
    Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto Heading = [&](const QString& Text) {
        auto* Title = new QLabel(Text);
        auto Font = Title->font();
        Font.setBold(true);
        Title->setFont(Font);
        Form->addRow(Title);
    };
    const auto Combo = [&](const QString& Name, const QString& Title, const QStringList& Items) {
        auto* Box = new QComboBox;
        Box->setObjectName("currentLine/" + Name);
        Box->addItems(Items);
        Form->addRow(Title, Box);
        return Box;
    };
    const auto Slider = [&](const QString& Name, const QString& Title, int Min, int Max, QLabel*& Value) {
        auto* Row = new QHBoxLayout;
        auto* Control = new QSlider(Qt::Horizontal);
        Control->setObjectName("currentLine/" + Name);
        Control->setAccessibleName(Title);
        Control->setRange(Min, Max);
        Value = new QLabel;
        Value->setMinimumWidth(Value->fontMetrics().horizontalAdvance("19.5 %"));
        Value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        Row->addWidget(Control, 1);
        Row->addWidget(Value);
        Form->addRow(Title, Row);
        return Control;
    };
    Heading(tr("본문"));
    fill_ = Combo("fill", tr("채움"), {tr("없음"), tr("교차 행 색"), tr("중립색"), tr("강조색"), tr("등휘도 강조색")});
    alpha_ = Slider("alpha", tr("채움 강도"), 2, 40, amount_);
    shape_ = Combo("shape", tr("채움 모양"), {tr("행 전체"), tr("페이드"), tr("캡슐")});
    edge_ = Combo("edge", tr("테두리"), {tr("없음"), tr("위·아래 1px"), tr("프레임 1px"), tr("밑줄 2px")});
    tone_ = Combo("tone", tr("선 색상"), {tr("강조색"), tr("구분선 색")});
    strength_ = Slider("strength", tr("선 강도"), 10, 100, opacity_);
    Heading(tr("줄 번호와 여백"));
    bar_ = Combo("bar", tr("왼쪽 표시선"), {tr("없음"), "2 px", "3 px", "4 px"});
    gutter_ = Combo("gutter", tr("번호 칸 배경"), {tr("없음"), tr("중립색"), tr("강조색")});
    number_ = Combo("number", tr("번호 글자"), {tr("기본"), tr("굵게"), tr("강조색 · 굵게")});
    Heading(tr("읽기와 포커스"));
    inactive_ = Combo("inactive", tr("포커스 해제"), {tr("중립색으로 변경"), tr("그대로 유지"), tr("강조 숨김")});
    ruler_ = new QCheckBox(tr("읽기 자 · 나머지 줄 흐리게"));
    ruler_->setObjectName("currentLine/ruler");
    Form->addRow(ruler_);

    auto* Group = new QGroupBox(tr("미리보기"));
    Columns->addWidget(Group, 6);
    previewLayout_ = new QVBoxLayout(Group);
    theme_ = new QComboBox;
    theme_->setObjectName("currentLine/theme");
    theme_->setAccessibleName(tr("미리보기 테마"));
    theme_->addItems({tr("라이트"), tr("다크"), tr("남색")});
    theme_->setCurrentIndex(1);
    previewLayout_->addWidget(theme_);
    auto* Checks = new QHBoxLayout;
    focused_ = new QCheckBox(tr("포커스 있음"));
    focused_->setObjectName("currentLine/focused");
    selection_ = new QCheckBox(tr("선택 영역"));
    wrap_ = new QCheckBox(tr("줄 바꿈"));
    for (auto* Field : {focused_, selection_, wrap_}) Checks->addWidget(Field);
    previewLayout_->addLayout(Checks);
    status_ = new QLabel;
    status_->setWordWrap(true);
    previewLayout_->addWidget(status_);
    Layout->addStretch();

    connect(enabled_, &QCheckBox::toggled, this, [this](bool Value) {
        style_.enabled_ = Value;
        refresh();
    });
    connect(preset_, &QComboBox::currentIndexChanged, this, [this](int Index) {
        if (Index == CurrentLineStyle::Custom) style_.preset_ = Index;
        else style_ = CurrentLineStyle::Preset(Index);
        refresh();
    });
    const auto Customize = [this] {
        style_.preset_ = CurrentLineStyle::Custom;
        style_.fill_ = fill_->currentIndex();
        style_.shape_ = shape_->currentIndex();
        style_.edge_ = edge_->currentIndex();
        style_.separator_ = tone_->currentIndex() == 1;
        style_.bar_ = bar_->currentIndex() ? bar_->currentIndex()+1 : 0;
        style_.gutter_ = gutter_->currentIndex();
        style_.number_ = number_->currentIndex();
        style_.inactive_ = inactive_->currentIndex();
        style_.ruler_ = ruler_->isChecked();
        refresh();
    };
    for (auto* Box : {fill_, shape_, edge_, tone_, bar_, gutter_, number_, inactive_})
        connect(Box, &QComboBox::currentIndexChanged, this, Customize);
    connect(ruler_, &QCheckBox::toggled, this, Customize);
    connect(alpha_, &QSlider::valueChanged, this, [this, Customize](int Value) {
        style_.fillLight_ = style_.fillDark_ = Value * .5;
        Customize();
    });
    connect(strength_, &QSlider::valueChanged, this, [this, Customize](int Value) {
        style_.edgeLight_ = style_.edgeDark_ = Value;
        Customize();
    });
    connect(theme_, &QComboBox::currentIndexChanged, this, &CurrentLineSettingsPage::refresh);
    connect(focused_, &QCheckBox::toggled, this, &CurrentLineSettingsPage::updatePreview);
    connect(wrap_, &QCheckBox::toggled, this, &CurrentLineSettingsPage::updatePreview);
    connect(selection_, &QCheckBox::toggled, this, &CurrentLineSettingsPage::selectExample);
    refresh();
}

void CurrentLineSettingsPage::Load(const QJsonObject& Text)
{
    style_ = CurrentLineStyle::FromText(Text);
    refresh();
}

void CurrentLineSettingsPage::refresh()
{
    const auto Set = [](QComboBox* Box, int Index) {
        QSignalBlocker Block(Box);
        Box->setCurrentIndex(Index);
    };
    QSignalBlocker BlockEnabled(enabled_);
    enabled_->setChecked(style_.enabled_);
    Set(preset_, style_.preset_);
    Set(fill_, style_.fill_);
    Set(shape_, style_.shape_);
    Set(edge_, style_.edge_);
    Set(tone_, int(style_.separator_));
    Set(bar_, qMax(0, style_.bar_-1));
    Set(gutter_, style_.gutter_);
    Set(number_, style_.number_);
    Set(inactive_, style_.inactive_);
    QSignalBlocker BlockRuler(ruler_), BlockAlpha(alpha_), BlockStrength(strength_);
    ruler_->setChecked(style_.ruler_);
    const bool Dark = theme_->currentIndex() != 0;
    const double Amount = Dark ? style_.fillDark_ : style_.fillLight_;
    alpha_->setValue(qRound(2 * Amount));
    strength_->setValue(Dark ? style_.edgeDark_ : style_.edgeLight_);
    const bool Tint = style_.fill_ == CurrentLineStyle::Neutral || style_.fill_ == CurrentLineStyle::Accent;
    const bool Border = style_.edge_ != CurrentLineStyle::NoEdge;
    alpha_->setEnabled(Tint);
    strength_->setEnabled(Border);
    tone_->setEnabled(Border);
    amount_->setText(Tint ? QString::number(Amount) + "%" : QStringLiteral("—"));
    opacity_->setText(Border ? QString::number(strength_->value()) + "%" : QStringLiteral("—"));
    preset_->setEnabled(enabled_->isChecked());
    fields_->setEnabled(enabled_->isChecked());
    updatePreview();
}

void CurrentLineSettingsPage::SetPreviewCaret(int Shape, int Width, int Height, bool Hidden)
{
    caretShape_ = Shape;
    width_ = Width;
    height_ = Height;
    hiddenCaret_ = Hidden;
    updatePreview();
}

void CurrentLineSettingsPage::showEvent(QShowEvent* Event)
{
    QWidget::showEvent(Event);
    if (!preview_) {
        preview_ = new ScintillaQtDirectBackend(this, this);
        preview_->widget()->setObjectName("currentLine/preview");
        preview_->widget()->setMinimumSize(232, 220);
        previewLayout_->insertWidget(1, preview_->widget(), 1);
        preview_->setEditorFont(QFont("Consolas", 11));
        preview_->setText(QStringLiteral("void updateView()\n{\n    // 현재 줄과 선택 영역\n    auto theme = getTheme();\n"
            "    const auto line = 1075;\n    if (editor.hasFocus())\n        editor.setColor(theme.currentLineColor());\n"
            "    editor.update();\n}"));
        preview_->applyLanguage("C++");
        preview_->setCursorPosition(4, 15);
        preview_->Send(SCI_SETCARETPERIOD, 0);
        // 커서를 보이게 하는 스크롤이 배치 전(아직 좁은 폭)에 일어나 예제가 가로로 조금 밀린 채 남았다. 배치가 끝난 뒤 왼쪽 끝으로 되돌린다.
        QTimer::singleShot(0, this, [this] { if (preview_) preview_->Send(SCI_SETXOFFSET, 0); });
    }
    updatePreview();
}

void CurrentLineSettingsPage::selectExample()
{
    if (!preview_) return;
    const auto Pos = preview_->Send(SCI_GETCURRENTPOS);
    if (!selection_->isChecked()) {
        preview_->Send(SCI_SETEMPTYSELECTION, Pos);
        return;
    }
    const auto Start = preview_->Send(SCI_WORDSTARTPOSITION, Pos, 1);
    const auto End = preview_->Send(SCI_WORDENDPOSITION, Pos, 1);
    preview_->Send(SCI_SETSEL, Start, End);
}

void CurrentLineSettingsPage::updatePreview()
{
    if (!preview_ || !isVisible()) return;
    using namespace fm::style;
    const auto VariantId = theme_->currentIndex() == 2 ? Variant::Navy : theme_->currentIndex() == 1 ? Variant::Dark : Variant::Light;
    const auto& Palette = fm::style::ThemeManager::instance().colors(Design::PaperFluent, VariantId);
    const auto Colors = hc::defaults::edit::Colors<Token>(Palette, Palette.isDark());
    auto Settings = ScintillaEditorSettings::standard();
    Settings.currentLineStyle_ = style_;
    Settings.wrapMode = wrap_->isChecked() ? ScintillaEditorSettings::WrapWord : ScintillaEditorSettings::WrapNone;
    Settings.readOnly = true;
    Settings.showCodeFolding = false;
    Settings.changeHistoryMode = ScintillaEditorSettings::ChangeHistoryOff;
    Settings.lineNumberMarginDigits = 2;
    Settings.caret_.language_ = ScintillaEditorSettings::CaretOptions::Off;
    Settings.caret_.hidden_ = hiddenCaret_ || !focused_->isChecked();
    Settings.caret_.insert_ = {caretShape_, width_, height_};
    preview_->applySettings(Settings);
    const auto Sci = [](QColor C) { return qintptr(C.red() | (C.green() << 8) | (C.blue() << 16)); };
    preview_->Send(SCI_STYLESETFORE, STYLE_DEFAULT, Sci(Palette[Token::Fg]));
    preview_->Send(SCI_STYLESETBACK, STYLE_DEFAULT, Sci(Palette[Token::Surface]));
    preview_->Send(SCI_STYLECLEARALL);
    if (const auto* Profile = TextLexerRegistry::instance().profileForDisplayName("C++")) {
        for (auto I = Profile->styles.begin(); I != Profile->styles.end(); ++I)
            preview_->Send(SCI_STYLESETFORE, I.key(), Sci(Colors.value("text.lexer." + I.value(), Palette[Token::Fg])));
    }
    preview_->Send(SCI_STYLESETFORE, STYLE_LINENUMBER, Sci(Palette[Token::Fg3]));
    preview_->Send(SCI_STYLESETBACK, STYLE_LINENUMBER, Sci(Palette[Token::Win]));
    for (int Element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_INACTIVE_BACK})
        preview_->Send(SCI_SETELEMENTCOLOUR, Element, Sci(Palette[Token::AccentSoft]) | 0xff000000u);
    for (int Element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_INACTIVE_TEXT})
        preview_->Send(SCI_SETELEMENTCOLOUR, Element, Sci(Palette[Token::Fg]) | 0xff000000u);
    preview_->Send(SCI_SETCARETFORE, Sci(Palette[Token::Focus]));
    preview_->SetCurrentLineColors({Colors["text.currentLineFrame"], Colors["text.currentLineGutter"],
        Colors["text.currentLineNumber"], Colors["text.currentLineFrameInactive"], Colors["text.currentLineGutterInactive"],
        Colors["text.currentLineNumberInactive"], Palette[Token::Alt], Palette[Token::Accent]});
    preview_->SetPreviewFocus(focused_->isChecked());
    status_->setText(style_.shape_ == CurrentLineStyle::Capsule && style_.edge_ != CurrentLineStyle::NoEdge
        ? tr("캡슐은 테두리를 둥근 외곽선으로 표시합니다.") : tr("줄을 클릭하거나 ↑ ↓ 키로 이동하세요."));
}

}
