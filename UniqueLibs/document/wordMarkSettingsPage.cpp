#include "stdafx.h"
#include "wordMarkSettingsPage.hpp"

/// 모듈
#include "text/ScintillaEditorSettings.h"
#include "text/ScintillaQtDirectBackend.h"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/MarkBar.h>
#include <fmwidgets/WrapCheckBox.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QColorDialog>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document {

namespace
{
    const fm::style::ThemeColors& themeColors(bool Dark)
    {
        auto& Themes = fm::style::ThemeManager::instance();
        return Themes.colors(Dark ? fm::style::Variant::Dark : fm::style::Variant::Light);
    }
}

WordMarkSettingsPage::WordMarkSettingsPage(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("wordMarkPage");
    auto* Layout = new QVBoxLayout(this);
    Layout->setContentsMargins(0, 0, 0, 0);
    Layout->setSpacing(16);
    auto* Cards = new QHBoxLayout;
    Cards->setSpacing(16);
    Layout->addLayout(Cards);
    const auto Card = [&](const QString& Title) {
        auto* Group = new QGroupBox(Title);
        auto* Column = new QVBoxLayout(Group);
        Column->setContentsMargins(16, 12, 16, 16);
        Column->setSpacing(8);
        Cards->addWidget(Group, 1);
        return Column;
    };
    const auto Check = [this](QVBoxLayout* Column, const char* Name, const QString& Text, bool WordMarkSettings::* Value) {
        auto* Box = new fm::ui::WrapCheckBox(Text);
        Box->setObjectName(QStringLiteral("wordMark/") + QLatin1String(Name));
        Column->addWidget(Box);
        connect(Box, &QCheckBox::toggled, this, [this, Value](bool On) { style_.*Value = On; refresh(); });
        return Box;
    };
    const auto Checks = [](QVBoxLayout* Column) {
        auto* Group = new QVBoxLayout;
        Group->setSpacing(2);
        Column->addLayout(Group);
        return Group;
    };
    const auto Field = [](QVBoxLayout* Column, const QString& Label) {
        auto* Row = new QHBoxLayout;
        Row->setSpacing(8);
        auto* Name = new QLabel(Label);
        Name->setMinimumWidth(32);
        Row->addWidget(Name);
        Column->addLayout(Row);
        return Row;
    };
    const auto Combo = [](QHBoxLayout* Row, const char* Name, const QString& Label, const QStringList& Items) {
        auto* Box = new QComboBox;
        Box->setObjectName(QStringLiteral("wordMark/") + QLatin1String(Name));
        Box->setAccessibleName(Label);
        Box->addItems(Items);
        Row->addWidget(Box, 1);
        return Box;
    };
    // The order of WordMarkSettings::Shape.
    const QStringList Shapes{tr("채움 + 테두리"), tr("채움"), tr("테두리"), tr("밑줄")};

    auto* Same = Card(tr("같은 단어 강조"));
    occurrence_ = Check(Same, "occurrence", tr("같은 단어를 자동으로 강조"), &WordMarkSettings::occurrence_);
    target_ = Combo(Field(Same, tr("대상")), "target", tr("같은 단어 강조 대상"), {tr("커서가 놓인 단어와 선택한 글자"), tr("선택한 글자만")});
    auto* Look = Field(Same, tr("모양"));
    shape_ = Combo(Look, "shape", tr("같은 단어 강조 모양"), Shapes);
    ink_ = new QPushButton;
    ink_->setObjectName("wordMark/occurrenceColor");
    ink_->setAccessibleName(tr("같은 단어 강조 색"));
    auto* InkMenu = new QMenu(ink_);
    InkMenu->addAction(tr("테마 색"), this, [this] { style_.occurrenceColor_ = {}; refresh(); });
    InkMenu->addAction(tr("다른 색…"), this, [this] {
        const auto Next = QColorDialog::getColor(style_.OccurrenceInk(fm::style::ThemeManager::instance().colors().isDark()), this, tr("같은 단어 강조 색"));
        if (Next.isValid()) { style_.occurrenceColor_ = Next; refresh(); }
    });
    ink_->setMenu(InkMenu);
    Look->addWidget(ink_);
    auto* SameChecks = Checks(Same);
    occurrenceCase_ = Check(SameChecks, "occurrenceCase", tr("대소문자 구분"), &WordMarkSettings::occurrenceCase_);
    occurrenceWord_ = Check(SameChecks, "occurrenceWord", tr("단어 단위로 일치"), &WordMarkSettings::occurrenceWord_);
    occurrenceMap_ = Check(SameChecks, "occurrenceMap", tr("미니맵과 스크롤 막대에 표시"), &WordMarkSettings::occurrenceMap_);
    Same->addStretch(1);

    auto* Marks = Card(tr("색 표시"));
    markShape_ = Combo(Field(Marks, tr("모양")), "markShape", tr("색 표시 모양"), Shapes);
    auto* Colors = Field(Marks, tr("색"));
    for (int Slot = 0; Slot < WordMarkSettings::SlotCount; ++Slot) {
        auto* Button = colors_[Slot] = new QPushButton;
        const QString Name = tr("%1번 색").arg(Slot + 1);
        Button->setObjectName(QStringLiteral("wordMark/color%1").arg(Slot + 1));
        Button->setAccessibleName(Name);
        Button->setMinimumWidth(40);
        Colors->addWidget(Button, 1);
        connect(Button, &QPushButton::clicked, this, [this, Slot, Name] {
            const auto Next = QColorDialog::getColor(style_.colors_[Slot], this, Name);
            if (Next.isValid()) { style_.colors_[Slot] = Next; refresh(); }
        });
    }
    auto* MarkChecks = Checks(Marks);
    markCase_ = Check(MarkChecks, "markCase", tr("대소문자 구분"), &WordMarkSettings::markCase_);
    markWord_ = Check(MarkChecks, "markWord", tr("단어 단위로 일치"), &WordMarkSettings::markWord_);
    markMap_ = Check(MarkChecks, "markMap", tr("미니맵과 스크롤 막대에 표시"), &WordMarkSettings::markMap_);
    markBar_ = Check(MarkChecks, "markBar", tr("편집기 아래에 표시 목록 보기"), &WordMarkSettings::markBar_);
    Marks->addStretch(1);

    auto* Group = new QGroupBox(tr("미리보기"));
    Layout->addWidget(Group);
    Layout->addStretch(1);
    previewLayout_ = new QHBoxLayout(Group);
    previewLayout_->setContentsMargins(16, 12, 16, 16);
    previewLayout_->setSpacing(16);
    auto* Side = new QVBoxLayout;
    Side->setSpacing(8);
    previewLayout_->addLayout(Side, 2);
    theme_ = new QComboBox;
    theme_->setObjectName("wordMark/theme");
    theme_->setAccessibleName(tr("미리보기 테마"));
    theme_->addItems({tr("라이트"), tr("다크")});
    theme_->setCurrentIndex(fm::style::ThemeManager::instance().colors().isDark() ? 1 : 0);
    Side->addWidget(theme_);
    note_ = new QLabel;
    note_->setObjectName("wordMark/note");
    note_->setWordWrap(true);
    note_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    Side->addWidget(note_, 1);

    connect(theme_, &QComboBox::currentIndexChanged, this, &WordMarkSettingsPage::updatePreview);
    connect(target_, &QComboBox::currentIndexChanged, this, [this](int Index) { style_.selectionOnly_ = Index == 1; refresh(); });
    connect(shape_, &QComboBox::currentIndexChanged, this, [this](int Index) { style_.occurrenceShape_ = WordMarkSettings::Shape(Index); refresh(); });
    connect(markShape_, &QComboBox::currentIndexChanged, this, [this](int Index) { style_.markShape_ = WordMarkSettings::Shape(Index); refresh(); });
    // The swatches are mixed with the surface color of the theme.
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &WordMarkSettingsPage::refresh);
    Load({});
}

void WordMarkSettingsPage::Load(const QJsonObject& Data)
{
    style_ = WordMarkSettings::FromJson(Data);
    const auto Set = [](QCheckBox* Box, bool On) { const QSignalBlocker Block(Box); Box->setChecked(On); };
    const auto Pick = [](QComboBox* Box, int Index) { const QSignalBlocker Block(Box); Box->setCurrentIndex(Index); };
    Set(occurrence_, style_.occurrence_);
    Pick(target_, style_.selectionOnly_ ? 1 : 0);
    Pick(shape_, int(style_.occurrenceShape_));
    Set(occurrenceCase_, style_.occurrenceCase_);
    Set(occurrenceWord_, style_.occurrenceWord_);
    Set(occurrenceMap_, style_.occurrenceMap_);
    Pick(markShape_, int(style_.markShape_));
    Set(markCase_, style_.markCase_);
    Set(markWord_, style_.markWord_);
    Set(markMap_, style_.markMap_);
    Set(markBar_, style_.markBar_);
    refresh();
}

void WordMarkSettingsPage::showEvent(QShowEvent* Event)
{
    QWidget::showEvent(Event);
    if (!preview_)
        createPreview();
}

void WordMarkSettingsPage::refresh()
{
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    const bool Dark = Colors.isDark();
    const qreal Ratio = devicePixelRatioF();
    ink_->setText(style_.occurrenceColor_.isValid() ? style_.occurrenceColor_.name().toUpper() : tr("테마 색"));
    ink_->setIcon(QIcon(fm::ui::MarkBar::swatch(style_.OccurrenceInk(Dark), 0, Colors, Ratio)));
    for (int Slot = 0; Slot < WordMarkSettings::SlotCount; ++Slot) {
        colors_[Slot]->setIcon(QIcon(fm::ui::MarkBar::swatch(style_.colors_[Slot], Slot + 1, Colors, Ratio)));
        colors_[Slot]->setToolTip(tr("%1번 색 %2").arg(Slot + 1).arg(style_.colors_[Slot].name().toUpper()));
    }
    for (QWidget* Field : QList<QWidget*>{target_, shape_, ink_, occurrenceCase_, occurrenceWord_, occurrenceMap_})
        Field->setEnabled(style_.occurrence_);
    note_->setText(!style_.occurrence_ ? tr("같은 단어 강조를 껐습니다. 색 표시만 나타납니다.")
        : style_.selectionOnly_ ? tr("회색은 글자를 선택했을 때만 나타납니다. 번호 색은 직접 표시한 단어입니다.")
        : tr("회색은 커서가 놓인 단어, 번호 색은 직접 표시한 단어입니다."));
    updatePreview();
}

void WordMarkSettingsPage::createPreview()
{
    preview_ = new ScintillaQtDirectBackend(this, this);
    preview_->widget()->setObjectName("wordMark/preview");
    preview_->widget()->setMinimumWidth(245);
    previewLayout_->insertWidget(0, preview_->widget(), 5);
    preview_->setEditorFont(QFont(QStringLiteral("Consolas"), 11));
    preview_->setText(QStringLiteral(
        "WARN  worker-1 offset=4096 retry\n"
        "INFO  worker-2 offset=8192 done\n"
        "ERROR worker-1 offset=4096\n"
        "WARN  worker-2 offset=9216 retry\n"
        "INFO  worker-2 offset=9216 done"));
    auto Settings = ScintillaEditorSettings::standard();
    Settings.readOnly = true;
    Settings.showCodeFolding = false;
    Settings.showLineNumbers = true;
    Settings.lineNumberMarginDigits = 2;
    Settings.wrapMode = ScintillaEditorSettings::WrapNone;
    Settings.currentLineStyle_.enabled_ = false;
    Settings.changeHistoryMode = ScintillaEditorSettings::ChangeHistoryOff;
    preview_->applySettings(Settings);
    // The caret rests in "offset", the word shown in grey.
    preview_->setCursorPosition(1, 18);
    preview_->Send(SCI_SETCARETPERIOD, 0);
    preview_->Send(SCI_SETMARGINLEFT, 0, 8);
    preview_->Send(SCI_SETHSCROLLBAR, 0);
    preview_->Send(SCI_SETVSCROLLBAR, 0);
    // All lines fit, so the preview never scrolls.
    preview_->widget()->setFixedHeight(int(preview_->Send(SCI_GETLINECOUNT) * preview_->Send(SCI_TEXTHEIGHT, 0)) + 4);
    QTimer::singleShot(0, this, [this] {
        preview_->Send(SCI_SETXOFFSET, 0);
        preview_->Send(SCI_SETFIRSTVISIBLELINE, 0);
    });
    updatePreview();
}

void WordMarkSettingsPage::updatePreview()
{
    if (!preview_)
        return;
    using Token = fm::style::Token;
    const bool Dark = theme_->currentIndex() == 1;
    const auto& Colors = themeColors(Dark);
    const auto Bgr = [&Colors](Token Name) { const QColor Value = Colors[Name]; return qintptr(Value.red() | (Value.green() << 8) | (Value.blue() << 16)); };
    preview_->Send(SCI_STYLESETFORE, STYLE_DEFAULT, Bgr(Token::Fg));
    preview_->Send(SCI_STYLESETBACK, STYLE_DEFAULT, Bgr(Token::Surface));
    preview_->Send(SCI_STYLECLEARALL);
    preview_->Send(SCI_STYLESETFORE, STYLE_LINENUMBER, Bgr(Token::Fg3));
    preview_->Send(SCI_STYLESETBACK, STYLE_LINENUMBER, Bgr(Token::Win));
    preview_->Send(SCI_SETCARETFORE, quintptr(Bgr(Token::Focus)));
    style_.Apply(*preview_, Dark);
    const QByteArray Text = preview_->text().toUtf8();
    const auto Paint = [&](int Indicator, const QByteArray& Word) {
        preview_->clearAllIndicator(Indicator);
        if (Word.isEmpty())
            return;
        for (qsizetype At = 0; (At = Text.indexOf(Word, At)) >= 0; At += Word.size())
            preview_->applyIndicator(Indicator, int(At), int(Word.size()));
    };
    const QByteArrayList Marked{"WARN", "done", "worker-1", "ERROR", "worker-2"};
    for (int Slot = 0; Slot < WordMarkSettings::SlotCount; ++Slot)
        Paint(WordMarkSettings::MarkIndicator + Slot, Marked[Slot]);
    Paint(WordMarkSettings::OccurrenceIndicator, style_.occurrence_ && !style_.selectionOnly_ ? "offset" : "");
}

}
