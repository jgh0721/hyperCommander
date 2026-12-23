#include "stdafx.h"
#include "documentSettingsDialog.hpp"
#include "currentLineSettingsPage.hpp"
#include "wordMarkSettingsPage.hpp"
#include "text/searchHighlightStyle.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "documentShortcutRegistry.hpp"
#include "documentRecoveryMaintenance.hpp"
#include "rstProjectDialogs.hpp"
#include "rst/pythonEnvManager.hpp"
#include "rst/rstWorkspaceController.hpp"
#include "tools/epub/render/readingSettings.hpp"
#include <QDir>
#include <QFileInfo>
#include <QLineEdit>
#include <QDesktopServices>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QUrl>
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include <QAction>
#include <QCheckBox>
#include <QButtonGroup>
#include <QPainter>
#include <QSlider>
#include <QToolButton>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFileDialog>
#include <QStandardPaths>
#include <QScreen>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QTimer>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include "commonLibs/document/documentFormatSupport.hpp"
#include "UniqueLibs/document/sqlite/sqliteHistory.hpp"
#include "UniqueLibs/document/sqlite/sqliteKeyManager.hpp"
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"
#include <QFrame>
#include <QGroupBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QHeaderView>
#include <QColorDialog>
#include <QJsonDocument>
#include <QSignalBlocker>
#include <QRegularExpression>
#include <QSet>
#include "text/TextLexerRegistry.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/ScintillaEditorSettings.h"
#include "core/ThemeManager.h"
#include <Scintilla.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/Glyph.h>
#include <fmwidgets/SegmentedControl.h>
#include <QFutureWatcher>
#include <QLocale>
#include <QProgressBar>
#include <QtConcurrentRun>

namespace hc::document {
class SearchHighlightPage final : public QWidget
{
public:
    SearchHighlightPage(QWidget* Parent, QCheckBox* Minimap) : QWidget(Parent)
    {
        auto* Layout = new QHBoxLayout(this);
        auto* Fields = new QVBoxLayout;
        Layout->addLayout(Fields, 5);
        const auto Row = [&](QString Key, QString Label, bool Current) {
            Fields->addWidget(new QLabel(Label));
            auto* Line = new QHBoxLayout;
            Fields->addLayout(Line);
            auto* Mode = new QComboBox;
            Mode->setAccessibleName(Label);
            Mode->setObjectName("searchHighlight/" + Key);
            Mode->addItems({tr("채움 + 테두리"), tr("채움"), tr("테두리"), tr("밑줄")});
            if (!Current) Mode->addItem(tr("표시 안 함"));
            Line->addWidget(Mode, 1);
            auto* Color = new QPushButton;
            Color->setObjectName("searchHighlight/" + Key + "Color");
            Color->setAccessibleName(Label + tr(" 색상"));
            Line->addWidget(Color);
            connect(Color, &QPushButton::clicked, this, [this, Current, Label] {
                auto& Ink = Current ? style_.activeColor_ : style_.otherColor_;
                const auto Next = QColorDialog::getColor(Ink, this, Label);
                if (Next.isValid()) { Ink = Next; refresh(); }
            });
            connect(Mode, &QComboBox::currentIndexChanged, this, [this, Current](int Shape) {
                (Current ? style_.active_ : style_.other_) = Shape;
                refresh();
            });
            return Mode;
        };
        active_ = Row("active", tr("현재 결과"), true);
        other_ = Row("other", tr("나머지 결과"), false);
        auto* Line = new QHBoxLayout;
        Fields->addLayout(Line);
        Line->addWidget(new QLabel(tr("선 두께")));
        width_ = new QSlider(Qt::Horizontal);
        width_->setObjectName("searchHighlight/width");
        width_->setAccessibleName(tr("선 두께"));
        width_->setRange(1,4);
        Line->addWidget(width_, 1);
        Line->addWidget(size_ = new QLabel);
        number_ = new QCheckBox(tr("현재 결과의 줄 번호 강조"));
        number_->setObjectName("searchHighlight/number");
        Fields->addWidget(number_);
        auto* Marks = new QCheckBox(tr("미니맵에 결과 표시"));
        Marks->setChecked(Minimap->isChecked());
        Marks->setObjectName("searchHighlight/minimap");
        Fields->addWidget(Marks);
        // Both tabs edit the same preference, including imported profiles.
        connect(Marks, &QCheckBox::toggled, Minimap, &QCheckBox::setChecked);
        connect(Minimap, &QCheckBox::toggled, Marks, &QCheckBox::setChecked);
        Fields->addStretch();
        connect(number_, &QCheckBox::toggled, this, [this](bool On) { style_.number_ = On; refresh(); });
        connect(width_, &QSlider::valueChanged, this, [this](int Width) { style_.width_ = Width; refresh(); });
        auto* Group = new QGroupBox(tr("미리보기"));
        Layout->addWidget(Group, 6);
        previewLayout_ = new QVBoxLayout(Group);
        theme_ = new QComboBox;
        theme_->setAccessibleName(tr("미리보기 테마"));
        theme_->addItems({tr("다크"),tr("라이트")});
        previewLayout_->addWidget(theme_);
        connect(theme_, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
        auto* Note = new QLabel(tr("채움색에 따라 검정 또는 흰색 글자를 사용합니다. 테두리와 밑줄은 본문 글자색을 유지합니다."));
        Note->setWordWrap(true);
        previewLayout_->addWidget(Note);
    }
    void Load(const QJsonObject& Data)
    {
        style_ = SearchHighlightStyle::FromJson(Data);
        active_->setCurrentIndex(style_.active_);
        other_->setCurrentIndex(style_.other_);
        width_->setValue(style_.width_);
        number_->setChecked(style_.number_);
        refresh();
    }
    QJsonObject Save() const { return style_.Save(); }

protected:
    void showEvent(QShowEvent* Event) override
    {
        QWidget::showEvent(Event);
        if (!preview_) {
            preview_ = new ScintillaQtDirectBackend(this, this);
            preview_->widget()->setObjectName("searchHighlight/preview");
            preview_->widget()->setMinimumSize(245, 174);
            previewLayout_->insertWidget(1,preview_->widget(),1);
            preview_->setText(tr("찻잔을 든 프랑이 문을 열었다.\n“프랑, 잠깐만 기다려요.”\n“네?”\n프랑은 다시 고개를 돌렸다."));
            auto Settings = ScintillaEditorSettings::standard();
            Settings.readOnly = true;
            Settings.showCodeFolding = false;
            Settings.showLineNumbers = true;
            Settings.lineNumberMarginDigits = 2;
            Settings.currentLineStyle_.enabled_ = false;
            Settings.caret_.hidden_ = true;
            Settings.changeHistoryMode = ScintillaEditorSettings::ChangeHistoryOff;
            preview_->applySettings(Settings);
            const auto Text = preview_->text().toUtf8();
            const auto Term = tr("프랑").toUtf8();
            int Index = 0;
            for (int Pos = 0; !Term.isEmpty() && (Pos = int(Text.indexOf(Term,Pos))) >= 0; Pos += int(Term.size())) {
                const bool Active = ++Index == 2;
                preview_->applyIndicator(Active ? SearchHighlightStyle::Active : SearchHighlightStyle::Other, Pos, int(Term.size()));
                preview_->applyIndicator(Active ? SearchHighlightStyle::ActiveText : SearchHighlightStyle::OtherText, Pos, int(Term.size()));
            }
        }
        refresh();
    }
private:
    void refresh()
    {
        const auto Swatch = [this](const QString& Key, QColor Color) {
            auto* Button = findChild<QPushButton*>("searchHighlight/" + Key + "Color");
            QPixmap Icon(16,16);
            Icon.fill(Color);
            Button->setIcon(QIcon(Icon));
            Button->setText(Color.name().toUpper());
            Button->setEnabled(Key == "active" || style_.other_ != SearchHighlightStyle::Hidden);
        };
        Swatch("active",style_.activeColor_);
        Swatch("other",style_.otherColor_);
        size_->setText(tr("%1 px").arg(style_.width_));
        width_->setEnabled(style_.active_ != SearchHighlightStyle::Fill ||
            (style_.other_ != SearchHighlightStyle::Fill && style_.other_ != SearchHighlightStyle::Hidden));
        if (!preview_) return;
        using namespace fm::style;
        const auto& Palette = fm::style::ThemeManager::instance().colors(Design::PaperFluent,
            theme_->currentIndex() ? Variant::Light : Variant::Dark);
        const auto Sci = [](QColor C) { return C.red() | (C.green()<<8) | (C.blue()<<16); };
        preview_->Send(SCI_STYLESETFORE, STYLE_DEFAULT, Sci(Palette[Token::Fg]));
        preview_->Send(SCI_STYLESETBACK, STYLE_DEFAULT, Sci(Palette[Token::Surface]));
        preview_->Send(SCI_STYLECLEARALL);
        preview_->Send(SCI_STYLESETFORE, STYLE_LINENUMBER, Sci(Palette[Token::Fg3]));
        preview_->Send(SCI_STYLESETBACK, STYLE_LINENUMBER, Sci(Palette[Token::Win]));
        style_.Apply(*preview_);
        preview_->SetSearchLine(style_.number_ ? 1 : -1, style_.activeColor_);
    }
    SearchHighlightStyle style_;
    QComboBox *active_, *other_, *theme_;
    QSlider* width_;
    QLabel* size_;
    QCheckBox* number_;
    QVBoxLayout* previewLayout_;
    ScintillaQtDirectBackend* preview_ = nullptr;
};

namespace {
class CaretPreview final : public QWidget
{
public:
    using QWidget::QWidget;
    struct Sample {
        QString title_, text_, tag_;
        int position_, shape_, thickness_;
        bool korean_, underline_, selected_;
    };
    QList<Sample> samples_;
    bool dark_ = false, colors_ = false;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        const QColor Paper(dark_ ? "#192538" : "#ffffff");
        const QColor Text(dark_ ? "#e6eff9" : "#21364e");
        Painter.fillRect(rect(), Paper);
        int Top = 0;
        for (const auto& Row : samples_) {
            const QColor Ink = !colors_ ? Text : Row.korean_ ? QColor(dark_ ? "#ffb581" : "#b64512")
                : QColor(dark_ ? "#82d6ff" : "#0965c6");
            Painter.setFont(font());
            Painter.setPen(Text);
            Painter.drawText(QRect(10, Top, width()-20, 26), Qt::AlignVCenter, Row.title_);
            auto Font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            Font.setPixelSize(21);
            Painter.setFont(Font);
            const auto Metrics = Painter.fontMetrics();
            const int Y = Top + 46, H = 34, Base = Y + (H - Metrics.height())/2 + Metrics.ascent();
            const int X = 14 + Metrics.horizontalAdvance(Row.text_.left(Row.position_));
            const int W = Metrics.horizontalAdvance(Row.text_.at(Row.position_));
            Painter.fillRect(0, Y, width(), H, QColor(dark_ ? "#23354e" : "#edf5ff"));
            if (Row.selected_) Painter.fillRect(14, Y, X - 14, H, QColor(dark_ ? "#365e87" : "#bcdcff"));
            Painter.drawText(14, Base, Row.text_);
            if (Row.underline_) Painter.fillRect(X - Metrics.horizontalAdvance(QStringLiteral("히")), Y + H - 2,
                Metrics.horizontalAdvance(QStringLiteral("히")), 2, Ink);
            if (Row.shape_ == 1) Painter.fillRect(X, Y, Row.thickness_, H, Ink);
            if (Row.shape_ == 2) Painter.fillRect(X, Y + H - Row.thickness_, W, Row.thickness_, Ink);
            if (Row.shape_ == 3) {
                Painter.fillRect(X, Y, W, H, Ink);
                Painter.setPen(Paper);
                Painter.drawText(X, Base, Row.text_.mid(Row.position_, 1));
            }
            if (!Row.tag_.isEmpty()) {
                Painter.setFont(font());
                const QRect Badge(X, Y-20, 21, 20);
                Painter.fillRect(Badge, Ink);
                Painter.setPen(Paper);
                Painter.drawText(Badge, Qt::AlignCenter, Row.tag_);
            }
            Top += 90;
        }
    }
};

// A labelled switch row: caption at the left edge, switch at the right edge (Paper Fluent board, as in the product settings).
QWidget* SwitchRow(QCheckBox* Check, QWidget* Parent)
{
    auto* Row = new QWidget(Parent); auto* Layout = new QHBoxLayout(Row); Layout->setContentsMargins(0, 0, 0, 0);
    auto* Caption = new QLabel(Check->text(), Row); Caption->setBuddy(Check); Caption->setWordWrap(true); Caption->setToolTip(Check->toolTip());
    Check->setAccessibleName(QString(Check->text()).remove('&')); Check->setText({}); fm::style::setSwitch(Check);
    Layout->addWidget(Caption, 1); Layout->addWidget(Check, 0, Qt::AlignRight | Qt::AlignVCenter);
    return Row;
}
}
DocumentSettingsDialog::DocumentSettingsDialog(QString Path, const QList<QAction*>& Actions, QWidget* Parent, const QString& InitialShortcutScope)
    : QDialog(Parent), path_(std::move(Path))
{
    hc::fonts::RegisterBundledFonts();
    setObjectName("documentSettingsDialog"); setWindowTitle(tr("설정"));
    const auto Screen = screen()->availableGeometry().size(); resize(qMin(900, Screen.width() - 40), qMin(680, Screen.height() - 60));
    // Same arrangement as the product settings (board Set-*): a soft-selection category column, a page heading,
    // titled cards with switch rows, and a footer band with the status at the left and the buttons at the right.
    fm::style::setDensity(this, fm::style::Density::Settings);
    auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(0);
    auto* Body = new QHBoxLayout; Body->setContentsMargins(12, 12, 4, 12); Body->setSpacing(12);
    auto* List = new QListWidget(this); List->setObjectName("settingsCategories");
    List->addItems({tr("공통"), tr("세션 · 복구"), tr("텍스트 편집기"), tr("단축키"),tr("EPUB"),tr("마크다운"),tr("reStructuredText"),tr("이미지 뷰어"),tr("탐색기 · 워크스페이스"),tr("SQLite")}); List->setFixedWidth(180);
    List->setProperty(fm::style::props::kSoftSelection, true); List->setFrameShape(QFrame::NoFrame);
    for (int Row = 0; Row < List->count(); ++Row) List->item(Row)->setSizeHint(QSize(0, 30));
    auto* Pages = new QStackedWidget(this); Body->addWidget(List); Body->addWidget(Pages, 1); Layout->addLayout(Body, 1);
    connect(List, &QListWidget::currentRowChanged, Pages, &QStackedWidget::setCurrentIndex); List->setCurrentRow(0);
    auto AddCategory = [Pages](const QString& Title, const QString& Subtitle, QWidget* BodyWidget) {
        auto* Category = new QWidget(Pages);
        auto* Column = new QVBoxLayout(Category);
        Column->setContentsMargins(0, 0, 8, 0);
        Column->setSpacing(12);
        auto* Header = new fm::ui::DialogHeader(Category);
        Header->setTitle(Title);
        Header->setSubtitle(Subtitle);
        Header->setSubtitleWrap(true);
        Column->addWidget(Header);
        Column->addWidget(BodyWidget, 1);
        Pages->addWidget(Category);
    };
    auto ScrollBody = [](QScrollArea* Scroll) {
        Scroll->setWidgetResizable(true);
        Scroll->setFrameShape(QFrame::NoFrame);
        auto* Content = new QWidget(Scroll);
        auto* Column = new QVBoxLayout(Content);
        Column->setContentsMargins(0, 0, 4, 0);
        Column->setSpacing(12);
        Scroll->setWidget(Content);
        return Column;
    };
    auto Page = [&](const QString& Title, const QString& Subtitle) {
        auto* Scroll = new QScrollArea(Pages);
        AddCategory(Title, Subtitle, Scroll);
        return ScrollBody(Scroll);
    };
    auto TabbedPage = [&](const QString& Title, const QString& Subtitle, const QString& Name) {
        auto* Tabs = new QTabWidget(Pages);
        Tabs->setObjectName(Name);
        Tabs->setDocumentMode(true);
        AddCategory(Title, Subtitle, Tabs);
        return Tabs;
    };
    auto Tab = [&](QTabWidget* Tabs, const QString& Title) {
        auto* Scroll = new QScrollArea(Tabs);
        auto* Column = ScrollBody(Scroll);
        Column->setContentsMargins(0, 12, 4, 0);
        Tabs->addTab(Scroll, Title);
        return Column;
    };
    auto Card = [](QVBoxLayout* Column, const QString& Title) {
        auto* Group = new QGroupBox(Title, Column->parentWidget()); auto* Form = new QFormLayout(Group);
        Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        // 카드 여백 16 · 레이블 열 160 + 16 · 줄 간격 8(시안 ed-30-preferences — HC 환경 설정 카드와 같다)
        fm::ui::setupCardForm(Form);
        Column->addWidget(Group); return Form;
    };
    auto Note = [this](QFormLayout* Form, const QString& Text) {
        auto* Label = new QLabel(Text, this); Label->setWordWrap(true); Form->addRow(Label);
    };
    auto Combo = [&](QFormLayout* Form, const QString& Key, const QString& Label, const QStringList& Labels, const QVariantList& Values) {
        auto* Field = new QComboBox(this); for (int Index = 0; Index < Labels.size(); ++Index) Field->addItem(Labels[Index], Values[Index]);
        Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field; Form->addRow(Label, Field);
    };
    auto Check = [&](QFormLayout* Form, const QString& Key, const QString& Label) {
        auto* Field = new QCheckBox(Label, this); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); Field->setObjectName(Key);
        controls_[Key] = Field; Form->addRow(SwitchRow(Field, Form->parentWidget()));
    };
    auto Spin = [&](QFormLayout* Form, const QString& Key, const QString& Label, int Minimum, int Maximum) {
        auto* Field = new QSpinBox(this); Field->setRange(Minimum, Maximum); Field->setProperty("defaultValue", hc::defaults::edit::ViewValue("textView/" + Key));
        Field->setObjectName("documentViews/textView/" + Key); controls_[Field->objectName()] = Field; Form->addRow(Label, Field);
    };
    // Font names must not widen the card past the page; the list still shows full names.
    auto FontField = [&](QFormLayout* Form, const QString& Key, const QString& Label) {
        auto* Field = new QFontComboBox(this); Field->setObjectName("documentViews/textView/" + Key);
        Field->setProperty("defaultValue", hc::defaults::edit::ViewValue("textView/" + Key));
        Field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Field->setMinimumContentsLength(12);
        controls_[Field->objectName()] = Field; Form->addRow(Label, Field);
    };
    auto* General = Page(tr("공통"), tr("테마와 메뉴·도구모음 표시, 창 동작과 설정 파일을 관리합니다."));
    auto* Display = Card(General, tr("화면"));
    Combo(Display, "appearance/documentWorkspace/themeMode", tr("테마"), {tr("본체 따르기"), tr("시스템"), tr("밝게"), tr("어둡게")}, {"product", "system", "light", "dark"});
    Note(Display, tr("색과 강조색은 HyperCommander 설정을 따릅니다. 밝게·어둡게만 편집기에서 따로 고를 수 있습니다."));
    for (const auto& Key : {QString("mainMenuMode"), QString("mainToolbarMode")})
        Combo(Display, "appearance/documentWorkspace/" + Key, Key == "mainMenuMode" ? tr("메뉴 표시") : tr("도구모음 표시"), {tr("자동"), tr("표시"), tr("숨기기")}, {"recommended", "show", "hide"});
    auto* WindowCard = Card(General, tr("창"));
    Check(WindowCard, "documentViews/common/closeViewerOnEscape", tr("ESC 키를 눌러 창 닫기 (HyperViewer 전용)"));
    Combo(WindowCard, "documentViews/common/newDocumentAction", tr("Ctrl+N 동작"),
        {tr("형식 선택 창 표시"), tr("텍스트 문서 바로 만들기"), tr("Markdown 문서 바로 만들기"), tr("reStructuredText 문서 바로 만들기")}, {"ask", "text", "markdown", "rst"});
    Note(WindowCard, tr("형식 선택 창은 마지막으로 만든 형식을 먼저 고릅니다. 열린 채 Ctrl+N을 다시 누르면 고른 형식을 만듭니다. "
        "형식별 명령(새 텍스트 문서 · 새 Markdown 문서 · 새 EPUB 책 · 새 이미지)은 단축키 페이지에서 키를 지정할 수 있습니다."));
    auto* Recent = Card(General, tr("최근 항목"));
    Check(Recent, "documentViews/recent/enabled", tr("최근 항목 기록"));
    {
        auto* Field = new QSpinBox(this); Field->setRange(0, 15); Field->setObjectName("documentViews/recent/menuCount");
        Field->setProperty("defaultValue", hc::defaults::edit::SettingValue("documentViews/recent/menuCount")); controls_[Field->objectName()] = Field;
        Recent->addRow(tr("파일 메뉴에 표시할 개수"), Field);
    }
    Note(Recent, tr("0이면 파일 메뉴의 최근 항목 구획을 숨깁니다. 기록을 끄면 새 기록만 멈추고, 있던 목록은 지우기 전까지 남습니다. HyperEditor와 HyperViewer가 같은 목록을 씁니다."));
    auto* ClearRecent = new QPushButton(tr("최근 항목 지우기…"), this); ClearRecent->setObjectName("settingsClearRecent");
    auto* ClearRow = new QHBoxLayout; ClearRow->addWidget(ClearRecent); ClearRow->addStretch(); Recent->addRow(ClearRow);
    connect(ClearRecent, &QPushButton::clicked, this, &DocumentSettingsDialog::ClearRecentRequested);
    auto* Files = Card(General, tr("설정 파일"));
    auto* Location = new QLabel(tr("설정 파일: %1").arg(QDir::toNativeSeparators(path_)), this); Location->setWordWrap(true); Location->setTextInteractionFlags(Qt::TextSelectableByMouse); Files->addRow(Location);
    auto* Import = new QPushButton(tr("기존 설정 가져오기…"), this); auto* ImportRow = new QHBoxLayout; ImportRow->addWidget(Import); ImportRow->addStretch(); Files->addRow(ImportRow);
    General->addStretch();
    connect(Import, &QPushButton::clicked, this, [this] {
        const auto Directory = QFileDialog::getExistingDirectory(this, tr("기존 설정 폴더 선택"), QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
        if (Directory.isEmpty()) return;
        const auto Source = settings::UnifiedConfig::FileName(Directory); QJsonObject Profile; QString Error;
        if (!settings::UnifiedConfig::Load(Source, Profile, Error, false) || Profile.size() <= 1) { error_->setText(tr("가져올 설정을 읽을 수 없습니다.\n%1\n%2").arg(Source, Error)); return; }
        if (hc::ui::MessageDialog::question(this, tr("기존 설정 가져오기"), tr("%1의 설정을 현재 설정에 가져옵니다. 적용 또는 확인을 누르면 저장됩니다. 원본 파일은 유지됩니다.").arg(QDir::toNativeSeparators(Directory))) != QMessageBox::Yes) return;
        imported_ = Profile; const auto Original = base_;
        for (auto It = Profile.begin(); It != Profile.end(); ++It) base_[It.key()] = It.value();
        loadControls(); base_ = Original; error_->clear();
    });
    // 세션 · 복구: one page for every document kind (text, Markdown, reST, PDF, images, EPUB drafts, archive copies).
    auto* RecoveryColumn = Page(tr("세션 · 복구"), tr("편집 중 복구 사본과 HotExit, 복구 사본을 얼마나 오래 어디에 둘지 정합니다. 모든 문서 종류에 함께 적용합니다."));
    auto* Protection = Card(RecoveryColumn, tr("편집 중 보호"));
    Check(Protection, "documentViews/textView/recoveryEnabled", tr("편집 중 복구 사본 만들기"));
    Note(Protection, tr("예기치 않은 종료에 대비해 수정 내용을 주기적으로 보존합니다. EPUB 편집 초안에도 적용합니다."));
    Combo(Protection, "documentViews/recovery/startupAction", tr("강제 종료 뒤 다시 시작할 때"),
        {tr("복구할지 묻기"), tr("묻지 않고 복구"), tr("묻지 않고 목록에 보관")}, {"ask", "restore", "keep"});
    auto* StartupNote = new QLabel(this); StartupNote->setWordWrap(true); StartupNote->setObjectName("recoveryStartupNote"); Protection->addRow(StartupNote);
    auto* Startup = qobject_cast<QComboBox*>(controls_["documentViews/recovery/startupAction"]);
    const auto RefreshStartup = [Startup, StartupNote] {
        const auto Value = Startup->currentData().toString();
        StartupNote->setText(Value == "restore" ? tr("남은 문서를 바로 엽니다. 원본 파일은 바꾸지 않습니다.")
            : Value == "keep" ? tr("창을 열지 않고 복구 목록에만 남깁니다. 시작할 때 몇 개를 보관했는지 알려 줍니다.")
            : tr("남은 문서를 보여 주고 복구, 목록에 보관, 삭제 중에서 고르게 합니다."));
    };
    connect(Startup, &QComboBox::currentIndexChanged, this, RefreshStartup); RefreshStartup();
    auto* Session = Card(RecoveryColumn, tr("종료와 다시 시작"));
    Check(Session, "documentViews/textView/hotExitEnabled", tr("창을 닫아도 다음 실행에서 이어서 편집 (HotExit)"));
    Note(Session, tr("원본 파일은 저장하지 않습니다. 개별 탭을 닫을 때는 저장 여부를 확인합니다."));
    Check(Session, "documentViews/textView/restoreCleanDocuments", tr("수정하지 않은 문서도 다시 열기"));
    {
        auto* HotExit = qobject_cast<QCheckBox*>(controls_["documentViews/textView/hotExitEnabled"]);
        auto* Periodic = qobject_cast<QCheckBox*>(controls_["documentViews/textView/recoveryEnabled"]);
        auto* Clean = controls_["documentViews/textView/restoreCleanDocuments"];
        auto* Behavior = new QLabel(this); Behavior->setWordWrap(true); Behavior->setObjectName("hotExitBehavior");
        Session->addRow(Behavior);
        const auto Refresh = [HotExit, Periodic, Clean, Behavior] {
            Clean->setEnabled(HotExit->isChecked());
            Behavior->setText(HotExit->isChecked()
                ? (Periodic->isChecked() ? tr("보존에 실패하면 창을 닫지 않습니다.") : tr("정상적으로 창을 닫을 때만 보존합니다. 실행 중 예기치 않게 종료되면 마지막 변경을 복구하지 못할 수 있습니다."))
                : tr("창을 닫을 때 저장 여부를 확인합니다. 기존 복구 사본은 보존 기간이 끝날 때까지 유지합니다."));
        };
        connect(HotExit, &QCheckBox::toggled, this, Refresh); connect(Periodic, &QCheckBox::toggled, this, Refresh); Refresh();
    }
    auto* Retention = Card(RecoveryColumn, tr("보존 기간"));
    Combo(Retention, "documentViews/recovery/retentionDays", tr("복구 사본 보존 기간"), {tr("7일"), tr("14일"), tr("30일 (기본)"), tr("90일"), tr("무제한")}, {7, 14, 30, 90, 0});
    Combo(Retention, "documentViews/recovery/maxMiB", tr("최대 용량"), {tr("256 MiB"), tr("512 MiB"), tr("1 GiB (기본)"), tr("4 GiB"), tr("무제한")}, {256, 512, 1024, 4096, 0});
    Note(Retention, tr("기간은 마지막으로 보존한 시각부터 셉니다. 기간이 지났거나 용량을 넘은 사본은 HyperEditor를 시작할 때 오래된 것부터 삭제합니다. "
        "지금 열려 있는 창의 사본과 다음 실행에서 이어 갈 HotExit 세션은 삭제하지 않습니다."));
    auto* Copies = Card(RecoveryColumn, tr("보존된 복구 사본"));
    recoveryRoot_ = hc::defaults::edit::RecoveryDirectory(QFileInfo(path_).absolutePath());
    if (const auto Notice = recovery::MigrationNotice(recoveryRoot_); !Notice.isEmpty()) {
        QStringList Sources; for (const auto& Source : Notice["sources"].toArray()) Sources.append(Source.toString());
        auto* Moved = new fm::ui::Banner(fm::ui::Banner::Info, fm::ui::glyph::Info,
            tr("복구 사본을 옮겼습니다. 이전 위치(%1)의 사본 %2개를 설정 폴더로 옮겼습니다. 이 안내는 한 번만 표시합니다.").arg(Sources.join(", ")).arg(Notice["count"].toInt()), this);
        Moved->setObjectName("recoveryMigrationNotice"); Copies->addRow(Moved);
        recovery::DismissMigrationNotice(recoveryRoot_);
    }
    {
        auto* Where = new QHBoxLayout; Where->setSpacing(8);
        auto* PathLabel = new QLabel(QDir::toNativeSeparators(recoveryRoot_), this); PathLabel->setObjectName("recoveryLocation");
        PathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse); PathLabel->setWordWrap(true);
        auto* OpenFolder = new QPushButton(tr("폴더 열기"), this); OpenFolder->setObjectName("recoveryOpenFolder"); fm::style::setSmall(OpenFolder);
        Where->addWidget(PathLabel, 1); Where->addWidget(OpenFolder); Copies->addRow(tr("저장 위치"), Where);
        connect(OpenFolder, &QPushButton::clicked, this, [this] { QDir().mkpath(recoveryRoot_); QDesktopServices::openUrl(QUrl::fromLocalFile(recoveryRoot_)); });
    }
    recoveryUsage_ = new QTableWidget(4, 4, this); recoveryUsage_->setObjectName("recoveryUsage");
    recoveryUsage_->setHorizontalHeaderLabels({tr("종류"), tr("개수"), tr("크기"), tr("가장 빠른 만료")});
    recoveryUsage_->verticalHeader()->hide(); recoveryUsage_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    recoveryUsage_->setSelectionMode(QAbstractItemView::NoSelection); recoveryUsage_->setFocusPolicy(Qt::NoFocus);
    recoveryUsage_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    recoveryUsage_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    recoveryUsage_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); recoveryUsage_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    recoveryUsage_->setFixedHeight(recoveryUsage_->horizontalHeader()->sizeHint().height() + 4 * recoveryUsage_->verticalHeader()->defaultSectionSize() + 4);
    Copies->addRow(recoveryUsage_);
    {
        auto* Meter = new QHBoxLayout; Meter->setSpacing(10);
        recoveryMeter_ = new QLabel(this); recoveryMeter_->setObjectName("recoveryMeter");
        recoveryBar_ = new QProgressBar(this); recoveryBar_->setObjectName("recoveryCapacity"); recoveryBar_->setRange(0, 1000); recoveryBar_->setTextVisible(false); recoveryBar_->setMaximumHeight(8);
        Meter->addWidget(recoveryMeter_); Meter->addWidget(recoveryBar_, 1); Copies->addRow(Meter);
    }
    auto* Manage = new QPushButton(tr("복구 사본 관리…"), this); Manage->setObjectName("manageRecoveryCopies");
    recoveryPurge_ = new QPushButton(tr("기간이 지난 사본 없음"), this); recoveryPurge_->setObjectName("recoveryPurge"); recoveryPurge_->setEnabled(false);
    auto* CopyButtons = new QHBoxLayout; CopyButtons->addWidget(Manage); CopyButtons->addWidget(recoveryPurge_); CopyButtons->addStretch(); Copies->addRow(CopyButtons);
    recoveryStatus_ = new QLabel(this); recoveryStatus_->setObjectName("recoveryStatus"); recoveryStatus_->setWordWrap(true); recoveryStatus_->hide(); Copies->addRow(recoveryStatus_);
    Note(Copies, tr("기능을 꺼도 기존 사본은 보존 기간이 끝날 때까지 유지합니다. 삭제한 사본은 되돌릴 수 없습니다."));
    connect(Manage, &QPushButton::clicked, this, &DocumentSettingsDialog::RecoveryManagerRequested);
    connect(recoveryPurge_, &QPushButton::clicked, this, [this] {
        if (hc::ui::MessageDialog::question(this, tr("기간이 지난 사본 삭제"), tr("보존 기간이 지난 복구 사본을 지금 삭제합니다. 되돌릴 수 없습니다. 계속하시겠습니까?"),
                QMessageBox::Yes | QMessageBox::Cancel) != QMessageBox::Yes) return;
        recoveryPurge_->setEnabled(false);
        auto* Watcher = new QFutureWatcher<recovery::PurgeReport>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
            const auto Report = Watcher->result(); Watcher->deleteLater();
            recoveryStatus_->setText(Report.errors_.isEmpty() ? tr("기간이 지난 사본 %1개를 삭제했습니다.").arg(Report.removed_)
                : tr("사본 %1개를 삭제했고 %2개는 삭제하지 못했습니다.").arg(Report.removed_).arg(Report.errors_.size()));
            recoveryStatus_->show(); refreshRecoveryUsage();
        });
        Watcher->setFuture(QtConcurrent::run([Root = recoveryRoot_, Settings = recoveryPolicy()] {
            return recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Expired);
        }));
    });
    for (const auto* Key : {"documentViews/recovery/retentionDays", "documentViews/recovery/maxMiB"})
        connect(qobject_cast<QComboBox*>(controls_[Key]), &QComboBox::currentIndexChanged, this, [this] { refreshRecoveryUsage(); });
    RecoveryColumn->addStretch();
    auto* TextTabs = TabbedPage(tr("텍스트 편집기"), tr("글꼴과 편집 화면, 들여쓰기·줄바꿈, 새 문서 저장과 외부 파일 변경 처리를 설정합니다."), "textViewerTabs");
    auto* Text = Tab(TextTabs, tr("공통"));
    auto* FileSearch = Card(Text, tr("파일에서 찾기·바꾸기"));
    Combo(FileSearch, "documentViews/textView/findInFiles/openLocation", tr("열기 위치(&L)"), {tr("하단 패널"), tr("콘텐츠 탭 (기본)")}, {"bottom", "tab"});
    auto* Fonts = Card(Text, tr("글꼴"));
    FontField(Fonts, "fontFamily", tr("글꼴"));
    Spin(Fonts, "fontSize", tr("글꼴 크기 (pt)"), 6, 72);
    auto* Spacing = new QDoubleSpinBox(this); Spacing->setRange(1.0, 3.0); Spacing->setSingleStep(.1); Spacing->setDecimals(2); Spacing->setProperty("defaultValue", hc::defaults::edit::ViewValue("textView/lineSpacing"));
    Spacing->setObjectName("documentViews/textView/lineSpacing"); controls_[Spacing->objectName()] = Spacing; Fonts->addRow(tr("줄 간격"), Spacing);
    Combo(Fonts, "documentViews/textView/fontRendering", tr("글꼴 렌더링"), {tr("기본"), tr("안티앨리어싱 없음"), tr("회색조"), tr("ClearType")}, {0, 1, 2, 3});
    auto* View = Card(Text, tr("편집 화면"));
    const QList<QPair<QString, QString>> ViewChecks{{"showLineNumbers", tr("줄 번호")},
        {"braceHighlight", tr("괄호 강조")}, {"showCodeFolding", tr("코드 접기")}, {"showWhitespace", tr("공백·줄끝 표시")}, {"showIndentationGuides", tr("들여쓰기 안내선")}};
    for (const auto& Item : ViewChecks) Check(View, "documentViews/textView/" + Item.first, Item.second);
    Combo(View, "documentViews/textView/indentGuideStyle", tr("들여쓰기 안내선 모드"), {tr("실제 들여쓰기"), tr("다음 줄 참조"), tr("앞뒤 줄 참조")}, {1, 2, 3});
    Combo(View, "documentViews/textView/changeHistoryMode", tr("변경 이력 표시"), {tr("끄기"), tr("여백 표시"), tr("본문 표시"), tr("모두")}, {0, 1, 2, 3});
    auto* Minimap = Card(Text, tr("미니맵"));
    Check(Minimap, "documentViews/textView/minimap/enabled", tr("미니맵 표시"));
    Combo(Minimap, "documentViews/textView/minimap/kind", tr("형태"), {tr("자동 (권장)"), tr("문서 축소판"), tr("윤곽"), tr("개요 막대만")}, {"auto", "document", "outline", "overview"});
    Combo(Minimap, "documentViews/textView/minimap/side", tr("위치"), {tr("오른쪽"), tr("왼쪽")}, {"right", "left"});
    Spin(Minimap, "minimap/width", tr("너비 (px)"), 48, 220);
    Combo(Minimap, "documentViews/textView/minimap/scale", tr("배율"), {tr("1× (줄당 2px)"), tr("2× (줄당 4px)")}, {1, 2});
    Combo(Minimap, "documentViews/textView/minimap/render", tr("글자 표현"), {tr("문자"), tr("블록")}, {"chars", "blocks"});
    Combo(Minimap, "documentViews/textView/minimap/slider", tr("현재 화면 표시"), {tr("항상"), tr("마우스를 올렸을 때"), tr("괄호선")}, {"always", "hover", "bracket"});
    const QList<QPair<QString, QString>> MinimapChecks{{"layers/search", tr("검색 결과 표식")}, {"layers/selection", tr("선택 영역 표식")},
        {"layers/changes", tr("변경 이력 표식")}, {"layers/caret", tr("현재 줄 표식")}, {"layers/problems", tr("문제 표식 (오류 · 경고)")},
        {"labels", tr("머리글 이름표")}, {"peek", tr("호버 미리보기")}};
    for (const auto& Item : MinimapChecks) Check(Minimap, "documentViews/textView/minimap/" + Item.first, Item.second);
    Spin(Minimap, "minimap/largeLines", tr("윤곽으로 바꾸는 줄 수"), 1000, 10000000);
    Spin(Minimap, "minimap/narrowWidth", tr("개요 막대만 남기는 편집 폭 (px)"), 0, 2000);
    Note(Minimap, tr("변경 이력 표식은 '변경 이력 표시'가 꺼져 있으면 나타나지 않습니다. 보기 메뉴와 단축키로도 표시를 전환할 수 있습니다."));
    auto* Indent = Card(Text, tr("들여쓰기 · 줄바꿈"));
    Spin(Indent, "tabWidth", tr("탭 너비"), 1, 16);
    Check(Indent, "documentViews/textView/autoIndent", tr("자동 들여쓰기"));
    Check(Indent, "documentViews/textView/useTabs", tr("들여쓰기에 탭 사용"));
    Combo(Indent, "documentViews/textView/wordWrapMode", tr("자동 줄바꿈"), {tr("없음"), tr("단어 단위"), tr("문자 단위"), tr("공백 단위")}, {0, 1, 2, 3});
    Combo(Indent, "documentViews/textView/wrapVisualFlags", tr("줄바꿈 이어짐 표시"),
        {tr("없음"), tr("줄 끝"), tr("줄 시작"), tr("줄 끝·시작"), tr("여백"), tr("줄 끝·여백"), tr("줄 시작·여백"), tr("모두")}, {0, 1, 2, 3, 4, 5, 6, 7});
    Combo(Indent, "documentViews/textView/wrapIndentMode", tr("이어지는 행 들여쓰기"),
        {tr("고정"), tr("원래 들여쓰기"), tr("한 단계 추가"), tr("두 단계 추가")}, {0, 1, 2, 3});
    auto* Ruler = Card(Text, tr("눈금자"));
    Check(Ruler, "documentViews/textView/showRuler", tr("눈금자"));
    FontField(Ruler, "rulerFontFamily", tr("눈금자 글꼴"));
    Spin(Ruler, "rulerFontSize", tr("눈금자 글꼴 크기 (pt)"), 6, 36);
    auto* Save = Card(Text, tr("새 문서 · 복구"));
    Combo(Save, "documentViews/textView/defaultLineEnding", tr("새 줄 기본 줄끝"), {"CRLF", "LF", "CR"}, {"CRLF", "LF", "CR"});
    Combo(Save, "documentViews/textView/saveEncoding", tr("새 문서 기본 인코딩"), {"UTF-8", "UTF-16LE", "UTF-16BE", "CP949"}, {"UTF-8", "UTF-16LE", "UTF-16BE", "CP949"});
    Combo(Save, "documentViews/textView/saveBomMode", tr("새 문서 BOM"), {tr("인코딩 권장값"), tr("포함"), tr("제외")}, {0, 1, 2});


    Note(Save, tr("기존 파일의 인코딩·BOM·줄끝은 유지합니다. 수정 중인 문서는 다시 읽기 전에 확인합니다. 복구를 꺼도 F3 문서 교체 시 미저장 내용은 보호합니다."));
    auto* External = Card(Text, tr("외부 파일 변경"));
    Combo(External, "documentViews/textView/externalChangeAction", tr("외부 파일 변경"), {tr("감시 끄기"), tr("수정하지 않은 문서 자동 다시 읽기"), tr("항상 확인")}, {0, 1, 2});
    Combo(External, "documentViews/textView/externalChangeDetection", tr("변경 감지 방식"), {tr("OS 알림"), tr("주기적 확인")}, {0, 1});
    Spin(External, "externalChangePollSeconds", tr("확인 간격 (초, OS 알림 실패 시에도 사용)"), 1, 3600);
    auto* Mask = Card(Text, tr("글자 마스크"));
    Check(Mask, "documentViews/textView/mask/enabled", tr("글자 마스크 보정"));
    auto MaskSpin = [&](const QString& Key, const QString& Label, double Maximum) {
        auto* Field = new QDoubleSpinBox(this); Field->setRange(.5, Maximum); Field->setSingleStep(.05); Field->setDecimals(2);
        Field->setProperty("defaultValue", hc::defaults::edit::ViewValue("textView/mask/" + Key)); Field->setObjectName("documentViews/textView/mask/" + Key);
        controls_[Field->objectName()] = Field; Mask->addRow(Label, Field);
        auto* Enabled = qobject_cast<QCheckBox*>(controls_["documentViews/textView/mask/enabled"]);
        Field->setEnabled(false); connect(Enabled, &QCheckBox::toggled, Field, &QWidget::setEnabled);
    };
    MaskSpin("gamma", tr("글자 마스크 감마"), 3.0); MaskSpin("strength", tr("글자 마스크 강도"), 2.0);
    Text->addStretch();
    populateTextColorPage(Tab(TextTabs, tr("색상")));
    populateCaretPage(Tab(TextTabs, tr("캐럿 설정")));
    auto* CurrentLine = Tab(TextTabs, tr("현재 줄 강조"));
    currentLinePage_ = new CurrentLineSettingsPage(CurrentLine->parentWidget());
    CurrentLine->addWidget(currentLinePage_);
    auto* SearchTab = Tab(TextTabs, tr("검색 강조"));
    searchPage_ = new SearchHighlightPage(SearchTab->parentWidget(),
        qobject_cast<QCheckBox*>(controls_["documentViews/textView/minimap/layers/search"]));
    SearchTab->addWidget(searchPage_);
    SearchTab->addStretch();
    auto* WordTab = Tab(TextTabs, tr("단어 강조"));
    wordMarkPage_ = new WordMarkSettingsPage(WordTab->parentWidget());
    WordTab->addWidget(wordMarkPage_, 1);
    connect(TextTabs, &QTabWidget::currentChanged, this, [this](int Index) {
        if (Index != 3) return;
        const QString Prefix = "documentViews/textView/caret";
        currentLinePage_->SetPreviewCaret(qobject_cast<QComboBox*>(controls_[Prefix+"Insert"])->currentData().toInt(),
            qobject_cast<QSpinBox*>(controls_[Prefix+"InsertLine"])->value(),
            qobject_cast<QSpinBox*>(controls_[Prefix+"InsertBar"])->value(),
            qobject_cast<QCheckBox*>(controls_[Prefix+"Hidden"])->isChecked());
    });
    Q_UNUSED(Actions);
    auto* ShortcutPage = Page(tr("단축키"), tr("명령이 동작하는 범위별로 단축키를 바꿉니다. 함께 동작할 수 있는 범위끼리만 충돌을 검사합니다."));
    auto* Diagnostics = new QLabel(this); Diagnostics->setObjectName("shortcutDiagnostics"); Diagnostics->setWordWrap(true); ShortcutPage->addWidget(Diagnostics);
    auto* FilterRow = new QHBoxLayout; FilterRow->setSpacing(8); ShortcutPage->addLayout(FilterRow);
    auto* Search = new QLineEdit(this); Search->setObjectName("shortcutSearch"); Search->setClearButtonEnabled(true); Search->setPlaceholderText(tr("모든 범위에서 명령 또는 단축키 검색…")); FilterRow->addWidget(Search, 1);
    auto* ChangedOnly = new QCheckBox(tr("변경한 항목만"), this); ChangedOnly->setObjectName("shortcutChangedOnly"); FilterRow->addWidget(ChangedOnly);
    // Scope list at the left, the selected scope's commands at the right.
    auto* ShortcutBody = new QHBoxLayout; ShortcutBody->setSpacing(12); ShortcutPage->addLayout(ShortcutBody);
    auto* Scopes = new QListWidget(this); Scopes->setObjectName("shortcutScopes"); Scopes->setAccessibleName(tr("단축키 범위")); Scopes->setFixedWidth(184); Scopes->setProperty(fm::style::props::kSoftSelection, true); Scopes->setFrameShape(QFrame::NoFrame);
    for (const auto& Item : DocumentShortcutRegistry::Scopes()) { auto* Entry = new QListWidgetItem(Scopes); Entry->setData(Qt::UserRole, Item.id_); Entry->setData(Qt::UserRole + 1, QString(Item.depth_ * 2, ' ') + Item.label_); Entry->setSizeHint(QSize(0, 28)); }
    ShortcutBody->addWidget(Scopes, 0, Qt::AlignTop);
    auto* Commands = new QGroupBox(this); Commands->setObjectName("shortcutCommands"); auto* Column = new QVBoxLayout(Commands); Column->setSpacing(4); ShortcutBody->addWidget(Commands, 1);
    auto* Header = new QHBoxLayout; auto* Title = new QLabel(Commands); Title->setObjectName("shortcutScopeTitle"); auto TitleFont = Title->font(); TitleFont.setWeight(QFont::DemiBold); TitleFont.setPointSizeF(TitleFont.pointSizeF() * 1.1); Title->setFont(TitleFont); Header->addWidget(Title, 1);
    auto* ScopeReset = new QPushButton(tr("이 범위 기본값으로"), Commands); ScopeReset->setObjectName("shortcutScopeReset"); fm::style::setSmall(ScopeReset); Header->addWidget(ScopeReset); Column->addLayout(Header);
    auto* Description = new QLabel(Commands); Description->setObjectName("shortcutScopeDescription"); Description->setWordWrap(true); Description->setForegroundRole(QPalette::PlaceholderText); Column->addWidget(Description);
    auto* Related = new QLabel(Commands); Related->setObjectName("shortcutScopeRelated"); Related->setWordWrap(true); Related->setForegroundRole(QPalette::PlaceholderText); Column->addWidget(Related);
    auto* Overlap = new QLabel(tr("검색한 키는 함께 동작하지 않는 범위에서만 겹치므로 충돌이 아닙니다."), Commands); Overlap->setObjectName("shortcutOverlapNote"); Overlap->setWordWrap(true); Overlap->hide(); Column->addWidget(Overlap);
    QList<QPair<DocumentShortcut, QWidget*>> Rows;
    // One block per command: name with its default key, the key field and its two resets, then any problem.
    for (const auto& Command : DocumentShortcutRegistry::Commands()) {
        auto* Block = new QWidget(Commands); Block->setObjectName("shortcutRow/" + Command.id_); auto* BlockLayout = new QVBoxLayout(Block); BlockLayout->setContentsMargins(0, 2, 0, 2); BlockLayout->setSpacing(2);
        auto* RowLayout = new QHBoxLayout; RowLayout->setSpacing(8); BlockLayout->addLayout(RowLayout);
        auto* Names = new QVBoxLayout; Names->setSpacing(0); RowLayout->addLayout(Names, 1);
        auto* Name = new QLabel(Command.label_, Block); Name->setWordWrap(true); Names->addWidget(Name);
        auto* Meta = new QLabel(tr("기본값 %1").arg(Command.key_.isEmpty() ? tr("없음") : QKeySequence(Command.key_).toString(QKeySequence::NativeText)), Block); Meta->setObjectName("shortcutMeta"); Meta->setProperty("scopeLabel", DocumentShortcutRegistry::ScopeLabel(Command.scope_));
        // Search results name the scope as well; a long line wraps instead of widening the list.
        Meta->setWordWrap(true); Meta->setForegroundRole(QPalette::PlaceholderText); Names->addWidget(Meta);
        // 키 칸은 고정 폭: 값이 있을 때만 지우기 단추가 생겨 크기 힌트가 달라지므로, 최소 폭만 주면 줄마다 칸 너비가 달라진다.
        auto* Field = new QKeySequenceEdit(Block); Field->setClearButtonEnabled(true); Field->setMaximumSequenceLength(2); Field->setFixedWidth(200);
        const auto Key = "documentViews/shortcuts/bindings/" + Command.id_;
        Field->setObjectName(Key); Field->setProperty("defaultValue", Command.key_); Field->setProperty("shortcutScope", Command.scope_); Field->setAccessibleName(Command.label_); Name->setBuddy(Field);
        controls_[Key] = Field; RowLayout->addWidget(Field);
        auto* Reset = new QPushButton(tr("기본값"), Block); fm::style::setSmall(Reset); RowLayout->addWidget(Reset);
        auto* Previous = new QPushButton(tr("이전 값"), Block); fm::style::setSmall(Previous); RowLayout->addWidget(Previous);
        auto* Issue = new QHBoxLayout; auto* Problem = new QLabel(Block); Problem->setObjectName("shortcutIssue/" + Command.id_); Problem->setWordWrap(true); Problem->setTextFormat(Qt::PlainText); Problem->hide(); Issue->addWidget(Problem, 1);
        auto* Jump = new QPushButton(Block); Jump->setObjectName("shortcutIssueJump/" + Command.id_); Jump->setFlat(true); fm::style::setSmall(Jump); Jump->hide(); Issue->addWidget(Jump); BlockLayout->addLayout(Issue);
        connect(Reset, &QPushButton::clicked, this, [Field, Default = Command.key_] { Field->setKeySequence(QKeySequence(Default)); });
        connect(Previous, &QPushButton::clicked, this, [this, Field, Key] { Field->setKeySequence(QKeySequence(settings::UnifiedConfig::Value(initial_, Key.split('/')).toString())); });
        Column->addWidget(Block); Rows.append({Command, Block});
    }
    auto* Footnote = new QLabel(tr("빈 값은 단축키 해제입니다. 최대 두 번의 키 조합을 사용할 수 있습니다. 입력 범위의 이동·선택 기본키와 입력기 키, Esc · Tab · F6, 트리 · 목록의 Enter는 유지됩니다."), Commands); Footnote->setWordWrap(true); Footnote->setForegroundRole(QPalette::PlaceholderText); Column->addWidget(Footnote);
    const auto InScope = [](const QString& Scope, const QString& Selected) {
        return Scope == Selected || (Selected == "image" && Scope.startsWith("image."));
    };
    auto Filter = [InScope, Search, Scopes, ChangedOnly, Rows, Title, Description, Related, Overlap, ScopeReset] {
        const auto Text = Search->text().trimmed(); const auto Selected = Scopes->currentItem() ? Scopes->currentItem()->data(Qt::UserRole).toString() : QStringLiteral("common");
        QMap<QString, int> Matches; QMap<QString, QStringList> Keys; int Visible = 0;
        for (const auto& Row : Rows) {
            auto* Field = Row.second->findChild<QKeySequenceEdit*>();
            const auto Current = Field->keySequence().toString(QKeySequence::NativeText);
            auto* Meta = Row.second->findChild<QLabel*>("shortcutMeta");
            const auto ScopeLabel = Meta->property("scopeLabel").toString();
            const bool ImageChild = Row.first.scope_.startsWith("image.");
            const auto ScopeText = ImageChild ? QObject::tr("이미지 뷰어") + " " + ScopeLabel : ScopeLabel;
            const bool Match = !Text.isEmpty() && (ScopeText + " " + Row.first.label_ + " " + Row.first.id_ + " " + Current + " " + QKeySequence(Row.first.key_).toString(QKeySequence::NativeText)).contains(Text, Qt::CaseInsensitive);
            const bool Changed = !ChangedOnly->isChecked() || Field->keySequence() != QKeySequence(Row.first.key_);
            if (Match && Changed) {
                ++Matches[Row.first.scope_];
                if (ImageChild) ++Matches["image"];
                if (!Current.isEmpty()) Keys[Current].append(Row.first.scope_);
            }
            const bool Show = (Text.isEmpty() ? InScope(Row.first.scope_, Selected) : Match) && Changed; Row.second->setVisible(Show); Visible += Show;
            const auto Base = Meta->text().section(" · ", -1);
            Meta->setText(Text.isEmpty() && Row.first.scope_ == Selected ? Base : ScopeLabel + " · " + Base);
        }
        bool Allowed = false; for (auto I = Keys.begin(); I != Keys.end(); ++I) for (const auto& A : I.value()) for (const auto& B : I.value()) Allowed |= A != B && !DocumentShortcutRegistry::CoActive(A, B);
        for (int Index = 0; Index < Scopes->count(); ++Index) {
            auto* Entry = Scopes->item(Index); const auto Id = Entry->data(Qt::UserRole).toString(); int Count = 0; for (const auto& Row : Rows) Count += InScope(Row.first.scope_, Id);
            const int Problems = Entry->data(Qt::UserRole + 2).toInt();
            Entry->setText(Entry->data(Qt::UserRole + 1).toString() + QStringLiteral("  ") + (Text.isEmpty() ? QString::number(Count) : QString::number(Matches.value(Id))) + (Problems ? QObject::tr("  ⚠ %1").arg(Problems) : QString{}));
            Entry->setForeground(!Text.isEmpty() && !Matches.value(Id) ? Scopes->palette().color(QPalette::PlaceholderText) : Scopes->palette().color(QPalette::Text));
        }
        if (Text.isEmpty()) {
            ScopeReset->setText(Selected == "image" ? QObject::tr("이미지 공통 키만 기본값으로") : QObject::tr("이 범위 기본값으로"));
            for (const auto& Item : DocumentShortcutRegistry::Scopes()) if (Item.id_ == Selected) { Title->setText(Item.label_); Description->setText(Item.description_); }
            QStringList Names; for (const auto& Scope : DocumentShortcutRegistry::ConflictScopes(Selected)) Names.append(DocumentShortcutRegistry::ScopeLabel(Scope));
            Related->setText(QObject::tr("충돌 검사 대상: %1").arg(Names.join(" · ")));
        } else { Title->setText(QObject::tr("'%1' 검색 결과 %2건").arg(Text).arg(Visible)); Description->setText(QObject::tr("모든 범위")); Related->clear(); }
        Related->setVisible(Text.isEmpty()); ScopeReset->setVisible(Text.isEmpty()); Overlap->setVisible(!Text.isEmpty() && Allowed);
    };
    connect(Search, &QLineEdit::textChanged, this, Filter); connect(Scopes, &QListWidget::currentRowChanged, this, Filter); connect(ChangedOnly, &QCheckBox::toggled, this, Filter);
    for (const auto& Row : Rows) connect(Row.second->findChild<QKeySequenceEdit*>(), &QKeySequenceEdit::keySequenceChanged, this, Filter);
    connect(this, &DocumentSettingsDialog::ShortcutsValidated, this, Filter);
    connect(ScopeReset, &QPushButton::clicked, this, [Scopes, Rows] { const auto Selected = Scopes->currentItem() ? Scopes->currentItem()->data(Qt::UserRole).toString() : QString{};
        for (const auto& Row : Rows) if (Row.first.scope_ == Selected) Row.second->findChild<QKeySequenceEdit*>()->setKeySequence(QKeySequence(Row.first.key_)); });
    for (const auto& Row : Rows) connect(Row.second->findChild<QPushButton*>("shortcutIssueJump/" + Row.first.id_), &QPushButton::clicked, this, [Search, Scopes, Rows, Row] {
        const auto Other = Row.second->findChild<QPushButton*>("shortcutIssueJump/" + Row.first.id_)->property("otherId").toString();
        for (const auto& Target : Rows) if (Target.first.id_ == Other) { Search->clear(); for (int I = 0; I < Scopes->count(); ++I) if (Scopes->item(I)->data(Qt::UserRole) == Target.first.scope_) Scopes->setCurrentRow(I); Target.second->findChild<QKeySequenceEdit*>()->setFocus(); }
    });
    int InitialRow = 0;
    for (int Row = 0; Row < Scopes->count(); ++Row)
        if (Scopes->item(Row)->data(Qt::UserRole).toString() == InitialShortcutScope) InitialRow = Row;
    Scopes->setCurrentRow(InitialRow);
    ShortcutPage->addStretch();
    // EPUB edit drafts follow 세션 · 복구 (편집 중 복구 사본 만들기) like every other document.
    auto* EpubPage = Page(tr("EPUB"), tr("EPUBCheck 검사와 모든 책에 쓰는 읽기 기본값을 설정합니다."));
    auto* EpubForm = Card(EpubPage, tr("EPUBCheck 검사"));
    auto EpubTool=[&](const QString& Key,const QString& Label,const QString& Filter){
        auto* Row=new QWidget(this);auto* Fields=new QHBoxLayout(Row);Fields->setContentsMargins(0,0,0,0);
        auto* Field=new QLineEdit(Row);Field->setMaxLength(4096);Field->setObjectName("documentViews/epubEditor/"+Key);Field->setAccessibleName(Label);controls_[Field->objectName()]=Field;
        if(Key=="javaPath")Field->setPlaceholderText(tr("java.exe 경로 · 빈 값은 PATH에서 찾기"));
        auto* Browse=new QPushButton(tr("찾기…"),Row);Fields->addWidget(Field,1);Fields->addWidget(Browse);EpubForm->addRow(Label,Row);
        connect(Browse,&QPushButton::clicked,this,[this,Field,Label,Filter]{const auto File=QFileDialog::getOpenFileName(this,Label,Field->text(),Filter);if(!File.isEmpty())Field->setText(File);});
    };
    EpubTool("javaPath",tr("EPUBCheck Java 실행 파일"),tr("Java 실행 파일 (java.exe);;모든 파일 (*)"));
    EpubTool("epubcheckJar",tr("EPUBCheck JAR"),tr("EPUBCheck (epubcheck.jar);;JAR 파일 (*.jar)"));
    Check(EpubForm,"documentViews/epubEditor/requireEpubCheck",tr("EPUB 다른 이름 저장 전에 EPUBCheck 오류 없음 필수"));
    Note(EpubForm, tr("기본 검사는 패키지·XML·CSS 괄호·참조·이미지를 확인합니다. EPUBCheck는 선택한 외부 Java/JAR로 사본을 검사합니다. 경고는 저장을 허용하며, 필수 검사를 켜면 검사 실패·취소·오류가 있을 때 저장을 중단합니다."));
    auto* EpubCheckHelp=new QLabel(tr("<a href=\"https://www.w3.org/publishing/epubcheck/docs/installation/\">EPUBCheck 공식 설치 안내</a>"),this);EpubCheckHelp->setOpenExternalLinks(true);EpubForm->addRow(EpubCheckHelp);
    auto* Reading = Card(EpubPage, tr("읽기 기본값 · 모든 책"));
    epubSettings_=new hc::epub::poc::ReadingSettings(hc::defaults::edit::EpubReadingFile(QFileInfo(path_).absolutePath()),QString(64,'0'),"light",this);
    epubSettings_->setObjectName("epubGlobalSettings");epubSettings_->SetGlobalOnly();Reading->addRow(epubSettings_);
    // 탭 일곱 개를 HC 탭 크기 그대로 모두 보인다. 줄임표 · 넘김 단추 대신 창 폭이 탭 줄에 맞춰 넓어진다(fitDefaultWidth).
    if (auto* ReadingTabs = epubSettings_->findChild<QTabWidget*>()) { ReadingTabs->setUsesScrollButtons(false); ReadingTabs->setElideMode(Qt::ElideNone); }
    EpubPage->addStretch();
    auto* Markdown=Page(tr("마크다운"),tr("미리보기 글꼴과 문법, 개요 및 소스·본문 동기화를 설정합니다."));
    auto* MdFonts=Card(Markdown,tr("미리보기 글꼴 (.MD)"));
    const QString MdPrefix="documentViews/markdown/",FontPrefix=MdPrefix+"previewFonts/";
    Check(MdFonts,FontPrefix+"enabled",tr("글꼴 사용자 설정 사용"));
    Combo(MdFonts,FontPrefix+"mode",tr("글꼴 적용"),{tr("문서 글꼴 (없으면 웹뷰 기본)"),tr("웹뷰 기본"),tr("사용자 글꼴")},{"document","web","user"});
    auto MdSpin=[&](QFormLayout* Form,const QString& Key,const QString& Label,int Low,int High){auto* Field=new QSpinBox(this);Field->setRange(Low,High);Field->setObjectName(Key);Field->setProperty("defaultValue",hc::defaults::edit::SettingValue(Key));controls_[Key]=Field;Form->addRow(Label,Field);};
    for(const auto& Pair:{std::pair{"bodyFamily",tr("본문 글꼴")},std::pair{"codeFamily",tr("코드 글꼴")}}){auto* Field=new QFontComboBox(this);const QString Key=FontPrefix+Pair.first;Field->setObjectName(Key);Field->setProperty("defaultValue",hc::defaults::edit::SettingValue(Key));Field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);Field->setMinimumContentsLength(12);controls_[Key]=Field;MdFonts->addRow(Pair.second,Field);}
    MdSpin(MdFonts,FontPrefix+"bodySizePt",tr("본문 크기 (pt)"),8,72);MdSpin(MdFonts,FontPrefix+"codeSizePt",tr("코드 크기 (pt)"),8,72);
    auto* MdSpacing=new QDoubleSpinBox(this);MdSpacing->setRange(1.,3.);MdSpacing->setSingleStep(.1);MdSpacing->setDecimals(2);MdSpacing->setObjectName(FontPrefix+"lineHeight");MdSpacing->setProperty("defaultValue",hc::defaults::edit::ViewValue("markdown/previewFonts/lineHeight"));controls_[MdSpacing->objectName()]=MdSpacing;MdFonts->addRow(tr("본문 행간"),MdSpacing);
    Check(MdFonts,FontPrefix+"headings",tr("제목에도 선택한 글꼴 적용"));
    Note(MdFonts,tr("미리보기에만 적용합니다. 문서 글꼴을 선택하거나 사용자 설정을 끄면 원래 문서 스타일로 돌아갑니다. 수식·아이콘 글꼴은 유지합니다."));
    auto* MdSample=new QLabel(this);MdSample->setObjectName("markdownFontSample");MdSample->setWordWrap(true);MdSample->setMargin(16);MdSample->setFrameShape(QFrame::StyledPanel);MdFonts->addRow(tr("적용 견본"),MdSample);
    auto UpdateFonts=[this,FontPrefix,MdSample]{
        const bool Enabled=qobject_cast<QCheckBox*>(controls_[FontPrefix+"enabled"])->isChecked();
        auto* Mode=qobject_cast<QComboBox*>(controls_[FontPrefix+"mode"]);Mode->setEnabled(Enabled);const bool Custom=Enabled&&Mode->currentData()=="user",Override=Enabled&&Mode->currentData()!="document";
        for(const auto& Key:{"bodyFamily","codeFamily","bodySizePt","codeSizePt"})controls_[FontPrefix+Key]->setEnabled(Custom);
        for(const auto& Key:{"lineHeight","headings"})controls_[FontPrefix+Key]->setEnabled(Override);
        const auto Family=qobject_cast<QFontComboBox*>(controls_[FontPrefix+"bodyFamily"])->currentFont().family().toHtmlEscaped();
        const auto CodeFamily=qobject_cast<QFontComboBox*>(controls_[FontPrefix+"codeFamily"])->currentFont().family().toHtmlEscaped();
        const int Size=qobject_cast<QSpinBox*>(controls_[FontPrefix+"bodySizePt"])->value(),CodeSize=qobject_cast<QSpinBox*>(controls_[FontPrefix+"codeSizePt"])->value();
        const auto Body=Custom?QString("font-family:'%1';font-size:%2pt;").arg(Family).arg(Size):QString();
        const auto Code=Custom?QString("font-family:'%1';font-size:%2pt;").arg(CodeFamily).arg(CodeSize):QString("font-family:Consolas;");
        const auto Heading=Custom&&qobject_cast<QCheckBox*>(controls_[FontPrefix+"headings"])->isChecked()?QString("font-family:'%1';").arg(Family):QString();
        const auto Spacing=Override?qobject_cast<QDoubleSpinBox*>(controls_[FontPrefix+"lineHeight"])->value():hc::defaults::edit::ViewValue("markdown/previewFonts/lineHeight").toDouble();
        MdSample->setText(tr("<h3 style=\"%3\">문서에 맞는 읽기 환경</h3><p style=\"%1;line-height:%4%;\">미리보기 본문의 글꼴을 확인합니다.<br>행간 설정을 함께 확인합니다.</p><p style=\"%2\">const auto view = &quot;preview&quot;;</p><p style=\"font-family:Cambria\">E = mc<sup>2</sup></p>").arg(Body,Code,Heading).arg(qRound(Spacing*100)));
    };
    for(const auto& Key:{"enabled","headings"})connect(qobject_cast<QCheckBox*>(controls_[FontPrefix+Key]),&QCheckBox::toggled,this,UpdateFonts);
    for(const auto& Key:{"mode","bodyFamily","codeFamily"})connect(qobject_cast<QComboBox*>(controls_[FontPrefix+Key]),&QComboBox::currentIndexChanged,this,UpdateFonts);
    for(const auto& Key:{"bodySizePt","codeSizePt"})connect(qobject_cast<QSpinBox*>(controls_[FontPrefix+Key]),&QSpinBox::valueChanged,this,UpdateFonts);
    connect(MdSpacing,&QDoubleSpinBox::valueChanged,this,UpdateFonts);
    auto* MdView=Card(Markdown,tr("보기·개요"));
    Combo(MdView,MdPrefix+"viewerMode",tr("HyperViewer 기본 보기"),{tr("미리보기"),tr("소스")},{"preview","source"});
    Combo(MdView,MdPrefix+"editorMode",tr("HyperEditor 기본 보기"),{tr("나란히 보기"),tr("소스"),tr("미리보기")},{"split","source","preview"});
    Check(MdView,MdPrefix+"viewerOutline",tr("HyperViewer에서 개요 표시"));Check(MdView,MdPrefix+"editorOutline",tr("HyperEditor에서 개요 표시"));
    MdSpin(MdView,MdPrefix+"outlineDepth",tr("개요 최대 깊이"),1,6);
    Check(MdView,MdPrefix+"scrollSync",tr("스크롤 동기화"));
    Note(MdView,tr("소스 캐럿·본문 클릭 위치와 화면 스크롤을 함께 연결합니다."));
    auto* MdRender=Card(Markdown,tr("문법·렌더링"));
    for(const auto& Pair:{std::pair{"math",tr("수식 표시 (KaTeX)")},std::pair{"inlineDollar",tr("인라인 $…$ 수식")},std::pair{"mermaid",tr("Mermaid 다이어그램")},std::pair{"codeHighlight",tr("코드 블록 구문강조")},std::pair{"autoPreview",tr("입력 후 미리보기 자동 갱신")}})Check(MdRender,MdPrefix+Pair.first,Pair.second);
    MdSpin(MdRender,MdPrefix+"debounceMs",tr("입력 후 갱신 지연 (ms)"),100,3000);Check(MdRender,MdPrefix+"remoteImages",tr("외부 이미지 자동 다운로드"));
    Note(MdRender,tr("수식·다이어그램 렌더러와 글꼴은 내장되어 오프라인에서도 표시합니다. 원문 HTML은 텍스트로 표시하며 스크립트는 실행하지 않습니다."));
    Markdown->addStretch();QTimer::singleShot(0,this,UpdateFonts);
    // ── reStructuredText: 보기 · 미리보기 / 자동완성 · 언어 서버 / Python 환경 ──
    {
        const QString RstPrefix = "documentViews/rst/", RstFonts = RstPrefix + "previewFonts/";
        auto* RstTabs = TabbedPage(tr("reStructuredText"), tr("Sphinx 미리보기와 개요, 자동완성과 언어 서버, Python 환경을 설정합니다."), "rstSettingsTabs");
        auto RstSpin = [&](QFormLayout* Form, const QString& Key, const QString& Label, int Low, int High, int Step = 1) {
            auto* Field = new QSpinBox(this); Field->setRange(Low, High); Field->setSingleStep(Step); Field->setObjectName(Key);
            Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field; Form->addRow(Label, Field); return Field;
        };
        auto RstLine = [&](QFormLayout* Form, const QString& Key, const QString& Label, const QString& Placeholder = {}) {
            auto* Field = new QLineEdit(this); Field->setObjectName(Key); Field->setPlaceholderText(Placeholder);
            Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            if (!Label.isEmpty()) Form->addRow(Label, Field);
            return Field;
        };
        // 1) 보기 · 미리보기
        auto* ViewPage = Tab(RstTabs, tr("보기 · 미리보기"));
        auto* RstView = Card(ViewPage, tr("보기 · 개요"));
        Combo(RstView, RstPrefix + "viewerMode", tr("HyperViewer 기본 보기"), {tr("미리보기"), tr("소스")}, {"preview", "source"});
        Combo(RstView, RstPrefix + "editorMode", tr("HyperEditor 기본 보기"), {tr("나란히 보기"), tr("소스"), tr("미리보기")}, {"split", "source", "preview"});
        Check(RstView, RstPrefix + "editorOutline", tr("HyperEditor에서 개요 표시"));
        Combo(RstView, RstPrefix + "outlineTab", tr("개요 기본 탭"), {tr("자동"), tr("활성 문서"), tr("프로젝트")}, {"auto", "document", "project"});
        RstSpin(RstView, RstPrefix + "outlineDepth", tr("개요 깊이 (0은 제한 없음)"), 0, 9)->setSuffix(tr(" 단계"));
        Check(RstView, RstPrefix + "scrollSync", tr("스크롤 동기화"));
        Combo(RstView, RstPrefix + "problemsPanel", tr("진단 패널"), {tr("문제가 있으면 열기"), tr("직접 열기")}, {"auto", "manual"});
        auto* RstBuild = Card(ViewPage, tr("미리보기 빌드"));
        Check(RstBuild, RstPrefix + "autoPreview", tr("입력 후 미리보기 자동 갱신"));
        RstSpin(RstBuild, RstPrefix + "debounceMs", tr("갱신 지연"), 100, 5000, 50)->setSuffix(QStringLiteral(" ms"));
        Check(RstBuild, RstPrefix + "applyUnsavedEdits", tr("저장하지 않은 편집을 미리보기에 반영"));
        RstSpin(RstBuild, RstPrefix + "unsavedEditMaxReadMs", tr("재파싱 허용 시간 (0은 제한 없음)"), 0, 60000, 100)->setSuffix(QStringLiteral(" ms"));
        Check(RstBuild, RstPrefix + "stubDoxygenWhileTyping", tr("타이핑 중에는 doxygen 지시어 생략"));
        Check(RstBuild, RstPrefix + "skipUnchangedBuild", tr("바뀐 것이 없으면 빌드 생략"));
        Check(RstBuild, RstPrefix + "unlimitedWidth", tr("본문 너비 제한 해제"));
        Check(RstBuild, RstPrefix + "allowRemoteContent", tr("인터넷에서 스크립트 · 스타일 · 이미지 불러오기"));
        Note(RstBuild, tr("끄면 미리보기가 외부로 요청을 보내지 않습니다. CDN으로 그리는 수식과 다이어그램은 원문 그대로 남습니다."));
        auto* RstVirtual = Card(ViewPage, tr("가상 프로젝트"));
        {
            QStringList Labels{tr("다른 프로젝트와 동일")}; QVariantList Values{QString()};
            for (const auto& Theme : SphinxThemeNames()) { Labels << Theme; Values << Theme; }
            Combo(RstVirtual, RstPrefix + "virtualProjectTheme", tr("테마"), Labels, Values);
        }
        Note(RstVirtual, tr("conf.py가 없는 단독 문서는 임시 Sphinx 프로젝트로 미리보기합니다."));
        auto* RstFont = Card(ViewPage, tr("미리보기 글꼴 (.RST)"));
        Check(RstFont, RstFonts + "enabled", tr("글꼴 사용자 설정 사용"));
        Combo(RstFont, RstFonts + "mode", tr("글꼴 적용"), {tr("문서 글꼴 (없으면 웹뷰 기본)"), tr("웹뷰 기본"), tr("사용자 글꼴")}, {"document", "web", "user"});
        for (const auto& Pair : {std::pair{"bodyFamily", tr("본문 글꼴")}, std::pair{"codeFamily", tr("코드 글꼴")}}) {
            auto* Field = new QFontComboBox(this); const QString Key = RstFonts + Pair.first; Field->setObjectName(Key);
            Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key));
            Field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Field->setMinimumContentsLength(12);
            controls_[Key] = Field; RstFont->addRow(Pair.second, Field);
        }
        RstSpin(RstFont, RstFonts + "bodySizePt", tr("본문 크기 (pt)"), 8, 72); RstSpin(RstFont, RstFonts + "codeSizePt", tr("코드 크기 (pt)"), 8, 72);
        auto* RstSpacing = new QDoubleSpinBox(this); RstSpacing->setRange(1., 3.); RstSpacing->setSingleStep(.1); RstSpacing->setDecimals(2);
        RstSpacing->setObjectName(RstFonts + "lineHeight"); RstSpacing->setProperty("defaultValue", hc::defaults::edit::ViewValue("rst/previewFonts/lineHeight"));
        controls_[RstSpacing->objectName()] = RstSpacing; RstFont->addRow(tr("본문 행간"), RstSpacing);
        Check(RstFont, RstFonts + "headings", tr("제목에도 선택한 글꼴 적용"));
        Note(RstFont, tr("미리보기에만 적용합니다. 문서 글꼴을 선택하거나 사용자 설정을 끄면 Sphinx 테마의 글꼴로 돌아갑니다."));
        auto UpdateRstFonts = [this, RstFonts] {
            const bool Enabled = qobject_cast<QCheckBox*>(controls_[RstFonts + "enabled"])->isChecked();
            auto* Mode = qobject_cast<QComboBox*>(controls_[RstFonts + "mode"]); Mode->setEnabled(Enabled);
            const bool Custom = Enabled && Mode->currentData() == "user", Override = Enabled && Mode->currentData() != "document";
            for (const auto& Key : {"bodyFamily", "codeFamily", "bodySizePt", "codeSizePt"}) controls_[RstFonts + Key]->setEnabled(Custom);
            for (const auto& Key : {"lineHeight", "headings"}) controls_[RstFonts + Key]->setEnabled(Override);
        };
        connect(qobject_cast<QCheckBox*>(controls_[RstFonts + "enabled"]), &QCheckBox::toggled, this, UpdateRstFonts);
        connect(qobject_cast<QComboBox*>(controls_[RstFonts + "mode"]), &QComboBox::currentIndexChanged, this, UpdateRstFonts);
        ViewPage->addStretch(); QTimer::singleShot(0, this, UpdateRstFonts);

        // 2) 자동완성 · 언어 서버
        auto* ServerPage = Tab(RstTabs, tr("자동완성 · 언어 서버"));
        auto* RstComplete = Card(ServerPage, tr("자동완성"));
        Check(RstComplete, RstPrefix + "completion/autoTrigger", tr("입력 중 자동으로 제안"));
        Check(RstComplete, RstPrefix + "completion/imagePreview", tr("경로 제안에 이미지 미리보기 표시"));
        Check(RstComplete, RstPrefix + "completion/termHover", tr(":term: 위에서 용어 정의 표시"));
        Note(RstComplete, tr("자동 완성 단축키로는 언제나 열 수 있습니다. 내장 표(지시어 · 롤)를 먼저 보여 주고 언어 서버 결과가 오면 바꿉니다."));
        auto* RstServer = Card(ServerPage, tr("언어 서버 (Esbonio)"));
        Check(RstServer, RstPrefix + "languageServer", tr("언어 서버 사용"));
        RstSpin(RstServer, RstPrefix + "maxLspProcesses", tr("동시에 유지할 서버 수"), 1, 8);
        RstLine(RstServer, RstPrefix + "buildDirName", tr("내부 빌드 폴더"), QStringLiteral("_build/hypereditor"));
        Note(RstServer, tr("프로젝트마다 서버를 하나씩 띄웁니다. 개수를 넘으면 가장 오래 쓰지 않은 프로젝트의 서버를 끝냅니다. 끄면 진단은 Sphinx 빌드 결과만 나옵니다. 내부 빌드 폴더는 프로젝트 폴더 아래에 만들어지며 미리보기와 언어 서버의 산출물을 둡니다."));
        auto* RstSyntax = Card(ServerPage, tr("구문 강조"));
        Note(RstSyntax, tr("색은 텍스트 편집기 › 색상에서 언어를 reStructuredText로 고르면 바꿀 수 있습니다. 지시어와 롤은 확인됨 · 알 수 없음 · 아직 모름 세 상태를 따로 칠합니다."));
        ServerPage->addStretch();

        // 3) Python 환경
        auto* EnvPage = Tab(RstTabs, tr("Python 환경"));
        auto* Environment = hc::rst::RstWorkspace()->pythonEnvironment();
        auto* RstState = Card(EnvPage, tr("상태"));
        const auto Value = [this, RstState](const QString& Label, const char* Name) {
            auto* Field = new QLabel(this); Field->setObjectName(QString::fromLatin1(Name)); Field->setTextInteractionFlags(Qt::TextSelectableByMouse); Field->setWordWrap(true);
            RstState->addRow(Label, Field); return Field;
        };
        auto* StateText = Value(tr("상태"), "rstEnvState"); auto* UvText = Value(tr("uv"), "rstEnvUv");
        auto* PythonText = Value(tr("Python"), "rstEnvPython"); auto* SphinxText = Value(tr("Sphinx"), "rstEnvSphinx");
        auto* EsbonioText = Value(tr("Esbonio"), "rstEnvEsbonio"); auto* FolderText = Value(tr("환경 폴더"), "rstEnvFolder");
        auto* EnvButtons = new QHBoxLayout; EnvButtons->setSpacing(6);
        auto* Configure = new QPushButton(this); Configure->setObjectName("rstEnvConfigure"); fm::style::setSmall(Configure);
        auto* OpenFolder = new QPushButton(tr("환경 폴더 열기"), this); OpenFolder->setObjectName("rstEnvOpenFolder"); fm::style::setSmall(OpenFolder);
        auto* Remove = new QPushButton(tr("환경 삭제…"), this); Remove->setObjectName("rstEnvRemove"); fm::style::setSmall(Remove);
        EnvButtons->addWidget(Configure); EnvButtons->addWidget(OpenFolder); EnvButtons->addWidget(Remove); EnvButtons->addStretch();
        RstState->addRow(EnvButtons);
        auto* RstUv = Card(EnvPage, tr("uv"));
        Combo(RstUv, RstPrefix + "python/uvAcquire", tr("uv 받는 방법"), {tr("확인 후 내려받기"), tr("묻지 않고 내려받기"), tr("내려받지 않음")}, {"ask", "auto", "never"});
        Check(RstUv, RstPrefix + "python/useExternalUv", tr("직접 지정한 uv 사용"));
        auto* UvPath = RstLine(RstUv, RstPrefix + "python/externalUvPath", {}, tr("uv.exe 경로"));
        auto* UvBrowse = new QPushButton(tr("찾기…"), this); UvBrowse->setObjectName("rstUvBrowse"); fm::style::setSmall(UvBrowse);
        auto* UvRow = new QHBoxLayout; UvRow->setSpacing(6); UvRow->addWidget(UvPath, 1); UvRow->addWidget(UvBrowse);
        RstUv->addRow(tr("uv 경로"), UvRow);
        Note(RstUv, tr("astral.sh 공식 배포처에서 고정 버전을 받아 해시를 확인합니다. 내려받지 않음을 고르면 직접 지정한 uv만 씁니다."));
        auto* UseUv = qobject_cast<QCheckBox*>(controls_[RstPrefix + "python/useExternalUv"]);
        const auto SyncUv = [UseUv, UvPath, UvBrowse] { UvPath->setEnabled(UseUv->isChecked()); UvBrowse->setEnabled(UseUv->isChecked()); };
        connect(UseUv, &QCheckBox::toggled, this, SyncUv); QTimer::singleShot(0, this, SyncUv);
        connect(UvBrowse, &QPushButton::clicked, this, [this, UvPath] {
            const auto Path = QFileDialog::getOpenFileName(this, tr("uv 실행 파일"), UvPath->text(), tr("uv (uv.exe);;실행 파일 (*.exe)"));
            if (!Path.isEmpty()) UvPath->setText(QDir::toNativeSeparators(Path));
        });
        auto* RstPackages = Card(EnvPage, tr("패키지"));
        Check(RstPackages, RstPrefix + "python/installOptionalThemes", tr("테마 묶음 설치 (furo · sphinx-rtd-theme · pydata 등)"));
        Check(RstPackages, RstPrefix + "python/installOptionalExtensions", tr("확장 묶음 설치 (myst-parser · sphinx-design 등)"));
        auto* Extra = new QLabel(this); Extra->setObjectName("rstEnvExtraPackages"); Extra->setWordWrap(true); Extra->setTextInteractionFlags(Qt::TextSelectableByMouse);
        RstPackages->addRow(tr("추가 패키지"), Extra);
        Note(RstPackages, tr("묶음을 바꾸면 다음 구성(재구성)부터 반영됩니다. 추가 패키지는 미리보기의 ‘설치’ 안내로 넣은 것입니다."));
        auto* RstLog = Card(EnvPage, tr("구성 로그"));
        auto* Log = new QPlainTextEdit(this); Log->setObjectName("rstEnvLog"); Log->setReadOnly(true); Log->setMaximumBlockCount(2000);
        Log->setMinimumHeight(120); Log->setLineWrapMode(QPlainTextEdit::NoWrap); Log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        Log->setPlaceholderText(tr("구성을 시작하면 진행 내용이 여기에 나옵니다."));
        RstLog->addRow(Log);
        EnvPage->addStretch();
        // 설치된 배포판의 버전: site-packages 의 <이름>-<버전>.dist-info 폴더 이름에서 읽는다.
        const auto Installed = [Environment](const QString& Name) {
            const QDir Packages(Environment->venvDir() + QStringLiteral("/Lib/site-packages"));
            const auto Found = Packages.entryList({Name + QStringLiteral("-*.dist-info")}, QDir::Dirs);
            return Found.isEmpty() ? QString() : Found.first().mid(Name.size() + 1).chopped(10);
        };
        const auto PythonVersion = [Environment] {
            QFile Config(Environment->venvDir() + QStringLiteral("/pyvenv.cfg"));
            if (!Config.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
            for (const auto& Line : QString::fromUtf8(Config.readAll()).split('\n'))
                if (Line.startsWith(QLatin1String("version"))) return Line.section('=', 1).trimmed();
            return QString();
        };
        const auto RefreshEnvironment = [=] {
            const bool Ready = Environment->isReady(), Busy = Environment->isBusy();
            const QString None = tr("—");
            StateText->setText(Ready && Environment->configuredDate().isValid() ? tr("%1 · %2 구성").arg(Environment->stateText(), Environment->configuredDateText())
                               : Environment->lastError().isEmpty() ? Environment->stateText() : Environment->stateText() + QStringLiteral(" · ") + Environment->lastError());
            UvText->setText(Environment->uvDescription());
            const auto Python = Ready ? PythonVersion() : QString(), Sphinx = Ready ? Installed(QStringLiteral("sphinx")) : QString(),
                       Esbonio = Ready ? Installed(QStringLiteral("esbonio")) : QString();
            PythonText->setText(Python.isEmpty() ? None : Python); SphinxText->setText(Sphinx.isEmpty() ? None : Sphinx); EsbonioText->setText(Esbonio.isEmpty() ? None : Esbonio);
            FolderText->setText(QDir::toNativeSeparators(Environment->runtimeRoot()));
            Extra->setText(Environment->extraPackages().isEmpty() ? tr("없음") : Environment->extraPackages().join(QStringLiteral(", ")));
            Configure->setText(Busy ? tr("취소") : Ready ? tr("재구성") : tr("환경 구성"));
            Remove->setEnabled(!Busy && QFileInfo(Environment->runtimeRoot()).isDir());
        };
        connect(Environment, &hc::rst::PythonEnvManager::stateChanged, this, RefreshEnvironment);
        connect(Environment, &hc::rst::PythonEnvManager::bootstrapLog, Log, &QPlainTextEdit::appendPlainText);
        connect(Environment, &hc::rst::PythonEnvManager::progressChanged, this, [StateText, Environment](const int Percent, const QString& Phase) {
            if (Environment->isBusy()) StateText->setText(Percent >= 0 ? tr("%1 (%2%)").arg(Phase.isEmpty() ? Environment->stateText() : Phase).arg(Percent) : (Phase.isEmpty() ? Environment->stateText() : Phase));
        });
        connect(Configure, &QPushButton::clicked, this, [this, Environment] {
            if (Environment->isBusy()) { Environment->cancel(); return; }
            // 이 페이지에서 바꾼 uv · 묶음 설정은 저장해야 반영된다. 저장하지 않은 값으로 구성하지 않는다.
            if (Environment->isReady() && hc::ui::MessageDialog::question(this, tr("Python 환경 재구성"),
                    tr("Python · Sphinx · Esbonio 환경을 다시 구성합니다. 패키지를 다시 확인하고 필요한 것을 내려받습니다. 계속할까요?")) != QMessageBox::Yes) return;
            if (!Environment->isReady() && Environment->needsUvDownload()
                && hc::ui::MessageDialog::question(this, tr("Python 환경 구성"),
                    tr("uv를 공식 배포처(astral.sh)에서 내려받고 Python · Sphinx · Esbonio를 설치합니다. 수백 MB를 내려받습니다. 계속할까요?")) != QMessageBox::Yes) return;
            hc::rst::RstWorkspace()->stopLanguageServers();
            Environment->configureEnvironmentAsync(Environment->isReady());
        });
        connect(OpenFolder, &QPushButton::clicked, this, [Environment] {
            QDir().mkpath(Environment->runtimeRoot()); QDesktopServices::openUrl(QUrl::fromLocalFile(Environment->runtimeRoot()));
        });
        connect(Remove, &QPushButton::clicked, this, [this, Environment, RefreshEnvironment] {
            if (hc::ui::MessageDialog::question(this, tr("환경 삭제"),
                    tr("Python 환경 폴더를 삭제합니다. 내려받은 uv, Python, Sphinx · Esbonio 패키지가 모두 지워지고 미리보기와 언어 서버가 꺼집니다. 다시 쓰려면 환경을 새로 구성해야 합니다.\n\n%1\n\n삭제할까요?")
                        .arg(QDir::toNativeSeparators(Environment->runtimeRoot()))) != QMessageBox::Yes) return;
            hc::rst::RstWorkspace()->stopLanguageServers();
            QString Error;
            if (!Environment->removeEnvironment(&Error)) hc::ui::MessageDialog::warning(this, tr("환경 삭제"), Error);
            RefreshEnvironment();
        });
        QTimer::singleShot(0, this, RefreshEnvironment);
    }
    auto* ImagePage = Page(tr("이미지 뷰어"), tr("이미지와 코믹 읽기 설정을 관리합니다."));
    auto* ComicCard = Card(ImagePage, tr("코믹"));
    Combo(ComicCard, "documentViews/imageView/comic/rtl", tr("읽기 방향"),
          {tr("왼쪽←오른쪽"), tr("왼쪽→오른쪽")}, {true, false});
    Note(ComicCard, tr("뷰어에서 바꾼 읽기 방향은 프로그램을 종료할 때까지 모든 만화책에 적용됩니다."));
    Check(ComicCard, "documentViews/imageView/comic/coverAlone", tr("표지 단독"));
    Note(ComicCard, tr("코믹 보기에서 첫 쪽을 단독으로 표시합니다. 읽기 설정 메뉴에서 바꾼 값도 함께 저장됩니다."));
    auto *MarkCard=Card(ImagePage,tr("워터마크 보정"));
    const QString MarkKey="documentViews/imageView/watermark/";
    Combo(MarkCard,MarkKey+"policy",tr("새 책을 열 때"),{tr("수동"),tr("자동 찾기"),tr("자동 보정 · 허용 프로필만"),tr("자동 보정 · 반복 로고 포함")},{0,1,2,3});
    Combo(MarkCard,MarkKey+"defaultScope",tr("기본 범위"),{tr("현재 한 장"),tr("이번 화에서 확인된 장")},{0,1});
    auto *Strength=new QSpinBox(this);
    Strength->setRange(0,100);
    Strength->setSuffix("%");
    Strength->setObjectName(MarkKey+"defaultStrength");
    Strength->setProperty("defaultValue",hc::defaults::edit::SettingValue(Strength->objectName()));
    controls_[Strength->objectName()]=Strength;
    MarkCard->addRow(tr("기본 강도"),Strength);
    Check(MarkCard,MarkKey+"showTool",tr("읽기 도구 모음에 표시"));
    Note(MarkCard,tr("자동 찾기는 후보만 표시합니다. 반복 로고 포함은 같은 화의 여러 장에서 확인한 반투명 로고와 ungas·11toon 문구도 화면에서 보정합니다. 시크릿 읽기에서는 수동만 가능합니다."));
    Note(MarkCard,tr("현재 한 장은 선택한 이미지만 보정합니다. 이번 화에서 확인된 장은 나중에 여는 장도 같은 패턴이 확인되면 보정합니다."));
    ImagePage->addStretch();
    // 탐색기 · 워크스페이스(설계 8.2). 표시 설정은 탐색기 ‘더 보기’ 메뉴에서 바꾼 값과 같은 키다.
    auto* ExplorerPage = Page(tr("탐색기 · 워크스페이스"), tr("탐색기 도구 창의 표시와 폴더를 워크스페이스로 열 때의 동작을 정합니다."));
    auto* ExplorerCard = Card(ExplorerPage, tr("탐색기"));
    Check(ExplorerCard, "documentViews/explorer/autoReveal", tr("포커스 문서를 트리에서 자동으로 찾기"));
    Check(ExplorerCard, "documentViews/explorer/showAllFiles", tr("모든 파일 보기 (끄면 열 수 있는 문서만)"));
    Check(ExplorerCard, "documentViews/explorer/showHidden", tr("숨김 파일 보기"));
    Check(ExplorerCard, "documentViews/explorer/showAllDrives", tr("문서 모드에서 모든 드라이브 보기"));
    Check(ExplorerCard, "documentViews/explorer/confirmRecycle", tr("휴지통으로 보내기 전에 묻기"));
    {
        auto* Field = new QLineEdit(this); Field->setObjectName("documentViews/explorer/excludedFolders"); Field->setMaxLength(4096);
        Field->setPlaceholderText(tr(".git; node_modules"));
        Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Field->objectName())); controls_[Field->objectName()] = Field;
        ExplorerCard->addRow(tr("숨길 폴더"), Field);
    }
    Note(ExplorerCard, tr("숨길 폴더는 이름을 ; 로 구분합니다. 필터 결과와 트리에서 빠지고, 파일에서 찾기에는 영향을 주지 않습니다."));
    auto* WorkspaceCard = Card(ExplorerPage, tr("워크스페이스"));
    Combo(WorkspaceCard, "documentViews/workspace/stateLocation", tr("상태 저장 위치"),
        {tr("워크스페이스 폴더 (.multiroot)"), tr("설정 폴더")}, {"folder", "profile"});
    Check(WorkspaceCard, "documentViews/workspace/restoreLayout", tr("도구 창 배치와 창 위치도 되살리기"));
    Check(WorkspaceCard, "documentViews/workspace/reopenLast", tr("시작할 때 마지막 워크스페이스 다시 열기"));
    Check(WorkspaceCard, "documentViews/workspace/importMultiRoot", tr("MultiRootRestCPP 세션 가져오기"));
    Combo(WorkspaceCard, "documentViews/workspace/routeFiles", tr("다른 곳에서 연 파일"),
        {tr("그 파일을 품은 워크스페이스 창에 탭으로"), tr("언제나 새 창")}, {"workspace", "newWindow"});
    Note(WorkspaceCard, tr("설정 폴더에 두면 워크스페이스 폴더에 아무것도 만들지 않습니다. 폴더에 쓸 수 없을 때도 설정 폴더에 저장합니다."));
    auto* AncestorCard = Card(ExplorerPage, tr("상위 워크스페이스 찾기"));
    Combo(AncestorCard, "documentViews/workspace/ancestorDetection", tr("파일만 열었을 때"),
        {tr("하나면 자동으로 열고 여럿이면 묻기"), tr("언제나 묻기"), tr("찾지 않기")}, {"auto", "ask", "off"});
    {
        auto* Remembered = new QListWidget(this); Remembered->setObjectName("workspaceAncestorChoices");
        Remembered->setSelectionMode(QAbstractItemView::ExtendedSelection); Remembered->setMinimumHeight(96);
        Remembered->setAccessibleName(tr("기억한 선택"));
        auto* Forget = new QPushButton(tr("고른 항목 지우기"), this); Forget->setObjectName("workspaceAncestorForget");
        connect(Forget, &QPushButton::clicked, Remembered, [Remembered] { qDeleteAll(Remembered->selectedItems()); });
        AncestorCard->addRow(tr("기억한 선택"), Remembered); AncestorCard->addRow(QString(), Forget);
    }
    Note(AncestorCard, tr("선택 카드에서 ‘이 위치에서는 다시 묻지 않기’ 를 켜고 고른 것입니다. 지우면 다음에 다시 묻습니다."));
    ExplorerPage->addStretch();
    // SQLite(설계 261113 4.5, 시안 ‘설정 창 · SQLite’): 편집기 · 글꼴 · 실행 · 기록 · 암호화 (SEE). 나머지 탭과 항목은 그 기능과 함께 더한다.
    {
        const QString SqliteFont = "documentViews/sqlite/font/";
        const QString SqliteEditor = "documentViews/sqlite/editor/", SqliteRun = "documentViews/sqlite/run/";
        auto* SqliteTabs = TabbedPage(tr("SQLite"), tr("SQLite 데이터베이스 작업 창의 쿼리 편집기 · 글꼴 · 실행과 암호화(SEE)를 설정합니다. F3 · F4 작업 창과 Ctrl+Q 빠른 보기가 같은 값을 읽습니다."), "sqliteSettingsTabs");
        auto SqliteFamily = [&](QFormLayout* Form, const QString& Key, const QString& Label) {
            auto* Field = new QFontComboBox(this); Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key));
            Field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Field->setMinimumContentsLength(12);
            controls_[Key] = Field; Form->addRow(Label, Field); return Field;
        };
        auto SqliteSize = [&](QFormLayout* Form, const QString& Key, const QString& Label) {
            auto* Field = new QSpinBox(this); Field->setRange(6, 72); Field->setObjectName(Key); Field->setSuffix(tr(" pt"));
            Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field; Form->addRow(Label, Field); return Field;
        };
        auto* EditorPage = Tab(SqliteTabs, tr("편집기"));
        const QString SqliteCompletion = "documentViews/sqlite/completion/";
        auto* CompletionCard = Card(EditorPage, tr("자동 완성"));
        Check(CompletionCard, SqliteCompletion + "auto", tr("입력 중 자동으로 제안"));
        {
            const auto Key = SqliteCompletion + "delayMs";
            auto* Field = new QSpinBox(this); Field->setRange(0, 2000); Field->setSingleStep(50); Field->setSuffix(tr(" ms"));
            Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            CompletionCard->addRow(tr("제안 지연"), Field);
        }
        Combo(CompletionCard, SqliteCompletion + "keywordCase", tr("키워드 대소문자"), {tr("대문자 (SELECT · FROM)"), tr("소문자 (select · from)")}, {"upper", "lower"});
        Combo(CompletionCard, SqliteCompletion + "match", tr("이름 일치"), {tr("접두어, 그다음 머리 글자 (mi → MediaTypeId)"), tr("접두어만")}, {"initials", "prefix"});
        Check(CompletionCard, SqliteCompletion + "joinFirst", tr("JOIN … ON 뒤에 외래 키 조건을 첫 줄로"));
        Check(CompletionCard, SqliteCompletion + "callTips", tr("함수 매개변수 도움말 (콜팁)"));
        Note(CompletionCard, tr("자동 완성 단축키(기본 Ctrl+Space)로는 언제나 엽니다. 문자열 · 주석 안에서는 열지 않습니다. 후보는 스키마 버전이 바뀔 때 다시 읽습니다."));
        auto* HighlightCard = Card(EditorPage, tr("구문 강조"));
        Check(HighlightCard, SqliteEditor + "schemaColors", tr("스키마에 있는 테이블 · 열 · 함수 이름을 따로 칠하기"));
        Check(HighlightCard, SqliteEditor + "statementBar", tr("Ctrl+Enter 로 실행할 현재 문을 거터에 표시"));
        Note(HighlightCard, tr("글꼴은 ‘글꼴’ 탭에서 정합니다. 들여쓰기 · 줄 번호는 텍스트 편집기 설정을 따르고, 색은 텍스트 편집기 › 색상에서 언어를 SQL 로 고르면 바꿀 수 있습니다."));
        EditorPage->addStretch();
        auto* FontPage = Tab(SqliteTabs, tr("글꼴"));
        auto* EditorCard = Card(FontPage, tr("쿼리 편집기 글꼴"));
        Check(EditorCard, SqliteFont + "editorFollowText", tr("텍스트 편집기 글꼴 따르기"));
        auto* EditorFamily = SqliteFamily(EditorCard, SqliteFont + "editorFamily", tr("글꼴"));
        auto* EditorSize = SqliteSize(EditorCard, SqliteFont + "editorSizePt", tr("크기"));
        Note(EditorCard, tr("켜 두면 텍스트 편집기 › 글꼴과 크기를 씁니다. 끄면 위 두 값을 씁니다."));
        auto* GridCard = Card(FontPage, tr("결과 표 · 스키마 글꼴"));
        Combo(GridCard, SqliteFont + "grid", tr("결과 표 글꼴"), {tr("화면 글꼴 따르기 (기본값)"), tr("쿼리 편집기 글꼴"), tr("사용자 글꼴")}, {"ui", "editor", "custom"});
        auto* GridFamily = SqliteFamily(GridCard, SqliteFont + "gridFamily", tr("글꼴"));
        auto* GridSize = SqliteSize(GridCard, SqliteFont + "gridSizePt", tr("크기"));
        Check(GridCard, SqliteFont + "gridMonoValues", tr("숫자 · 16진 값은 쿼리 편집기 글꼴로"));
        Combo(GridCard, SqliteFont + "schema", tr("스키마 트리 글꼴"), {tr("화면 글꼴 따르기 (기본값)"), tr("사용자 글꼴")}, {"ui", "custom"});
        auto* SchemaFamily = SqliteFamily(GridCard, SqliteFont + "schemaFamily", tr("글꼴"));
        auto* SchemaSize = SqliteSize(GridCard, SqliteFont + "schemaSizePt", tr("크기"));
        Note(GridCard, tr("‘사용자 글꼴’ 을 고르면 글꼴 · 크기 칸이 나타납니다. 행 높이는 글꼴에 맞춥니다."));
        auto* SampleCard = Card(FontPage, tr("견본"));
        auto* SampleEditor = new QLabel(QStringLiteral("SELECT t.Name, t.Milliseconds FROM tracks AS t WHERE t.GenreId = 1;"), this);
        SampleEditor->setObjectName("sqliteFontSampleEditor"); SampleEditor->setTextInteractionFlags(Qt::NoTextInteraction);
        auto* SampleGrid = new QLabel(QStringLiteral("TrackId   Name                      Milliseconds\n      1   For Those About To Rock        343719"), this);
        SampleGrid->setObjectName("sqliteFontSampleGrid");
        // 견본은 편집기 글꼴 크기(pt)로 그려 한 줄이 페이지보다 넓어지기 쉽다 — 페이지를 가로로 밀지 않게 SQL 은 줄을 바꾸고,
        // 열을 맞춘 표 견본은 카드 폭을 넘는 끝만 가린다.
        SampleEditor->setWordWrap(true);
        SampleGrid->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        SampleCard->addRow(SampleEditor); SampleCard->addRow(SampleGrid);
        auto* FollowText = qobject_cast<QCheckBox*>(controls_[SqliteFont + "editorFollowText"]);
        auto* GridMode = qobject_cast<QComboBox*>(controls_[SqliteFont + "grid"]);
        auto* SchemaMode = qobject_cast<QComboBox*>(controls_[SqliteFont + "schema"]);
        auto* MonoValues = qobject_cast<QCheckBox*>(controls_[SqliteFont + "gridMonoValues"]);
        const auto RefreshFonts = [=, this] {
            const bool Follow = FollowText->isChecked();
            EditorFamily->setEnabled(!Follow); EditorSize->setEnabled(!Follow);
            GridCard->setRowVisible(GridFamily, GridMode->currentData() == "custom"); GridCard->setRowVisible(GridSize, GridMode->currentData() == "custom");
            GridCard->setRowVisible(SchemaFamily, SchemaMode->currentData() == "custom"); GridCard->setRowVisible(SchemaSize, SchemaMode->currentData() == "custom");
            QFont Editor = font();
            if (Follow) {
                if (auto* Text = qobject_cast<QFontComboBox*>(controls_.value("documentViews/textView/fontFamily"))) Editor.setFamily(Text->currentFont().family());
                if (auto* Size = qobject_cast<QSpinBox*>(controls_.value("documentViews/textView/fontSize"))) Editor.setPointSize(Size->value());
            } else { Editor.setFamily(EditorFamily->currentFont().family()); Editor.setPointSize(EditorSize->value()); }
            SampleEditor->setFont(Editor);
            QFont Grid = font();
            if (GridMode->currentData() == "editor") Grid = Editor;
            else if (GridMode->currentData() == "custom") { Grid.setFamily(GridFamily->currentFont().family()); Grid.setPointSize(GridSize->value()); }
            SampleGrid->setFont(MonoValues->isChecked() && GridMode->currentData() == "ui" ? Editor : Grid);
        };
        for (auto* Box : {EditorFamily, GridFamily, SchemaFamily}) connect(Box, &QFontComboBox::currentFontChanged, this, RefreshFonts);
        for (auto* Size : {EditorSize, GridSize, SchemaSize}) connect(Size, &QSpinBox::valueChanged, this, RefreshFonts);
        for (auto* Mode : {GridMode, SchemaMode}) connect(Mode, &QComboBox::currentIndexChanged, this, RefreshFonts);
        for (auto* Toggle : {FollowText, MonoValues}) connect(Toggle, &QCheckBox::toggled, this, RefreshFonts);
        QTimer::singleShot(0, this, RefreshFonts);
        FontPage->addStretch();
        auto* RunPage = Tab(SqliteTabs, tr("실행 · 기록"));
        auto* RunCard = Card(RunPage, tr("실행"));
        Combo(RunCard, SqliteRun + "currentScope", tr("Ctrl+Enter 실행 범위"), {tr("선택 영역, 없으면 현재 문"), tr("언제나 현재 문")}, {"selection", "statement"});
        Combo(RunCard, SqliteRun + "commitMode", tr("SQL 쓰기 커밋 모드"),
              {tr("자동 (기본값) — 실행하면 바로 파일에 씁니다. 되돌릴 수 없고 다른 프로그램도 바로 봅니다."),
               tr("수동 — Ctrl+S 로 커밋할 때 씁니다. 그 전엔 롤백할 수 있고, 다른 프로그램은 쓰기를 기다립니다.")}, {"auto", "manual"});
        Note(RunCard, tr("쿼리 탭 도구 모음의 ‘자동 | 수동’ 으로 탭마다 바꿀 수 있습니다. 새 탭은 이 값으로 시작합니다."));
        {
            const auto Key = SqliteRun + "rowLimit";
            auto* Field = new QSpinBox(this); Field->setRange(0, 1000000); Field->setSingleStep(100); Field->setGroupSeparatorShown(true);
            Field->setSpecialValueText(tr("모두 (제한 없음)")); Field->setSuffix(tr(" 행"));
            Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            RunCard->addRow(tr("결과 행 제한 (먼저 읽는 행)"), Field);
        }
        Check(RunCard, SqliteRun + "confirmUnboundedWrite", tr("WHERE 없는 UPDATE · DELETE 는 실행 전에 확인"));
        Note(RunCard, tr("행 제한은 새 쿼리 탭부터 씁니다. 열린 탭은 막대의 ‘행 제한’ 값을 지킵니다. 끝까지 스크롤하면 그만큼 더 읽습니다."));
        const QString SqliteHistory = "documentViews/sqlite/history/";
        auto* HistoryCard = Card(RunPage, tr("기록 · 쿼리 탭"));
        Check(HistoryCard, SqliteHistory + "enabled", tr("실행한 문 기록"));
        {
            const auto Key = SqliteHistory + "limit";
            auto* Field = new QSpinBox(this); Field->setRange(1, 10000); Field->setSingleStep(50); Field->setGroupSeparatorShown(true); Field->setSuffix(tr(" 개"));
            Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            HistoryCard->addRow(tr("파일마다 남길 개수"), Field);
        }
        Check(HistoryCard, SqliteHistory + "restoreTabs", tr("파일을 다시 열면 쿼리 탭 복원"));
        {
            auto* Clear = new QPushButton(tr("기록 지우기…"), this); Clear->setObjectName("sqliteHistoryClear");
            connect(Clear, &QPushButton::clicked, this, [this] {
                if (hc::ui::MessageDialog::question(this, tr("기록 지우기"), tr("모든 SQLite 데이터베이스의 실행 기록을 지울까요? 쿼리 탭 보관과 저장한 키는 그대로 둡니다."),
                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
                hc::sqlite::ProfileStore::ClearAllHistory(QFileInfo(path_).absolutePath());
            });
            HistoryCard->addRow(QString(), Clear);
        }
        Note(HistoryCard, tr("키를 넣는 PRAGMA(key · hexkey · textkey · rekey)와 키가 든 URI 는 기록하지 않고, 쿼리 탭을 보관할 때도 뺍니다."));
        RunPage->addStretch();
        // 결과 · 편집(설계 6.2 · 6.4).
        const QString SqliteGrid = "documentViews/sqlite/grid/", SqliteEdit = "documentViews/sqlite/edit/", SqliteOpen = "documentViews/sqlite/open/";
        auto* GridPage = Tab(SqliteTabs, tr("결과 · 편집"));
        auto* CellCard = Card(GridPage, tr("셀 표시"));
        {
            const auto Key = SqliteGrid + "nullText";
            auto* Field = new QLineEdit(this); Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); Field->setMaxLength(24);
            controls_[Key] = Field; CellCard->addRow(tr("NULL 표시"), Field);
        }
        Combo(CellCard, SqliteGrid + "blob", tr("BLOB 표시"), {tr("이미지면 미리보기, 아니면 크기 · 앞 바이트"), tr("크기 · 앞 바이트만")}, {"preview", "summary"});
        {
            const auto Key = SqliteGrid + "longText";
            auto* Field = new QSpinBox(this); Field->setRange(32, 100000); Field->setSingleStep(64); Field->setSuffix(tr(" 자"));
            Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            CellCard->addRow(tr("긴 텍스트를 줄이는 길이"), Field);
        }
        Check(CellCard, SqliteGrid + "mismatch", tr("선언 형식과 저장 형식(typeof)이 다르면 표시"));
        Check(CellCard, SqliteGrid + "alignNumbers", tr("숫자를 오른쪽에 맞추기"));
        Note(CellCard, tr("값 전체는 값 패널에서 봅니다. 이 길이보다 긴 글 · 여러 줄 글 · BLOB 은 셀에서 고치지 않고 값 패널로 엽니다. NULL 은 회색 기울임, 빈 문자열은 비워 둡니다."));
        auto* EditCard = Card(GridPage, tr("표 편집"));
        Check(EditCard, SqliteEdit + "showSql", tr("Ctrl+S 로 저장하기 전에 변경 SQL 보기"));
        Check(EditCard, SqliteEdit + "confirmDelete", tr("행을 삭제하기 전에 확인"));
        Check(EditCard, SqliteEdit + "backup", tr("테이블 수정(재작성) 전에 백업 사본 만들기"));
        Note(EditCard, tr("표 편집은 저장하기 전까지 파일에 쓰지 않습니다. 구조 변경은 이 설정과 관계없이 언제나 SQL 미리보기를 먼저 보입니다."));
        GridPage->addStretch();
        // 열기(설계 3 · 9절).
        auto* OpenPage = Tab(SqliteTabs, tr("열기"));
        auto* OpenCard = Card(OpenPage, tr("열기"));
        {
            QStringList Extensions;
            for (const auto Suffix : hc::document::SqliteDocumentExtensions) Extensions.append(QLatin1Char('.') + QString::fromLatin1(Suffix.data(), qsizetype(Suffix.size())));
            auto* Label = new QLabel(Extensions.join(QStringLiteral(" · ")), this); Label->setObjectName("sqliteOpenExtensions");
            OpenCard->addRow(tr("SQLite 로 여는 확장자"), Label);
        }
        Check(OpenCard, SqliteOpen + "sniffHeader", tr("확장자가 달라도 머리말이 SQLite 이면 SQLite 로 열기"));
        Combo(OpenCard, SqliteOpen + "countRows", tr("테이블 행 수 세기"), {tr("256 MiB 이하 파일만"), tr("언제나"), tr("세지 않음")}, {"small", "always", "never"});
        {
            const auto Key = SqliteOpen + "busyTimeoutMs";
            auto* Field = new QSpinBox(this); Field->setRange(0, 600000); Field->setSingleStep(500); Field->setGroupSeparatorShown(true); Field->setSuffix(tr(" ms"));
            Field->setObjectName(Key); Field->setProperty("defaultValue", hc::defaults::edit::SettingValue(Key)); controls_[Key] = Field;
            OpenCard->addRow(tr("잠금 대기 (busy timeout)"), Field);
        }
        Check(OpenCard, SqliteOpen + "foreignKeys", tr("외래 키 검사 켜기 (PRAGMA foreign_keys)"));
        Check(OpenCard, SqliteOpen + "loadExtension", tr("확장 모듈 불러오기 허용 (load_extension)"));
        Note(OpenCard, tr("확장 모듈은 DLL 코드를 실행하므로 기본으로 막습니다. 쓸 수 없는 폴더의 WAL 파일은 다른 프로그램의 변경을 보지 못하는 상태로 엽니다. 바꾼 값은 다음에 여는 문서부터 씁니다."));
        auto* QuickCard = Card(OpenPage, tr("빠른 보기 (Ctrl+Q)"));
        Check(QuickCard, "documentViews/sqlite/quickView/useSavedKeys", tr("저장한 키가 있으면 암호화 파일도 보여 주기"));
        Note(QuickCard, tr("빠른 보기는 언제나 읽기 전용으로 열고 키를 묻지 않습니다. 보이는 쪽(256행씩)만 읽습니다. SQL 실행과 편집은 F3 · F4 에서 합니다."));
        OpenPage->addStretch();
        // 암호화 (SEE): 위쪽 세그먼트로 ‘SEE 설정’ 과 ‘비밀번호 관리’(저장한 키, 설계 8.3)를 바꾼다(시안).
        auto* SeeTab = Tab(SqliteTabs, tr("암호화 (SEE)"));
        auto* SeeSegments = new fm::ui::SegmentedControl(QStringList{tr("SEE 설정"), tr("비밀번호 관리")}, this);
        SeeSegments->setObjectName("sqliteSeeSegments"); SeeSegments->setSegmentSize(fm::ui::SegmentedControl::Small);
        SeeTab->addWidget(SeeSegments, 0, Qt::AlignLeft);
        auto* SeeStack = new QStackedWidget(this); SeeStack->setObjectName("sqliteSeeStack"); SeeTab->addWidget(SeeStack, 1);
        connect(SeeSegments, &fm::ui::SegmentedControl::currentIndexChanged, SeeStack, &QStackedWidget::setCurrentIndex);
        auto* SeeSettings = new QWidget(SeeStack); auto* SeePage = new QVBoxLayout(SeeSettings); SeePage->setContentsMargins(0, 0, 0, 0); SeePage->setSpacing(12);
        SeeStack->addWidget(SeeSettings);
        auto* SeeCard = Card(SeePage, tr("SEE 상태"));
        {
            const auto See = hc::sqlite::Runtime::See();
            auto* State = new QLabel(See == hc::sqlite::SeeState::Available
                ? tr("포함 — AES-256 (Windows CryptoAPI) · SQLite %1").arg(hc::sqlite::Runtime::Version()) : hc::sqlite::Runtime::SeeText(See), this);
            State->setObjectName("sqliteSeeState"); State->setWordWrap(true);
            SeeCard->addRow(tr("SEE"), State);
            auto* Algorithm = new QLabel(tr("AES-256 — 이 SEE 는 한 가지만 씁니다"), this); SeeCard->addRow(tr("알고리즘"), Algorithm);
            Note(SeeCard, tr("AES-256 이 아닌 SEE 알고리즘(RC4 · AES-128 등)으로 만든 파일은 열지 못할 수 있습니다."));
        }
        const QString SqliteSee = "documentViews/sqlite/see/";
        const bool SeeOn = hc::sqlite::Runtime::See() == hc::sqlite::SeeState::Available;
        auto* KeyCard = Card(SeePage, tr("키 입력 · 변경"));
        Combo(KeyCard, SqliteSee + "keyFormat", tr("키 형식 기본값"), {tr("암호문 (textkey)"), tr("문자열 (key)"), tr("16진 (hexkey)")}, {"textkey", "key", "hexkey"});
        KeyCard->addRow(tr("알고리즘"), new QLabel(tr("AES-256 — 이 SEE 는 한 가지만 씁니다"), this));
        Check(KeyCard, SqliteSee + "backupBeforeRekey", tr("키를 바꾸기 전에 백업 사본 만들기"));
        auto* SaveCard = Card(SeePage, tr("키 저장"));
        Check(SaveCard, SqliteSee + "saveByDefault", tr("키 대화에서 ‘키를 이 PC 에 저장’ 을 미리 켜 두기"));
        Check(SaveCard, SqliteSee + "trySavedKeys", tr("열 때 저장한 키를 먼저 시도"));
        Note(SaveCard, tr("저장한 키는 옆의 ‘비밀번호 관리’ 에서 보고 지웁니다. 빠른 보기는 저장한 키만 쓰고 키를 묻지 않습니다."));
        // SEE 가 없는 빌드 · 라이브러리: 값은 두되 고칠 수 없게(시안 ‘see-off’).
        for (auto* Form : {KeyCard, SaveCard}) Form->parentWidget()->setEnabled(SeeOn);
        SeePage->addStretch();
        auto* KeysWidget = new QWidget(SeeStack); auto* KeysPage = new QVBoxLayout(KeysWidget); KeysPage->setContentsMargins(0, 0, 0, 0); KeysPage->setSpacing(12);
        SeeStack->addWidget(KeysWidget);
        auto* KeysCard = Card(KeysPage, QString());
        auto* Keys = new hc::sqlite::KeyManagerPage(QFileInfo(path_).absolutePath(), KeysWidget);
        KeysCard->addRow(Keys);
        auto* StoreCard = Card(KeysPage, tr("보관"));
        {
            auto* Where = new QLabel(tr("HyperEditor 설정 폴더 › sqlite-keys.dat"), this); Where->setObjectName("sqliteKeysLocation");
            Where->setToolTip(QDir::toNativeSeparators(QDir(QFileInfo(path_).absolutePath()).filePath("sqlite-keys.dat")));
            StoreCard->addRow(tr("저장 위치"), Where);
            StoreCard->addRow(tr("보호"), new QLabel(tr("Windows DPAPI — 이 PC 의 현재 사용자만 풀 수 있음"), this));
        }
        Note(StoreCard, tr("설정 파일과 ‘기존 설정 가져오기’ 에는 들어가지 않습니다. 다른 PC · 다른 사용자 계정으로 옮기면 키를 다시 넣어야 합니다. ‘키 보기’ 는 Windows 로그인 확인 뒤에만 보입니다. 이 목록의 삭제 · 정리는 바로 저장되며 ‘취소’ 로 되돌리지 않습니다."));
    }
    auto* Footer = new QFrame(this); Footer->setObjectName("settingsFooter"); Footer->setFrameShape(QFrame::StyledPanel); fm::style::setFooter(Footer);
    // 종이색 바닥 줄 64(Carbon 시안 .df — 단추 32 + 위아래 15 + 틀 1 px), 다른 디자인은 예전 여백
    const bool PaperFooter = fm::style::themeColorsFor(this).isPaperFluent();
    auto* FooterRow = new QHBoxLayout(Footer); FooterRow->setContentsMargins(PaperFooter ? QMargins(15, 15, 15, 15) : QMargins(16, 8, 16, 8)); FooterRow->setSpacing(8); Layout->addWidget(Footer);
    auto* Defaults = new QPushButton(tr("기본값"), Footer);
    Defaults->setObjectName("settingsDefaults");
    Defaults->setAutoDefault(false);
    FooterRow->addWidget(Defaults);
    error_ = new QLabel(Footer); error_->setObjectName("settingsError"); error_->setWordWrap(true); error_->setTextInteractionFlags(Qt::TextSelectableByMouse); FooterRow->addWidget(error_, 1);
    auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, Footer); Buttons->setObjectName("settingsButtons"); FooterRow->addWidget(Buttons);
    Buttons->button(QDialogButtonBox::Ok)->setText(tr("확인")); Buttons->button(QDialogButtonBox::Apply)->setText(tr("적용"));
    Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    fm::style::setButtonRole(Buttons->button(QDialogButtonBox::Ok), fm::style::ButtonRole::Primary);
    connect(Buttons, &QDialogButtonBox::accepted, this, [this] { if (Apply()) accept(); });
    connect(Buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(Buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] { Apply(); });
    connect(Defaults, &QPushButton::clicked, this, [this, List] {
        // Rows: 공통 0 · 세션 · 복구 1 · 텍스트 편집기 2 · 단축키 3 · EPUB 4 · 마크다운 5 · reStructuredText 6 · 이미지 뷰어 7 · 탐색기 · 워크스페이스 8 · SQLite 9.
        // SQLite: 이 범주의 값만. 저장한 키와 실행 기록은 건드리지 않는다(설계 4.5).
        if (List->currentRow() == 9) {
            for (auto I = controls_.begin(); I != controls_.end(); ++I) if (I.key().startsWith("documentViews/sqlite/")) {
                const auto Default = hc::defaults::edit::SettingValue(I.key());
                if (auto* Font = qobject_cast<QFontComboBox*>(I.value())) Font->setCurrentFont(QFont(Default.toString()));
                else if (auto* Box = qobject_cast<QComboBox*>(I.value())) Box->setCurrentIndex(qMax(0, Box->findData(Default)));
                else if (auto* Number = qobject_cast<QSpinBox*>(I.value())) Number->setValue(Default.toInt());
                else if (auto* Toggle = qobject_cast<QCheckBox*>(I.value())) Toggle->setChecked(Default.toBool());
                else if (auto* Line = qobject_cast<QLineEdit*>(I.value())) Line->setText(Default.toString());
            }
            return;
        }
        // 탐색기 · 워크스페이스: 이 페이지의 값만. 기억한 선택은 ‘고른 항목 지우기’ 로 지운다.
        if (List->currentRow() == 8) {
            for (auto I = controls_.begin(); I != controls_.end(); ++I) if (I.key().startsWith("documentViews/explorer/") || I.key().startsWith("documentViews/workspace/")) {
                const auto Default = hc::defaults::edit::SettingValue(I.key());
                if (auto* Toggle = qobject_cast<QCheckBox*>(I.value())) Toggle->setChecked(Default.toBool());
                else if (auto* Box = qobject_cast<QComboBox*>(I.value())) Box->setCurrentIndex(qMax(0, Box->findData(Default)));
                else if (auto* Line = qobject_cast<QLineEdit*>(I.value())) Line->setText(Default.toString());
            }
            return;
        }
        if (List->currentRow() == 1) {
            for (const auto* Key : {"documentViews/textView/recoveryEnabled", "documentViews/textView/hotExitEnabled", "documentViews/textView/restoreCleanDocuments",
                    "documentViews/recovery/startupAction", "documentViews/recovery/retentionDays", "documentViews/recovery/maxMiB"}) {
                const auto Default = hc::defaults::edit::SettingValue(Key);
                if (auto* Toggle = qobject_cast<QCheckBox*>(controls_[Key])) Toggle->setChecked(Default.toBool());
                else if (auto* Box = qobject_cast<QComboBox*>(controls_[Key])) Box->setCurrentIndex(qMax(0, Box->findData(Default)));
            }
            return;
        }
        if (List->currentRow() == 2 && findChild<QTabWidget*>("textViewerTabs")->currentIndex() == 5) {
            wordMarkPage_->Load({});
            return;
        }
        if (List->currentRow() == 2 && findChild<QTabWidget*>("textViewerTabs")->currentIndex() == 4) {
            searchPage_->Load({});
            findChild<QCheckBox*>("searchHighlight/minimap")->setChecked(true);
            return;
        }
        if (List->currentRow() == 2 && findChild<QTabWidget*>("textViewerTabs")->currentIndex() == 3) {
            currentLinePage_->Load({});
            return;
        }
        if (List->currentRow() == 2 && findChild<QTabWidget*>("textViewerTabs")->currentIndex() == 2) {
            for (auto I = controls_.cbegin(); I != controls_.cend(); ++I) {
                if (!I.key().startsWith("documentViews/textView/caret")) continue;
                const auto Value = hc::defaults::edit::SettingValue(I.key());
                if (auto* Box = qobject_cast<QComboBox*>(I.value())) Box->setCurrentIndex(Box->findData(Value));
                if (auto* Number = qobject_cast<QSpinBox*>(I.value())) Number->setValue(Value.toInt());
                if (auto* Toggle = qobject_cast<QCheckBox*>(I.value())) Toggle->setChecked(Value.toBool());
            }
            return;
        }
        if (List->currentRow() == 2 && findChild<QTabWidget*>("textViewerTabs")->currentIndex() == 1) {
            auto Mode = textColorMode(); auto Colors = textColors_[Mode].toObject();
            for (const auto& Key : Colors.keys()) Colors[Key] = QJsonValue::Null;
            const auto Legacy = legacyTextColors_[Mode].toObject();
            for (const auto& Key : Legacy.keys()) if (Key.startsWith("text.lexer.")) Colors[Key] = QJsonValue::Null;
            textColors_[Mode] = Colors; refreshTextColorRows(); return;
        }
        if (List->currentRow() == 4) {
            epubSettings_->ResetDraft();
            for (auto I = controls_.begin(); I != controls_.end(); ++I) if (I.key().startsWith("documentViews/epubEditor/")) {
                const auto Default = hc::defaults::edit::SettingValue(I.key());
                if (auto* Field = qobject_cast<QLineEdit*>(I.value())) Field->setText(Default.toString());
                else if (auto* Check = qobject_cast<QCheckBox*>(I.value())) Check->setChecked(Default.toBool());
            }
            return;
        }
        if (List->currentRow()==7) {
            for (auto It=controls_.cbegin(); It!=controls_.cend(); ++It) {
                if (!It.key().startsWith("documentViews/imageView/")) continue;
                const auto Value=hc::defaults::edit::SettingValue(It.key());
                if (auto *CheckBox=qobject_cast<QCheckBox*>(It.value())) CheckBox->setChecked(Value.toBool());
                if (auto *ListBox=qobject_cast<QComboBox*>(It.value())) ListBox->setCurrentIndex(ListBox->findData(Value));
                if (auto *Number=qobject_cast<QSpinBox*>(It.value())) Number->setValue(Value.toInt());
            }
            return;
        }
        // reStructuredText: 이 페이지의 값만 기본값으로. 프로젝트별 Python 지정과 추가 패키지 · 창 배치는 남긴다.
        if(List->currentRow()==6){
            for(auto I=controls_.begin();I!=controls_.end();++I)if(I.key().startsWith("documentViews/rst/")){
                const auto Default=hc::defaults::edit::SettingValue(I.key());
                if(auto* Font=qobject_cast<QFontComboBox*>(I.value()))Font->setCurrentFont(QFont(Default.toString()));
                else if(auto* Box=qobject_cast<QComboBox*>(I.value()))Box->setCurrentIndex(qMax(0,Box->findData(Default)));
                else if(auto* Number=qobject_cast<QSpinBox*>(I.value()))Number->setValue(Default.toInt());
                else if(auto* Real=qobject_cast<QDoubleSpinBox*>(I.value()))Real->setValue(Default.toDouble());
                else if(auto* Toggle=qobject_cast<QCheckBox*>(I.value()))Toggle->setChecked(Default.toBool());
                else if(auto* Line=qobject_cast<QLineEdit*>(I.value()))Line->setText(Default.toString());
            }
            return;
        }
        if(List->currentRow()==5){const auto Original=base_;base_=values();settings::UnifiedConfig::Set(base_,{"documentViews","markdown"},QJsonObject{});loadControls();base_=Original;return;}
        if (List->currentRow() == 3) { for (auto* Control : controls_) if (auto* Field = qobject_cast<QKeySequenceEdit*>(Control)) Field->setKeySequence(QKeySequence(Field->property("defaultValue").toString())); return; }
        imported_ = {}; const auto Original = base_; base_ = hc::defaults::edit::DefaultDocument(); loadControls(); base_ = Original;
    });
    QString Error; valid_ = settings::UnifiedConfig::Load(path_, base_, Error);
    if (!valid_) error_->setText(tr("설정을 읽을 수 없습니다.\n%1\n%2").arg(QDir::toNativeSeparators(path_), Error));
    Buttons->button(QDialogButtonBox::Ok)->setEnabled(valid_); Buttons->button(QDialogButtonBox::Apply)->setEnabled(valid_);
    loadControls();
    initial_ = values();
    refreshRecoveryUsage();
    for (auto* Control : controls_) if (auto* Field = qobject_cast<QKeySequenceEdit*>(Control))
        connect(Field, &QKeySequenceEdit::keySequenceChanged, this, &DocumentSettingsDialog::validateShortcuts);
    validateShortcuts();
}
void DocumentSettingsDialog::populateCaretPage(QVBoxLayout* Layout)
{
    const QString Prefix = "documentViews/textView/caret";
    auto* Columns = new QHBoxLayout;
    Layout->addLayout(Columns);
    auto* Left = new QVBoxLayout;
    auto* Right = new QVBoxLayout;
    Columns->addLayout(Left, 1);
    Columns->addLayout(Right, 1);
    Columns->setSpacing(16);
    const auto Register = [&](QWidget* Field, const QString& Suffix) {
        Field->setObjectName(Prefix + Suffix);
        controls_[Field->objectName()] = Field;
    };
    const QStringList Shapes{tr("세로선"), tr("밑줄"), tr("블록")};
    struct Mode {
        QGroupBox* box_;
        QComboBox* shape_;
        QSpinBox* line_;
        QSpinBox* bar_;
    };
    const auto AddMode = [&](const QString& Title, const QString& Key) {
        auto* Box = new QGroupBox(Title);
        Left->addWidget(Box);
        auto* Stack = new QVBoxLayout(Box);
        auto* Row = new QHBoxLayout;
        Stack->addLayout(Row);
        // Keep one value in the dialog's normal JSON binding, shown as three exclusive buttons.
        auto* Shape = new QComboBox(Box);
        Shape->hide();
        Register(Shape, Key);
        auto* Buttons = new QButtonGroup(Box);
        for (int I = 0; I < 3; ++I) {
            Shape->addItem(Shapes[I], I+1);
            auto* Button = new QToolButton(Box);
            Button->setObjectName(Key + QString::number(I+1));
            Button->setText(Shapes[I]);
            Button->setCheckable(true);
            Button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            Button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            QPixmap Icon(42, 24);
            Icon.fill(Qt::transparent);
            QPainter P(&Icon);
            P.setPen(palette().color(QPalette::Text));
            P.drawText(QRect(0, 0, 20, 24), Qt::AlignRight | Qt::AlignVCenter, "A");
            const QColor Accent = palette().color(QPalette::Highlight);
            if (I == 0) P.fillRect(20, 2, 2, 20, Accent);
            if (I == 1) P.fillRect(22, 21, 10, 2, Accent);
            if (I == 2) { P.fillRect(21, 2, 12, 20, Accent); P.setPen(palette().color(QPalette::HighlightedText)); }
            P.drawText(QRect(21, 0, 12, 24), Qt::AlignCenter, "B");
            P.end();
            Button->setIcon(QIcon(Icon));
            Button->setIconSize(Icon.size());
            Buttons->addButton(Button, I);
            Row->addWidget(Button);
        }
        connect(Buttons, &QButtonGroup::idClicked, Shape, &QComboBox::setCurrentIndex);
        connect(Shape, &QComboBox::currentIndexChanged, Buttons, [Buttons](int Index) {
            if (auto* Button = Buttons->button(Index)) Button->setChecked(true);
        });
        Buttons->button(0)->setChecked(true);
        auto* Sizes = new QStackedWidget(Box);
        Stack->addWidget(Sizes);
        const auto Thickness = [&](const QString& Suffix, int Maximum) {
            auto* Page = new QWidget;
            auto* Line = new QHBoxLayout(Page);
            Line->setContentsMargins(0,0,0,0);
            auto* Slider = new QSlider(Qt::Horizontal);
            auto* Value = new QSpinBox;
            Register(Value, Key + Suffix);
            Slider->setRange(1, Maximum);
            Value->setRange(1, Maximum);
            Value->setSuffix(" px");
            Slider->setAccessibleName(Title + tr(" 두께"));
            Value->setAccessibleName(Slider->accessibleName());
            Line->addWidget(new QLabel(tr("두께")));
            Line->addWidget(Slider, 1);
            Line->addWidget(Value);
            connect(Value, &QSpinBox::valueChanged, Slider, &QSlider::setValue);
            connect(Slider, &QSlider::valueChanged, Value, &QSpinBox::setValue);
            Sizes->addWidget(Page);
            return Value;
        };
        auto* Line = Thickness("Line", 20);
        auto* Bar = Thickness("Bar", 6);
        Sizes->addWidget(new QLabel(tr("글자 폭에 맞춤")));
        connect(Shape, &QComboBox::currentIndexChanged, Sizes, &QStackedWidget::setCurrentIndex);
        return Mode{Box, Shape, Line, Bar};
    };
    const auto Insert = AddMode(tr("삽입 모드"), "Insert");
    const auto Overwrite = AddMode(tr("덮어쓰기 모드"), "Overwrite");
    auto* After = new QCheckBox(tr("선택 영역 뒤에 블록 표시"));
    auto* Hidden = new QCheckBox(tr("캐럿 숨김"));
    Register(After, "After");
    Register(Hidden, "Hidden");
    Left->addWidget(After);
    Left->addWidget(Hidden);
    auto* Options = new QFormLayout;
    Left->addLayout(Options);
    const auto List = [&](const QString& Name, const QString& Title, const QStringList& Items) {
        auto* Combo = new QComboBox;
        Register(Combo, Name);
        for (const auto& Item : Items) Combo->addItem(Item, Combo->count()+1);
        Options->addRow(Title, Combo);
        return Combo;
    };
    auto* Ime = List("Hangul", tr("IME 조합 중 표시"), {tr("밑줄 + 세로선"), tr("블록"), tr("밑줄"), tr("일반 캐럿")});
    auto* Language = List("Language", tr("한영 표시"), {tr("색상 + 가/A"), tr("색상만"), tr("가/A만"), tr("표시 안 함")});
    Left->addStretch();

    auto* PreviewBox = new QGroupBox(tr("미리보기"));
    Right->addWidget(PreviewBox);
    auto* Stack = new QVBoxLayout(PreviewBox);
    auto* Top = new QHBoxLayout;
    auto* Korean = new QCheckBox(tr("한글 입력"));
    auto* Example = new QComboBox;
    Example->addItems({"HyperEditor", tr("텍스트 편집기"), "file_name.txt"});
    Top->addWidget(Korean);
    Top->addWidget(Example, 1);
    Stack->addLayout(Top);
    auto* Preview = new CaretPreview;
    Preview->setObjectName("caretPreview");
    Preview->setMinimumSize(210, 270);
    Stack->addWidget(Preview);
    auto* Selection = new QCheckBox(tr("영역 선택 예시"));
    auto* Dark = new QCheckBox(tr("어두운 배경"));
    auto* Bottom = new QHBoxLayout;
    Bottom->addWidget(Selection);
    Bottom->addWidget(Dark);
    Stack->addLayout(Bottom);
    Right->addStretch();
    Layout->addStretch();

    const auto Refresh = [=, this] {
        const bool Show = !Hidden->isChecked();
        const int Lang = Language->currentData().toInt();
        const bool Tags = Show && (Lang == 1 || Lang == 3);
        const bool Ko = Korean->isChecked();
        Preview->colors_ = Lang == 1 || Lang == 2;
        Preview->dark_ = Dark->isChecked();
        Preview->samples_.clear();
        Ime->setEnabled(Show);
        Language->setEnabled(Show);
        After->setEnabled(Show && (Insert.shape_->currentIndex() == 2 || Overwrite.shape_->currentIndex() == 2));
        const auto Width = [](const Mode& M) { return M.shape_->currentIndex() == 1 ? M.bar_->value() : M.line_->value(); };
        for (const auto& M : {Insert, Overwrite}) {
            M.box_->setEnabled(Show);
            const int Shape = Show ? M.shape_->currentData().toInt() : 0;
            const int End = Example->currentIndex() == 1 ? 4 : 5;
            const int Pos = End - int(Selection->isChecked() && Shape == 3 && !After->isChecked());
            auto Title = M.box_->title() + "  ·  " + (Show ? M.shape_->currentText() : tr("숨김"));
            if (Shape == 1 || Shape == 2) Title += QString(" %1 px").arg(Width(M));
            Preview->samples_.append(CaretPreview::Sample{Title, Example->currentText(), Tags ? (Ko ? "가" : "A") : "",
                Pos, Shape, Width(M), Ko, false, Selection->isChecked()});
        }
        const int Style = Ime->currentData().toInt();
        const int Shape = !Show ? 0 : Style == 4 ? Insert.shape_->currentData().toInt() : Style == 2 ? 3 : Style == 1 ? 1 : 0;
        Preview->samples_.append(CaretPreview::Sample{tr("한글 조합 중") + "  ·  " + (Show ? Ime->currentText() : tr("숨김")),
            "안녕히 ", Tags ? "가" : "", Style == 2 ? 2 : 3, Shape, Style == 4 ? Width(Insert) : 1,
            true, Show && (Style == 1 || Style == 3), false});
        Preview->update();
    };
    for (auto* Field : {Insert.shape_, Overwrite.shape_, Ime, Language, Example})
        connect(Field, &QComboBox::currentIndexChanged, Preview, Refresh);
    for (auto* Field : {Insert.line_, Insert.bar_, Overwrite.line_, Overwrite.bar_})
        connect(Field, &QSpinBox::valueChanged, Preview, Refresh);
    for (auto* Field : {After, Hidden, Korean, Selection, Dark})
        connect(Field, &QCheckBox::toggled, Preview, Refresh);
    Refresh();
}

void DocumentSettingsDialog::populateTextColorPage(QVBoxLayout* Layout)
{
    auto* Page = Layout->parentWidget();
    auto* Form = new QFormLayout; Layout->addLayout(Form);
    colorTheme_ = new QComboBox(Page); colorTheme_->setObjectName("textColorTheme");
    colorTheme_->addItem(tr("본체 따르기"), "product");
    colorTheme_->addItem(tr("밝은 테마"), "light"); colorTheme_->addItem(tr("어두운 테마"), "dark");
    colorTheme_->setCurrentIndex(0);
    Form->addRow(tr("테마"), colorTheme_);
    colorLanguage_ = new QComboBox(Page); colorLanguage_->setObjectName("textColorLanguage");
    colorLanguage_->addItem(tr("공통 색상"), QString{});
    const auto& Registry = TextLexerRegistry::instance();
    for (const auto& Name : Registry.displayNames()) if (Registry.lexerKeyForDisplayName(Name) != "none") colorLanguage_->addItem(Name, Name);
    colorLanguage_->setMaxVisibleItems(20); Form->addRow(tr("언어 / 렉서"), colorLanguage_);
    auto* Help = new QLabel(tr("본체 따르기는 현재 화면 테마의 색상을 편집합니다. 색상은 밝은·어두운 테마별로 저장됩니다. 언어 색상을 비워 두면 공통 구문 색상을 따릅니다."), Page); Help->setWordWrap(true); Layout->addWidget(Help);
    colorTable_ = new QTableWidget(Page); colorTable_->setObjectName("textColorTable"); colorTable_->setColumnCount(2);
    colorTable_->setHorizontalHeaderLabels({tr("항목"), tr("색상")}); colorTable_->verticalHeader()->hide();
    colorTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    colorTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    colorTable_->setSelectionMode(QAbstractItemView::NoSelection); colorTable_->setMinimumHeight(180);
    Layout->addWidget(colorTable_, 1);
    auto* PreviewLabel = new QLabel(tr("미리보기"), Page); Layout->addWidget(PreviewLabel);
    colorPreview_ = new ScintillaQtDirectBackend(Page, Page); colorPreview_->widget()->setObjectName("textColorPreview");
    colorPreview_->setEditorFont(QFont(hc::defaults::edit::SettingsPreviewFont()["family"].toString(), hc::defaults::edit::SettingsPreviewFont()["pointSize"].toInt()));
    auto PreviewSettings = ScintillaEditorSettings::standard(); PreviewSettings.lineNumberMarginDigits = 2;
    PreviewSettings.showCodeFolding = false; colorPreview_->applySettings(PreviewSettings);
    colorPreview_->widget()->setMinimumHeight(120); colorPreview_->widget()->setMaximumHeight(170);
    colorPreview_->setReadOnly(true); Layout->addWidget(colorPreview_->widget());
    connect(colorTheme_, &QComboBox::currentIndexChanged, this, &DocumentSettingsDialog::refreshTextColorRows);
    connect(colorLanguage_, &QComboBox::currentIndexChanged, this, &DocumentSettingsDialog::refreshTextColorRows);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] {
        if (colorTheme_->currentData().toString() == "product") refreshTextColorRows();
    });
}

QString DocumentSettingsDialog::textColorMode() const
{
    const auto Mode = colorTheme_->currentData().toString();
    // The selector edits a palette; store overrides in the renderer's light/dark bucket.
    return Mode == "product"
        ? (fm::style::isDarkVariant(fm::style::ThemeManager::instance().effectiveVariant()) ? QStringLiteral("dark") : QStringLiteral("light"))
        : Mode;
}

void DocumentSettingsDialog::loadTextColors()
{
    textColors_ = settings::UnifiedConfig::Value(base_, {"documentViews", "textView", "colors"}).toObject();
    const auto Legacy = settings::UnifiedConfig::Decode(settings::UnifiedConfig::Value(base_, {"documentViews", "theme", "colorOverridesJson"})).toByteArray();
    legacyTextColors_ = QJsonDocument::fromJson(Legacy).object();
    refreshTextColorRows();
}

QColor DocumentSettingsDialog::textDraftColor(const QString& Key) const
{
    const auto Mode = textColorMode();
    const auto Colors = textColors_[Mode].toObject();
    const auto Value = Colors.value(Key);
    if (Value.isString() && QColor(Value.toString()).isValid()) return QColor(Value.toString());
    if (Value.isUndefined() && Key.startsWith("text.lexer.")) {
        const QColor Legacy(legacyTextColors_[Mode].toObject()[Key].toString()); if (Legacy.isValid()) return Legacy;
    }
    if (Key.startsWith("text.lexer.rst."))
        return ThemeManager::defaultColors(Mode == "dark" ? ThemeManager::Dark : ThemeManager::Light).value(Key);
    if (Key.startsWith("text.lexer.") && Key.count('.') > 2) {
        const auto* Profile = TextLexerRegistry::instance().profileForDisplayName(colorLanguage_->currentData().toString());
        if (Profile && Profile->languageId != Profile->lexerKey) {
            const auto SharedKey = QStringLiteral("text.lexer.%1.%2").arg(Profile->lexerKey, Key.section('.', -1));
            const auto Shared = Colors.value(SharedKey);
            if (Shared.isString() && QColor(Shared.toString()).isValid()) return QColor(Shared.toString());
            if (Shared.isUndefined()) { const QColor Legacy(legacyTextColors_[Mode].toObject()[SharedKey].toString()); if (Legacy.isValid()) return Legacy; }
        }
        return textDraftColor("text.lexer." + Key.section('.', -1));
    }
    return ThemeManager::defaultColors(Mode == "dark" ? ThemeManager::Dark : ThemeManager::Light).value(Key);
}

void DocumentSettingsDialog::refreshTextColorRows()
{
    if (!colorTable_) return;
    const auto Mode = textColorMode();
    const auto Language = colorLanguage_->currentData().toString();
    const auto* Profile = Language.isEmpty() ? nullptr : TextLexerRegistry::instance().profileForDisplayName(Language);
    QList<QPair<QString, QString>> Rows;
    if (!Profile) {
        for (const auto& Entry : ThemeManager::editableColorEntries())
            if (Entry.key.startsWith("text.") && Entry.key.count('.') <= 2) Rows.append({Entry.key, QString(Entry.label).remove("Text ").replace("편집기 배경", tr("본문 배경")).replace("Lexer ", tr("구문 · "))});
    } else if (Profile->lexerKey == "rst-container") {
        // The reST lexer has its own style set, listed in the order of ThemeManager::editableColorEntries().
        for (const auto& Entry : ThemeManager::editableColorEntries())
            if (Entry.key.startsWith("text.lexer.rst.")) Rows.append({Entry.key, QString(Entry.label).remove("reST ")});
    } else {
        QSet<QString> Tokens; for (const auto& Token : Profile->styles) Tokens.insert(Token);
        for (const auto& Entry : ThemeManager::editableColorEntries()) if (Entry.key.startsWith("text.lexer.") && Entry.key.count('.') == 2) {
            const auto Token = Entry.key.section('.', -1);
            if (Tokens.isEmpty() || Tokens.contains(Token)) Rows.append({QStringLiteral("text.lexer.%1.%2").arg(Profile->languageId, Token), QString(Entry.label).remove("Lexer ")});
        }
    }
    // QTableWidget defers widget destruction; names must identify the current
    // fields even when the theme/language changes before the next event loop.
    for (auto* Edit : colorTable_->findChildren<QLineEdit*>()) Edit->setObjectName({});
    colorTable_->setRowCount(0); colorTable_->setRowCount(Rows.size());
    for (int Row = 0; Row < Rows.size(); ++Row) {
        const auto [Key, Label] = Rows[Row];
        auto* Item = new QTableWidgetItem(Label); Item->setFlags(Qt::ItemIsEnabled); colorTable_->setItem(Row, 0, Item);
        auto* Cell = new QWidget(colorTable_); auto* Line = new QHBoxLayout(Cell); Line->setContentsMargins(4, 2, 4, 2); Line->setSpacing(6);
        auto* Edit = new QLineEdit(Cell); Edit->setObjectName("textColor/" + Key); Edit->setAccessibleName(Label); Edit->setMaxLength(9); Edit->setClearButtonEnabled(true);
        const auto Value = textColors_[Mode].toObject().value(Key);
        if (Value.isString()) Edit->setText(Value.toString());
        else if (Value.isUndefined() && Key.startsWith("text.lexer.")) Edit->setText(legacyTextColors_[Mode].toObject()[Key].toString());
        const auto Default = textDraftColor(Key);
        Edit->setPlaceholderText(tr("기본값 %1").arg(Default.name(Default.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb)));
        auto* Pick = new QPushButton(tr("선택…"), Cell); Pick->setAccessibleName(tr("%1 색상 선택").arg(Label));
        auto* Reset = new QPushButton(tr("기본값"), Cell); Reset->setAccessibleName(tr("%1 기본값").arg(Label));
        auto RefreshSwatch = [this, Key, Pick] {
            QPixmap Swatch(20, 16); Swatch.fill(textDraftColor(Key)); Pick->setIcon(QIcon(Swatch));
        };
        RefreshSwatch();
        connect(Edit, &QLineEdit::textChanged, this, [this, Edit, Key, Mode, RefreshSwatch] {
            auto Colors = textColors_[Mode].toObject(); const auto Value = Edit->text().trimmed();
            Colors[Key] = Value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(Value);
            textColors_[Mode] = Colors; RefreshSwatch(); refreshTextColorPreview();
        });
        connect(Pick, &QPushButton::clicked, this, [this, Key, Edit, Label] {
            const auto Color = QColorDialog::getColor(textDraftColor(Key), this, Label);
            if (Color.isValid()) Edit->setText(Color.name(QColor::HexRgb));
        });
        connect(Reset, &QPushButton::clicked, Edit, &QLineEdit::clear);
        Line->addWidget(Edit, 1); Line->addWidget(Pick); Line->addWidget(Reset);
        colorTable_->setCellWidget(Row, 1, Cell); colorTable_->setRowHeight(Row, qMax(36, Cell->sizeHint().height()));
    }
    refreshTextColorPreview();
}

void DocumentSettingsDialog::refreshTextColorPreview()
{
    if (!colorPreview_) return;
    const auto Language = colorLanguage_->currentData().toString();
    const auto* Profile = Language.isEmpty() ? nullptr : TextLexerRegistry::instance().profileForDisplayName(Language);
    const auto PreviewLanguage = Profile ? Language : QStringLiteral("Batch");
    const auto* PreviewProfile = TextLexerRegistry::instance().profileForDisplayName(PreviewLanguage);
    const auto Lexer = PreviewProfile ? PreviewProfile->lexerKey : QString{};
    QString Sample = "// comment\nconst value = \"sample\";\nreturn value + 42;\n";
    if (Lexer == "batch") Sample = "@echo off\nrem Build script\nSET Tools=%~dp0Tools\nif exist \"%Tools%\" echo Ready\n";
    else if (Lexer == "python") Sample = "# comment\ndef example(value=42):\n    return \"sample\", value\n";
    else if (Lexer == "xml" || Lexer == "hypertext") Sample = "<!-- comment -->\n<book title=\"sample\">\n  <chapter>Text</chapter>\n</book>\n";
    else if (Lexer == "json") Sample = "{\n  \"name\": \"sample\",\n  \"count\": 42, \"ready\": true\n}\n";
    else if (Lexer == "yaml") Sample = "# comment\nname: sample\ncount: 42\nready: true\n";
    else if (Lexer == "rst-container") Sample = tr(".. _sample:\n\n제목\n====\n\n*강조*, **굵게**, ``리터럴``, :ref:`sample`, |release|, `링크 <https://example.com>`_\n\n.. note::\n   :class: tip\n\n   본문::\n\n      literal block\n\n----\n");
    colorPreview_->setReadOnly(false); colorPreview_->setText(Sample); colorPreview_->applyLanguage(PreviewLanguage);
    const auto TextSettings = settings::UnifiedConfig::Value(base_, {"documentViews", "textView"}).toObject();
    colorPreview_->setEditorFont(QFont(TextSettings["fontFamily"].toString(hc::defaults::edit::SettingsPreviewFont()["family"].toString()), qBound(9, TextSettings["fontSize"].toInt(hc::defaults::edit::SettingsPreviewFont()["pointSize"].toInt()), 16)));
    const auto SciColor = [](const QColor& C) { return qintptr(C.red() | (C.green() << 8) | (C.blue() << 16)); };
    colorPreview_->Send(SCI_STYLESETFORE, STYLE_DEFAULT, SciColor(textDraftColor("text.foreground")));
    colorPreview_->Send(SCI_STYLESETBACK, STYLE_DEFAULT, SciColor(textDraftColor("text.background")));
    colorPreview_->Send(SCI_STYLECLEARALL);
    if (PreviewProfile) for (auto It = PreviewProfile->styles.begin(); It != PreviewProfile->styles.end(); ++It) {
        const auto Key = Profile ? QStringLiteral("text.lexer.%1.%2").arg(Profile->languageId, It.value()) : "text.lexer." + It.value();
        colorPreview_->Send(SCI_STYLESETFORE, It.key(), SciColor(textDraftColor(Key)));
    }
    colorPreview_->Send(SCI_STYLESETFORE, STYLE_LINENUMBER, SciColor(textDraftColor("text.marginForeground")));
    colorPreview_->Send(SCI_STYLESETBACK, STYLE_LINENUMBER, SciColor(textDraftColor("text.marginBackground")));
    colorPreview_->Send(SCI_STYLESETFORE, STYLE_INDENTGUIDE, SciColor(textDraftColor("text.indentGuide")));
    colorPreview_->Send(SCI_SETFOLDMARGINCOLOUR, 1, SciColor(textDraftColor("text.marginBackground")));
    colorPreview_->Send(SCI_SETFOLDMARGINHICOLOUR, 1, SciColor(textDraftColor("text.marginBackground")));
    for (int Element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_INACTIVE_BACK}) {
        const auto Color = textDraftColor("text.selection");
        colorPreview_->Send(SCI_SETELEMENTCOLOUR, Element, SciColor(Color) | (qintptr(Color.alpha()) << 24));
    }
    for (int Element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_INACTIVE_TEXT})
        colorPreview_->Send(SCI_SETELEMENTCOLOUR, Element, SciColor(textDraftColor("text.selectionForeground")) | (qintptr(255) << 24));
    colorPreview_->Send(SCI_SETCARETFORE, SciColor(textDraftColor("text.caret")));
    // The preview never takes focus; show the active current line colors and leave the inactive rows
    // to the editors themselves.
    const auto Frame = textDraftColor("text.currentLineFrame"), Gutter = textDraftColor("text.currentLineGutter"), Number = textDraftColor("text.currentLineNumber");
    colorPreview_->SetCurrentLineColors({Frame, Gutter, Number, Frame, Gutter, Number});
    colorPreview_->Send(SCI_COLOURISE, 0, -1); colorPreview_->setReadOnly(true);
}

void DocumentSettingsDialog::showEvent(QShowEvent* Event)
{
    if (!std::exchange(fitted_, true)) fitDefaultWidth();
    QDialog::showEvent(Event);
}
void DocumentSettingsDialog::fitDefaultWidth()
{
    // 기본 폭 900 에서 단축키 페이지(키 칸 200 · 단추 둘)와 EPUB 탭 일곱 개가 글꼴에 따라 넘쳐 가로 스크롤 막대가 생기고
    // 오른쪽이 잘렸다(격리 호스트의 제품 화면 글꼴에서 더 크다). 페이지마다 스크롤 내용의 최소 폭을 재어, 지금 보이는 페이지가
    // 내용에 주는 폭보다 넓으면 그만큼 창을 넓힌다(가운데 유지, 화면 안). 페이지의 스크롤 영역은 모두 폭이 같다.
    const auto PageScroll = [this](QScrollArea* Scroll) {
        for (auto* Up = Scroll->parentWidget(); Up && Up != this; Up = Up->parentWidget())
            if (qobject_cast<QScrollArea*>(Up)) return false;
        return Scroll->widget() != nullptr;
    };
    int Given = 0, Needed = 0;
    for (auto* Scroll : findChildren<QScrollArea*>()) {
        if (!PageScroll(Scroll)) continue;
        if (Scroll->isVisibleTo(this)) Given = Scroll->width();
        // 아직 보인 적 없는 페이지는 스타일이 글꼴 · 크기를 입히기 전이고, 입힌 뒤에도 숨은 위젯이라 배치가 예전 크기를
        // 기억한다(단축키 줄의 작은 단추 둘에서 10 px). 입히고 배치 기억을 지운 뒤 잰다.
        auto* Content = Scroll->widget();
        Content->ensurePolished();
        for (auto* Child : Content->findChildren<QWidget*>()) Child->updateGeometry();
        for (auto* Layout : Content->findChildren<QLayout*>()) Layout->invalidate();
        // 세로 스크롤 막대가 생기는 페이지도 있으니 그 폭은 늘 더한다.
        Needed = qMax(Needed, Content->minimumSizeHint().width() + 2 * Scroll->frameWidth()
            + Scroll->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, Scroll->verticalScrollBar()));
    }
    if (!Given || Needed <= Given) return;
    const auto Available = screen()->availableGeometry();
    const int Width = qMin(width() + Needed - Given, Available.width() - 40);
    if (Width <= width()) return;
    move(qBound(Available.left(), x() - (Width - width()) / 2, qMax(Available.left(), Available.right() - Width)), y());
    resize(Width, height());
}
void DocumentSettingsDialog::ShowPage(const QString& Key)
{
    static const QStringList Keys{"common", "recovery", "text", "shortcuts", "epub", "markdown", "rst", "image", "explorer", "sqlite"};
    // "sqlite-keys": SQLite › 암호화 (SEE) › 비밀번호 관리(데이터베이스 정보의 ‘저장한 키 › 관리…’).
    const auto Page = Key == "sqlite-keys" ? QStringLiteral("sqlite") : Key;
    if (auto* List = findChild<QListWidget*>("settingsCategories"); List && Keys.contains(Page)) List->setCurrentRow(int(Keys.indexOf(Page)));
    if (Key == "sqlite-keys") {
        if (auto* Tabs = findChild<QTabWidget*>("sqliteSettingsTabs")) Tabs->setCurrentIndex(Tabs->count() - 1);
        if (auto* Segments = findChild<fm::ui::SegmentedControl*>("sqliteSeeSegments")) Segments->setCurrentIndex(1);
    }
}
void DocumentSettingsDialog::loadControls()
{
    loadTextColors();
    const auto Stored = settings::UnifiedConfig::Value(base_, {"documentViews", "shortcuts", "bindings"}).toObject();
    const auto Unknown = DocumentShortcutRegistry::Unknown(Stored);
    if (auto* Diagnostics = findChild<QLabel*>("shortcutDiagnostics"))
        Diagnostics->setText(DocumentShortcutRegistry::Validate(Stored) + (Unknown.isEmpty() ? QString{} : tr("\n지원하지 않는 항목은 원본에 보존됩니다: %1").arg(Unknown.join(", "))));
    auto Effective = base_;
    const auto Text = settings::UnifiedConfig::Value(Effective, {"documentViews", "textView"}).toObject();
    currentLinePage_->Load(Text);
    searchPage_->Load(Text["searchHighlight"].toObject());
    wordMarkPage_->Load(Text["wordMarks"].toObject());
    if (!Text.contains("wordWrapMode")) {
        const int Mode = hc::defaults::edit::TextWrapMode(Text, !Text.isEmpty());
        settings::UnifiedConfig::Set(Effective, {"documentViews", "textView", "wordWrapMode"}, Mode);
    }
    settings::UnifiedConfig::Set(Effective, {"documentViews", "shortcuts", "bindings"}, DocumentShortcutRegistry::Bindings(settings::UnifiedConfig::Value(base_, {"documentViews", "shortcuts", "bindings"}).toObject()));
    for (auto It = controls_.begin(); It != controls_.end(); ++It) {
        const auto Raw = settings::UnifiedConfig::Value(Effective, It.key().split('/'));
        auto Value = Raw.isUndefined() ? hc::defaults::edit::SettingValue(It.key()) : settings::UnifiedConfig::Decode(Raw);
        if (auto* Field = qobject_cast<QFontComboBox*>(It.value())) Field->setCurrentFont(Value.toString().isEmpty() ? QFont(hc::defaults::edit::ViewValue("textView/rulerFontFamily").toString()) : QFont(Value.toString()));
        else if (auto* Field = qobject_cast<QComboBox*>(It.value())) {
            if (!Value.isValid()) Value = hc::defaults::edit::SettingValue(It.key());
            const auto Index = Field->findData(Value); Field->setCurrentIndex(Index < 0 ? Field->findData(hc::defaults::edit::SettingValue(It.key())) : Index);
        } else if (auto* Field = qobject_cast<QSpinBox*>(It.value())) Field->setValue(Value.toInt());
        else if (auto* Field = qobject_cast<QDoubleSpinBox*>(It.value())) Field->setValue(Value.toDouble());
        else if (auto* Field = qobject_cast<QCheckBox*>(It.value())) Field->setChecked(Value.toBool());
        else if (auto* Field = qobject_cast<QLineEdit*>(It.value())) Field->setText(Value.toString());
        else if (auto* Field = qobject_cast<QKeySequenceEdit*>(It.value())) Field->setKeySequence(QKeySequence::fromString(Value.toString(), QKeySequence::PortableText));
    }
    // 기억한 상위 찾기 선택: "기준 루트|고른 루트" 줄(고른 루트가 none 이면 ‘워크스페이스 없이’).
    if (auto* Remembered = findChild<QListWidget*>("workspaceAncestorChoices")) {
        Remembered->clear();
        for (const auto& Line : settings::UnifiedConfig::Decode(settings::UnifiedConfig::Value(Effective, {"documentViews", "workspace", "ancestorChoices"})).toStringList()) {
            const auto At = Line.indexOf(QLatin1Char('|')); if (At <= 0) continue;
            const auto Chosen = Line.mid(At + 1);
            auto* Item = new QListWidgetItem(tr("%1 → %2").arg(QDir::toNativeSeparators(Line.left(At)), Chosen == QLatin1String("none") ? tr("워크스페이스 없이") : QDir::toNativeSeparators(Chosen)), Remembered);
            Item->setData(Qt::UserRole, Line);
        }
    }
}
QJsonObject DocumentSettingsDialog::values() const
{
    auto Result = base_;
    settings::UnifiedConfig::Set(Result, {"documentViews", "textView", "colors"}, textColors_);
    settings::UnifiedConfig::Set(Result, {"documentViews", "textView", "searchHighlight"}, searchPage_->Save());
    settings::UnifiedConfig::Set(Result, {"documentViews", "textView", "wordMarks"}, wordMarkPage_->Save());
    settings::UnifiedConfig::Set(Result, {"documentViews", "textView", "currentLineStyle"}, currentLinePage_->Save());
    for (auto It = controls_.begin(); It != controls_.end(); ++It) {
        QVariant Value;
        if (auto* Field = qobject_cast<QFontComboBox*>(It.value())) Value = Field->currentFont().family();
        else if (auto* Field = qobject_cast<QComboBox*>(It.value())) Value = Field->currentData();
        else if (auto* Field = qobject_cast<QSpinBox*>(It.value())) Value = Field->value();
        else if (auto* Field = qobject_cast<QDoubleSpinBox*>(It.value())) Value = Field->value();
        else if (auto* Field = qobject_cast<QCheckBox*>(It.value())) Value = Field->isChecked();
        else if (auto* Field = qobject_cast<QLineEdit*>(It.value())) Value = Field->text().trimmed();
        else if (auto* Field = qobject_cast<QKeySequenceEdit*>(It.value())) Value = Field->keySequence().toString(QKeySequence::PortableText);
        settings::UnifiedConfig::Set(Result, It.key().split('/'), settings::UnifiedConfig::Encode(Value));
    }
    if (auto* Remembered = findChild<QListWidget*>("workspaceAncestorChoices")) {
        QStringList Lines; for (int Row = 0; Row < Remembered->count(); ++Row) Lines.append(Remembered->item(Row)->data(Qt::UserRole).toString());
        settings::UnifiedConfig::Set(Result, {"documentViews", "workspace", "ancestorChoices"}, settings::UnifiedConfig::Encode(Lines));
    }
    settings::UnifiedConfig::Set(Result, {"documentViews", "shortcuts", "schemaVersion"}, 1);
    return Result;
}
void DocumentSettingsDialog::validateShortcuts()
{
    if (!valid_) return;
    const auto Problems = DocumentShortcutRegistry::Issues(settings::UnifiedConfig::Value(values(), {"documentViews", "shortcuts", "bindings"}).toObject());
    // Each problem sits under its row; the footer only counts them and names the first.
    QMap<QString, DocumentShortcutIssue> ById; QMap<QString, int> PerScope;
    for (const auto& Item : Problems) if (!ById.contains(Item.id_)) { ById[Item.id_] = Item; ++PerScope[DocumentShortcutRegistry::ScopeOf(Item.id_)]; }
    for (const auto& Command : DocumentShortcutRegistry::Commands()) {
        auto* Label = findChild<QLabel*>("shortcutIssue/" + Command.id_); auto* Jump = findChild<QPushButton*>("shortcutIssueJump/" + Command.id_); if (!Label || !Jump) continue;
        const auto Item = ById.value(Command.id_); Label->setText(Item.message_.isEmpty() ? QString{} : QStringLiteral("⚠ ") + Item.message_); Label->setVisible(!Item.message_.isEmpty());
        Jump->setProperty("otherId", Item.other_); Jump->setVisible(!Item.other_.isEmpty());
        if (!Item.other_.isEmpty()) for (const auto& Other : DocumentShortcutRegistry::Commands()) if (Other.id_ == Item.other_) Jump->setText(tr("%1 보기").arg(Other.label_));
    }
    if (auto* Scopes = findChild<QListWidget*>("shortcutScopes")) for (int Index = 0; Index < Scopes->count(); ++Index) Scopes->item(Index)->setData(Qt::UserRole + 2, PerScope.value(Scopes->item(Index)->data(Qt::UserRole).toString()));
    if (Problems.isEmpty()) error_->clear();
    else { const auto& First = Problems.first(); QString Label; for (const auto& Command : DocumentShortcutRegistry::Commands()) if (Command.id_ == First.id_) Label = Command.label_;
        error_->setText(tr("단축키 문제 %1건 · %2 › %3").arg(ById.size()).arg(DocumentShortcutRegistry::ScopeLabel(DocumentShortcutRegistry::ScopeOf(First.id_)), Label)); error_->setToolTip(First.message_); }
    auto* Buttons = findChild<QDialogButtonBox*>("settingsButtons");
    Buttons->button(QDialogButtonBox::Ok)->setEnabled(Problems.isEmpty()); Buttons->button(QDialogButtonBox::Apply)->setEnabled(Problems.isEmpty());
    emit ShortcutsValidated();
}
bool DocumentSettingsDialog::Apply(bool ResolveConflicts)
{
    if (!valid_) return false;
    const QRegularExpression ColorPattern(QStringLiteral("^#(?:[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$"));
    for (const auto& Mode : {QString("light"), QString("dark")}) {
        const auto Colors = textColors_[Mode].toObject();
        for (auto It = Colors.begin(); It != Colors.end(); ++It) if (!It.value().isNull() && !ColorPattern.match(It.value().toString()).hasMatch()) {
            error_->setText(tr("색상은 #RRGGBB 또는 #AARRGGBB 형식으로 입력하세요. 비워 두면 기본 색상을 사용합니다.")); return false;
        }
    }
    if(epubSettings_->IsBusy() && epubSettings_->IsDirty()){error_->setText(tr("EPUB 설정을 불러오고 있습니다."));return false;}
    auto Next = values();
    const auto EpubEditor=Next["documentViews"].toObject()["epubEditor"].toObject();
    if(EpubEditor["requireEpubCheck"].toBool()) {
        auto Java=EpubEditor["javaPath"].toString();if(Java.isEmpty())Java=QStandardPaths::findExecutable("java");const auto Jar=EpubEditor["epubcheckJar"].toString();
        if(!QFileInfo(Java).isAbsolute() || !QFileInfo(Java).isFile() || !QFileInfo(Jar).isAbsolute() || !QFileInfo(Jar).isFile() || QFileInfo(Jar).suffix().compare("jar",Qt::CaseInsensitive)!=0){error_->setText(tr("EPUBCheck 필수 검사에는 사용할 수 있는 Java 실행 파일과 EPUBCheck JAR 경로가 필요합니다."));return false;}
    }
    const auto Problem = DocumentShortcutRegistry::Validate(settings::UnifiedConfig::Value(Next, {"documentViews", "shortcuts", "bindings"}).toObject());
    if (!Problem.isEmpty()) { error_->setText(Problem); return false; }
    QJsonObject Saved; QString Error;
    auto Changed = base_;
    for (auto It = imported_.begin(); It != imported_.end(); ++It) Changed[It.key()] = It.value();
    Changed = settings::UnifiedConfig::Changed(initial_, Next, Changed);
    const QStringList LegacyHighlight{"documentViews", "textView", "highlightCurrentLine"};
    const QStringList StylePath{"documentViews", "textView", "currentLineStyle"};
    if (!settings::UnifiedConfig::Value(Changed, LegacyHighlight).isUndefined() ||
        settings::UnifiedConfig::Value(initial_, StylePath) != settings::UnifiedConfig::Value(Next, StylePath)) {
        settings::UnifiedConfig::Set(Changed, StylePath, currentLinePage_->Save());
        settings::UnifiedConfig::Set(Changed, LegacyHighlight, QJsonValue::Undefined);
    }
    settings::UnifiedConfig::Set(Changed, {"documentViews", "textView", "hotExitPolicyVersion"}, 1);
    settings::UnifiedConfig::Set(Changed, {"documentViews", "textView", "hotExitEnabled"}, settings::UnifiedConfig::Value(Next, {"documentViews", "textView", "hotExitEnabled"}));
    const QStringList WrapPath{"documentViews", "textView", "wordWrapMode"};
    const auto Mode = settings::UnifiedConfig::Value(Next, WrapPath);
    if (settings::UnifiedConfig::Value(base_, WrapPath).isUndefined() || Mode != settings::UnifiedConfig::Value(initial_, WrapPath)) {
        settings::UnifiedConfig::Set(Changed, WrapPath, Mode);
        if (Mode.toInt() != 0) settings::UnifiedConfig::Set(Changed, {"documentViews", "textView", "wordWrapLastMode"}, Mode);
        else {
            const auto Previous = settings::UnifiedConfig::Value(initial_, WrapPath).toInt();
            if (Previous != 0) settings::UnifiedConfig::Set(Changed, {"documentViews", "textView", "wordWrapLastMode"}, Previous);
        }
        settings::UnifiedConfig::Set(Changed, {"documentViews", "textView", "wordWrap"}, Mode.toInt() != 0);
    }
    for (const auto& Path : {QStringList{"appearance", "documentWorkspace"}, QStringList{"documentViews", "shortcuts"}}) {
        auto Object = settings::UnifiedConfig::Value(Changed, Path).toObject();
        if (!Object.isEmpty() && !Object.contains("schemaVersion")) { Object["schemaVersion"] = 1; settings::UnifiedConfig::Set(Changed, Path, Object); }
    }
    if (!settings::UnifiedConfig::Save(path_, base_, Changed, Saved, Error, ResolveConflicts)) {
        error_->setText(tr("설정을 저장하지 못했습니다.\n%1\n%2").arg(QDir::toNativeSeparators(path_), Error));
        if (!ResolveConflicts && Error.startsWith("conflict:")) {
            hc::ui::MessageDialog Dialog(QMessageBox::Warning, tr("설정 변경 충돌"), tr("다른 창에서 같은 설정을 변경했습니다."), QMessageBox::Cancel, this);
            auto* Reload = Dialog.addButton(tr("다시 읽기"), QMessageBox::ResetRole);
            auto* Keep = Dialog.addButton(tr("현재 입력 적용"), QMessageBox::AcceptRole); Dialog.exec();
            if (Dialog.clickedButton() == Keep) return Apply(true);
            if (Dialog.clickedButton() == Reload) { valid_ = settings::UnifiedConfig::Load(path_, base_, Error); if (valid_) { imported_ = {}; loadControls(); initial_ = values(); error_->clear(); } }
        }
        return false;
    }
    base_ = Saved; imported_ = {}; loadControls(); initial_ = values();
    if(!epubSettings_->CommitGlobal(Error)){error_->setText(tr("일반 설정은 적용되었으나 EPUB 설정을 적용하지 못했습니다. 입력은 유지됩니다.\n%1").arg(Error));emit PreferencesSaved();return false;}
    error_->clear(); emit PreferencesSaved(); return true;
}
recovery::Policy DocumentSettingsDialog::recoveryPolicy() const
{
    // The page's current choices, before 적용: the usage and the purge button follow what is on screen.
    QJsonObject Configuration; auto Views = values()["documentViews"].toObject();
    Configuration["documentViews"] = Views;
    return recovery::PolicyFrom(Configuration);
}
void DocumentSettingsDialog::refreshRecoveryUsage()
{
    if (!recoveryUsage_) return;
    const auto Generation = ++recoveryGeneration_; const auto Settings = recoveryPolicy();
    auto* Watcher = new QFutureWatcher<recovery::Usage>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, Settings] {
        const auto Usage = Watcher->result(); Watcher->deleteLater();
        if (Generation != recoveryGeneration_) return;
        const auto Size = [](qint64 Bytes) { return Bytes >= 1024 * 1024 ? QStringLiteral("%1 MB").arg(Bytes / 1048576.0, 0, 'f', 1) : QStringLiteral("%1 KB").arg((Bytes + 1023) / 1024); };
        const auto Expiry = [&Settings](const recovery::UsageRow& Row) {
            if (!Row.count_) return QStringLiteral("—");
            if (Row.expired_) return tr("기간 지남 %1개").arg(Row.expired_);
            if (Row.expires_.isValid()) return QLocale().toString(Row.expires_.toLocalTime(), QStringLiteral("yyyy-MM-dd"));
            return Settings.retentionDays_ > 0 ? tr("열려 있는 창에서 사용 중") : tr("무제한");
        };
        const QList<QPair<QString, recovery::UsageRow>> Rows{{tr("편집 사본"), Usage.edits_}, {tr("HotExit 세션"), Usage.hotExit_}, {tr("EPUB 편집 초안"), Usage.epub_}, {tr("압축 파일 편집본"), Usage.archive_}};
        for (int Row = 0; Row < Rows.size(); ++Row) {
            const auto& [Label, Value] = Rows[Row];
            const auto Cell = [this, Row](int Column, const QString& Text, Qt::Alignment Align = Qt::AlignLeft | Qt::AlignVCenter) {
                auto* Item = new QTableWidgetItem(Text); Item->setTextAlignment(Align); recoveryUsage_->setItem(Row, Column, Item); return Item;
            };
            Cell(0, Label); Cell(1, tr("%1개").arg(Value.count_), Qt::AlignRight | Qt::AlignVCenter); Cell(2, Size(Value.bytes_), Qt::AlignRight | Qt::AlignVCenter);
            auto* Expires = Cell(3, Row == 1 ? (Value.count_ ? tr("만료 없음 · 다음 실행에서 이어 감") : QStringLiteral("—")) : Expiry(Value));
            if (Value.expired_) Expires->setForeground(fm::style::themeColorsFor(recoveryUsage_)[fm::style::Token::Danger]);
        }
        const auto Capacity = Settings.maxBytes_ >= 1024LL * 1024 * 1024 && Settings.maxBytes_ % (1024LL * 1024 * 1024) == 0
            ? QStringLiteral("%1 GiB").arg(Settings.maxBytes_ / (1024LL * 1024 * 1024)) : QStringLiteral("%1 MiB").arg(Settings.maxBytes_ / (1024 * 1024));
        recoveryMeter_->setText(tr("합계 %1개 · %2").arg(Usage.Count()).arg(Size(Usage.Bytes())) + (Settings.maxBytes_ > 0 ? QStringLiteral(" / ") + Capacity : tr(" · 용량 무제한")));
        recoveryBar_->setVisible(Settings.maxBytes_ > 0);
        recoveryBar_->setValue(Settings.maxBytes_ > 0 ? int(qMin<qint64>(1000, Usage.Bytes() * 1000 / Settings.maxBytes_)) : 0);
        recoveryPurge_->setEnabled(Usage.Expired() > 0);
        recoveryPurge_->setText(Usage.Expired() > 0 ? tr("기간이 지난 사본 %1개 지금 삭제…").arg(Usage.Expired()) : tr("기간이 지난 사본 없음"));
    });
    Watcher->setFuture(QtConcurrent::run([Root = recoveryRoot_, Settings] { return recovery::Summarize(Root, Settings, QDateTime::currentDateTime()); }));
}
}
