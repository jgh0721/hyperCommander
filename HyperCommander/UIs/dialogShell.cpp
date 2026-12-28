#include "stdafx.h"
#include "dialogShell.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "nativePathCompletion.hpp"
#include "commonLibs/Qt/elidedLabel.hpp"
#include <fmstyle/Glyphs.h>
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/LabelTone.h>
#include "UniqueLibs/renameSelection.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/WrapCheckBox.h>
#include <fmwidgets/WrapLayout.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/DialogFooter.h>
#include "UniqueLibs/qtDialogFrame.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeColors.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/DialogWidgets.h>
#include <QHBoxLayout>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QRadioButton>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QLabel>
#include <QLineEdit>
#include <QFormLayout>
#include <QKeyEvent>
#include <QShowEvent>
#include <QFileDialog>
#include <QSpinBox>
#include <QTabWidget>
#include <QDialogButtonBox>
#include <QShortcut>
#include <QStandardItemModel>
#include <QScreen>
#include "commonLibs/operations/fileOperation.hpp"
#include <QScrollArea>
#include <QVBoxLayout>
#include <QTimer>
#include <QLocale>
#include <algorithm>
#include <array>
#include <chrono>
#include <QStorageInfo>
#include <QDirIterator>
#include <QJsonArray>
#include <QtConcurrent/QtConcurrentRun>
#include <Windows.h>
#include "../../UniqueLibs/settings/appSettings.hpp"

namespace hc::ui {
namespace {
class BackgroundShortcut final : public QObject
{
public:
    explicit BackgroundShortcut(QAbstractButton* Button)
        : QObject(Button), button_(Button), shortcut_(hc::defaults::AuxiliaryShortcut("background"))
    {
        qApp->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* Watched, QEvent* Event) override
    {
        if (Event->type() != QEvent::KeyPress && Event->type() != QEvent::ShortcutOverride) return false;
        // Handle F2 within the dialog even when another shortcut opened its modal loop.
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->keyCombination() != shortcut_ || QApplication::activePopupWidget()) return false;
        const auto* Widget = qobject_cast<QWidget*>(Watched);
        const auto* Window = button_->window();
        const auto* Modal = QApplication::activeModalWidget();
        if (!Widget || Widget->window() != Window || (Modal && Modal != Window) || !button_->isVisible()) return false;
        Event->accept();
        if (Event->type() == QEvent::KeyPress && button_->isEnabled() && !Key->isAutoRepeat()) button_->click();
        return true;
    }

private:
    QAbstractButton* button_;
    QKeyCombination shortcut_;
};

// Paper Fluent separates the dialog header as a surface band above the window-colored body.
class DialogHeaderBand final : public QWidget {
public:
    explicit DialogHeaderBand(QWidget* Parent) : QWidget(Parent) {
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    }
protected:
    void paintEvent(QPaintEvent*) override {
        const auto& Colors = fm::style::themeColorsFor(this);
        if (!Colors.isPaperFluent()) return;
        QPainter Painter(this);
        Painter.fillRect(rect(), Colors[fm::style::Token::Surface]);
        Painter.fillRect(QRect(0, height() - 1, width(), 1), Colors[fm::style::Token::Line]);
    }
};
// Neutral target-volume band below the fields for the compact probe text.
void StyleSummaryBand(QLabel* Label)
{
    const auto Apply = [Label] {
        const auto& Colors = fm::style::themeColorsFor(Label);
        if (!Colors.isPaperFluent()) { Label->setStyleSheet({}); Label->setContentsMargins(0, 0, 0, 0); return; }
        const bool GitVolume = Label->property("hc.git.volume").toBool();
        Label->setStyleSheet(QString(GitVolume ?
            "QLabel { background:%1; color:%2; border-radius:6px; }" :
            "QLabel { background:%1; color:%2; border-radius:6px; padding:6px 10px; }")
            .arg(Colors[fm::style::Token::Alt].name(), Colors[fm::style::Token::Fg2].name()));
        // ElidedLabel이 글자 폭과 높이를 계산할 때는 위젯의 여백만 반영한다.
        Label->setContentsMargins(GitVolume ? QMargins(16, 8, 16, 8) : QMargins{});
    };
    Apply();
    QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Label, Apply);
}
}

class DialogMessage final : public hc::qt::ElidedLabel {
public:
    explicit DialogMessage(QWidget* Parent) : ElidedLabel(Parent) {
        setContentsMargins(24, 0, 0, 0);
        auto Policy = sizePolicy(); Policy.setRetainSizeWhenHidden(true); setSizePolicy(Policy);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { updateTone(); });
        updateTone();
    }
    void SetError(bool Error) { error_ = Error; updateTone(); }
    QSize sizeHint() const override { auto Size = ElidedLabel::sizeHint(); Size.setHeight(qMax(16, Size.height())); return Size; }
protected:
    void paintEvent(QPaintEvent* Event) override {
        ElidedLabel::paintEvent(Event);
        if (text().isEmpty()) return;
        QPainter Painter(this);
        fm::style::paintGlyph(&Painter, fm::style::Glyph::Info, QRectF(0, (height() - 16) / 2.0, 16, 16), palette().color(QPalette::WindowText));
    }
private:
    void updateTone() {
        const auto& Colors = fm::style::themeColorsFor(this);
        auto Palette = palette(); Palette.setColor(QPalette::WindowText, Colors[error_ ? fm::style::Token::Danger : fm::style::Token::Fg2]);
        setPalette(Palette); update();
    }
    bool error_ = false;
};

DialogShell::DialogShell(const QString& Title, QWidget* Parent)
    : QDialog(Parent)
{
    setObjectName(QStringLiteral("hc.dialog.shell"));
    setWindowTitle(Title);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setSizeGripEnabled(true);
    setMinimumSize(420, 260);
    resize(620, 330);
    auto* Layout = new QVBoxLayout(this);
    Layout->setContentsMargins(0, 0, 0, 0);
    Layout->setSpacing(0);
    header_ = new fm::ui::DialogHeader(this);
    header_->setTitle(Title);
    header_->setGlyph(fm::ui::glyph::Folder);
    header_->setSubtitleElide(Qt::ElideMiddle);
    // Board option B: the header band is the title bar (drag, Alt+Space, minimize · close), so the window title
    // is not repeated by a Windows title bar above it.
    headerContainer_ = new DialogHeaderBand(this);
    auto* HeaderLayout = new QVBoxLayout(headerContainer_);
    HeaderLayout->addWidget(header_); Layout->addWidget(headerContainer_);
    DialogCaption::Attach(this, headerContainer_);
    hc::ui::InstallDialogOutline(this);
    auto* Scroll = new QScrollArea(this);
    bodyScroll_ = Scroll;
    Scroll->setWidgetResizable(true);
    Scroll->setFrameShape(QFrame::NoFrame);
    auto* Body = new QWidget(Scroll);
    body_ = Body;
    bodyLayout_ = new QVBoxLayout(Body);
    Scroll->setWidget(Body);
    Layout->addWidget(Scroll, 1);
    auto* Footer = new fm::ui::DialogFooter(this);
    footer_ = Footer;
    auto* Buttons = new QHBoxLayout(Footer);
    Buttons->setSpacing(8);
    // 머리 · 본문 · 바닥 치수는 디자인을 따른다(종이색 = Carbon 시안 골격, qtDialogFrame.hpp FrameMetrics).
    ApplyFrameMetrics(this, [this, HeaderLayout, Buttons] {
        const auto Metrics = FrameMetrics(this);
        auto Header = HeaderBandMargins(Metrics, true, DialogCaption::kButtonsWidth);
        if (compact_ && !fm::style::themeColorsFor(this).isPaperFluent()) Header.setBottom(8);
        HeaderLayout->setContentsMargins(Header);
        headerContainer_->setMinimumHeight(Metrics.headerMinimum_);
        bodyLayout_->setContentsMargins(Metrics.body_);
        bodyLayout_->setSpacing(Metrics.bodySpacing_);
        Buttons->setContentsMargins(Metrics.footer_);
    });
    message_ = new DialogMessage(Footer);
    message_->setObjectName(QStringLiteral("hc.dialog.message"));
    message_->hide();
    Buttons->addWidget(message_, 1);
    accept_ = new fm::ui::Button(tr("확인(&O)"), Footer);
    accept_->setObjectName(QStringLiteral("hc.dialog.accept"));
    accept_->setRole(fm::ui::Button::Primary);
    accept_->setDefault(true);
    cancel_ = new fm::ui::Button(tr("취소(&C)"), Footer);
    cancel_->setObjectName(QStringLiteral("hc.dialog.cancel"));
    cancel_->setAutoDefault(false);
    // 종이색 바닥 줄은 Carbon 시안 .df 순서(취소 · 주 단추 — 주 단추가 오른쪽 끝). 작은 배치(EnableCompactLayout)는 원래 이 순서다.
    // 기본 단추 · Esc · 단축키 · 탭 순서(확인 → 취소, 만든 순서)는 그대로.
    if (fm::style::themeColorsFor(this).isPaperFluent()) { Buttons->addWidget(cancel_); Buttons->addWidget(accept_); }
    else { Buttons->addWidget(accept_); Buttons->addWidget(cancel_); }
    Layout->addWidget(Footer);
    connect(accept_, &QPushButton::clicked, this, &DialogShell::accept);
    connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
}

void DialogShell::SetTitle(const QString& Text) { setWindowTitle(Text); header_->setTitle(Text); }
void DialogShell::SetSummary(const QString& Text) { header_->setSubtitle(Text); }
void DialogShell::SetIconKey(const QString& Key) { header_->setProperty(fm::style::kMenuIconProperty, Key); header_->update(); }
void DialogShell::SetMessage(const QString& Text, bool Error)
{
    message_->SetError(Error);
    message_->SetText(Text);
    message_->setVisible(!Text.isEmpty());
}
void DialogShell::SetAcceptEnabled(bool Enabled)
{
    accept_->setEnabled(Enabled);
    if (backgroundButton_) backgroundButton_->setEnabled(Enabled);
}

void DialogShell::SetBackgroundShortcut(QAbstractButton* Button)
{
    const QKeySequence Shortcut(hc::defaults::AuxiliaryShortcut("background"));
    Button->setText(tr("백그라운드로(%1)").arg(Shortcut.toString(QKeySequence::NativeText)));
    Button->setShortcut(Shortcut);
    new BackgroundShortcut(Button);
}

QPushButton* DialogShell::AddBackgroundButton(const QString& ObjectName, std::function<void()> Submit)
{
    backgroundButton_ = new fm::ui::Button({}, footer_);
    backgroundButton_->setObjectName(ObjectName);
    backgroundButton_->setToolTip(tr("작업을 백그라운드에서 실행합니다."));
    backgroundButton_->setAutoDefault(false);
    SetBackgroundShortcut(backgroundButton_);
    backgroundButton_->setEnabled(accept_->isEnabled());
    connect(backgroundButton_, &QPushButton::clicked, this, std::move(Submit));
    qobject_cast<QHBoxLayout*>(footer_->layout())->insertWidget(0, backgroundButton_);
    return backgroundButton_;
}
QHBoxLayout* DialogShell::FooterLayout() const { return qobject_cast<QHBoxLayout*>(footer_->layout()); }
void DialogShell::AddHeaderWidget(QWidget* Widget)
{
    if (!headerRow_) {
        auto* Layout = qobject_cast<QVBoxLayout*>(headerContainer_->layout());
        headerRow_ = new QHBoxLayout; headerRow_->setSpacing(8);
        Layout->removeWidget(header_); headerRow_->addWidget(header_, 1); Layout->addLayout(headerRow_);
    }
    Widget->setParent(headerContainer_); headerRow_->addWidget(Widget, 0, Qt::AlignVCenter);
}
void DialogShell::SetInitialInput(QLineEdit* Input)
{
    if (initialInput_) initialInput_->removeEventFilter(this);
    initialInput_ = Input;
    if (Input) { Input->installEventFilter(this); Input->setFocus(Qt::OtherFocusReason); }
}
void DialogShell::EnableCompactLayout(int Width)
{
    if (compact_) return;
    compact_ = true;
    // Paper Fluent keeps the operation icon in the surface band; the other designs drop it in compact mode.
    const bool Paper = fm::style::themeColorsFor(this).isPaperFluent();
    auto Header = HeaderBandMargins(FrameMetrics(this), true, DialogCaption::kButtonsWidth);
    if (!Paper) Header.setBottom(8);
    headerContainer_->layout()->setContentsMargins(Header);
    if (!Paper) header_->setGlyph(fm::ui::glyph::None);
    auto* Buttons = qobject_cast<QHBoxLayout*>(footer_->layout());
    Buttons->removeWidget(accept_); Buttons->removeWidget(cancel_);
    Buttons->addWidget(cancel_); Buttons->addWidget(accept_);
    resize(Width, height());
    // The body is a fallback for genuinely smaller work areas. Ordinary compact
    // dialogs fit their content; headers and execution controls never scroll.
    bodyScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}
void DialogShell::FitToContents()
{
    if (!compact_) return;
    bodyLayout_->invalidate(); bodyLayout_->activate();
    const auto Available = screen()->availableGeometry();
    const int Width = std::min(width(), Available.width() - 40);
    const int BodyWidth = std::max(1, Width - 4);
    const int BodyHeight = std::max(bodyLayout_->minimumSize().height(), bodyLayout_->hasHeightForWidth() ? bodyLayout_->totalHeightForWidth(BodyWidth) : bodyLayout_->sizeHint().height());
    const int Wanted = BodyHeight + headerContainer_->sizeHint().height() + footer_->sizeHint().height() + 8;
    resize(Width, std::clamp(Wanted, minimumHeight(), std::max(minimumHeight(), std::min(maximumHeight(), Available.height() - 80))));
}
void DialogShell::ResetBody()
{
    for (auto* Widget : body_->findChildren<QWidget*>(QString{}, Qt::FindDirectChildrenOnly)) Widget->hide();
    const auto Clear = [](auto&& Self, QLayout* Layout) -> void {
        while (auto* Item = Layout->takeAt(0)) {
            if (auto* Child = Item->layout()) Self(Self, Child);
            delete Item;
        }
    };
    Clear(Clear, bodyLayout_);
}
void DialogShell::showEvent(QShowEvent* Event)
{
    FitToContents();
    orderFooterTabs();
    QDialog::showEvent(Event);
    if (initialInput_) initialInput_->setFocus(Qt::OtherFocusReason);
}
void DialogShell::orderFooterTabs()
{
    // 바닥 줄 Tab 순서 = 보이는 순서(왼쪽 → 오른쪽: 보조 … 취소 · 주 단추), 본문 마지막 칸 다음이 바닥 첫 단추.
    // 바닥은 생성자에서 본문 내용보다 먼저 만들어져 포커스 사슬이 '확인 → 취소 → 본문' 이었다. 단추 · 콤보는 하위 대화상자가
    // 나중에 더하거나 옮기므로(백그라운드로 · 되돌리기 · 충돌 처리) 보일 때마다 바닥 배치에서 다시 잇는다.
    QList<QWidget*> Footer;
    const auto Collect = [&Footer](auto&& Self, QLayout* Layout) -> void {
        for (int Index = 0; Index < Layout->count(); ++Index) {
            auto* Item = Layout->itemAt(Index);
            if (auto* Child = Item->layout()) Self(Self, Child);
            else if (auto* Widget = Item->widget(); Widget && (Widget->focusPolicy() & Qt::TabFocus)) Footer.append(Widget);
        }
    };
    Collect(Collect, footer_->layout());
    if (Footer.isEmpty()) return;
    // 처음 포커스는 그대로 둔다: 앱이 정한 포커스가 없으면 Qt 가 고를 칸(사슬의 첫 칸, 그것이 누름 단추면 기본 단추)을 사슬을 바꾸기 전에 정해 둔다.
    QWidget* Initial = nullptr;
    if (!focusWidget() && !initialInput_) {
        for (auto* Widget = nextInFocusChain(); Widget && Widget != this; Widget = Widget->nextInFocusChain())
            if ((Widget->focusPolicy() & Qt::TabFocus) && Widget->isVisibleTo(this) && Widget->isEnabledTo(this)) { Initial = Widget; break; }
        if (qobject_cast<QPushButton*>(Initial) && accept_->isDefault() && accept_->isVisibleTo(this) && accept_->isEnabled()) Initial = accept_;
    }
    QWidget* Last = nullptr;
    for (auto* Widget = nextInFocusChain(); Widget && Widget != this; Widget = Widget->nextInFocusChain())
        if ((Widget->focusPolicy() & Qt::TabFocus) && body_->isAncestorOf(Widget)) Last = Widget;
    if (Last) setTabOrder(Last, Footer.first());
    for (qsizetype Index = 1; Index < Footer.size(); ++Index) setTabOrder(Footer[Index - 1], Footer[Index]);
    if (Initial) Initial->setFocus(Qt::OtherFocusReason);
}
bool DialogShell::eventFilter(QObject* Watched, QEvent* Event)
{
    if (Watched == initialInput_ && Event->type() == QEvent::KeyPress) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (initialInput_->property("hc.pathCompletion.composing").toBool()
            && (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter)) return true;
        if ((Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter)
            && (Key->modifiers() == Qt::NoModifier || Key->modifiers() == Qt::KeypadModifier)) {
            // Click the validated primary action, even if another button was
            // previously focused. Consume the key to avoid a second default click.
            if (accept_->isEnabled()) accept_->click();
            return true;
        }
    }
    return QDialog::eventFilter(Watched, Event);
}
void DialogShell::accept()
{
    // Enter and direct accept must obey the same validation gate as a mouse click.
    if (accept_->isEnabled()) QDialog::accept();
}

FileInputDialog::FileInputDialog(const FileDialogRequest& Request, QWidget* Parent)
    : DialogShell(Request.title_, Parent)
{
    setObjectName(QStringLiteral("hc.dialog.fileInput"));
    SetSummary(Request.summary_);
    auto* Card = new fm::ui::Card(this);
    auto* Fields = new QVBoxLayout(Card);
    Fields->setContentsMargins(12, 12, 12, 12);
    Fields->setSpacing(8);
    auto* Label = new QLabel(Request.label_, Card);
    Label->setTextFormat(Qt::PlainText);
    Label->setWordWrap(true);
    input_ = new fm::ui::PathEdit(Card);
    input_->setObjectName(QStringLiteral("hc.dialog.input"));
    input_->setHistoryVisible(false);
    // A native folder chooser cannot represent archive or plugin destinations.
    input_->setBrowseVisible(Request.localFolder_);
    input_->setPath(QDir::toNativeSeparators(Request.initialValue_));
    input_->lineEdit()->setAccessibleName(Request.label_);
    input_->lineEdit()->setObjectName(QStringLiteral("hc.dialog.input.editor"));
    Label->setBuddy(input_->lineEdit());
    Fields->addWidget(Label);
    Fields->addWidget(input_);
    BodyLayout()->addWidget(Card);
    BodyLayout()->addStretch();
    connect(input_, &fm::ui::PathEdit::pathChanged, this, [this] { validateInput(); });
    QWidget* Previous = input_->lineEdit();
    for (auto* Button : input_->findChildren<fm::ui::Button*>())
        if (!Button->isHidden()) {
            setTabOrder(Previous, Button);
            Previous = Button;
        }
    setTabOrder(Previous, AcceptButton());
    setTabOrder(AcceptButton(), CancelButton());
    input_->lineEdit()->selectAll();
    SetInitialInput(input_->lineEdit());
    validateInput();
}
QString FileInputDialog::Input() const { return input_->path(); }
void FileInputDialog::validateInput()
{
    const auto Value = Input();
    const bool Valid = !Value.trimmed().isEmpty() && !Value.contains(QChar::Null);
    SetAcceptEnabled(Valid);
    SetMessage(Valid ? QString{} : tr("이름 또는 경로를 입력하세요."));
}
std::optional<QString> FileInputDialog::Prompt(const FileDialogRequest& Request, QWidget* Parent)
{
    FileInputDialog Dialog(Request, Parent);
    if (Dialog.exec() != QDialog::Accepted) return std::nullopt;
    return Dialog.Input();
}

namespace {
QString OperationTitle(const QString& Command)
{
    return Command.endsWith("copy") ? QObject::tr("복사") : Command.endsWith("move") ? QObject::tr("이동")
        : Command.endsWith("rename") ? QObject::tr("이름 변경") : Command.endsWith("delete") ? QObject::tr("삭제") : QObject::tr("새 폴더");
}
bool ValidLeaf(const QString& Name);
QStringList PathParts(const QString& Value)
{
    return QDir::fromNativeSeparators(Value).split('/', Qt::SkipEmptyParts);
}
bool ValidRelativePath(const QString& Value)
{
    if (QDir::isAbsolutePath(Value)) return false;
    const auto Parts = PathParts(Value);
    return !Parts.isEmpty() && std::all_of(Parts.begin(), Parts.end(), [](const QString& Part) { return Part == "." || Part == ".." || ValidLeaf(Part); });
}
bool ValidLeaf(const QString& Name)
{
    static const QRegularExpression Invalid(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
    static const QRegularExpression Reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"), QRegularExpression::CaseInsensitiveOption);
    return !Name.isEmpty() && Name != "." && Name != ".." && !Name.endsWith('.') && !Name.endsWith(' ')
        && !Invalid.match(Name).hasMatch() && !Reserved.match(Name).hasMatch();
}
}
QString ResolveNativeDestination(const QString& Input, const QString& BaseDirectory)
{
    auto Path = QDir::fromNativeSeparators(Input);
    if (Path.trimmed().isEmpty() || Path.contains(QChar::Null)) return {};
    const auto SplitRoot = [](const QString& Value, QString& Root, QString& Rest) {
        static const QRegularExpression Drive("^(?:[A-Za-z]:/|//[?]/[A-Za-z]:/)");
        const auto Match = Drive.match(Value);
        if (Match.hasMatch()) { Root = Match.captured().right(3); Rest = Value.mid(Match.capturedEnd()); return true; }
        if (!Value.startsWith("//")) return false;
        const auto Prefix = Value.startsWith("//?/UNC/", Qt::CaseInsensitive) ? Value.left(8) : QString("//");
        const auto Parts = Value.mid(Prefix.size()).split('/', Qt::SkipEmptyParts);
        if (Parts.size() < 2 || !ValidLeaf(Parts[0]) || !ValidLeaf(Parts[1])) return false;
        // Keep the server fixed while traversing between shares.
        Root = "//" + Parts[0]; Rest = Parts.mid(1).join('/'); return true;
    };
    QString Root, Rest;
    if (!SplitRoot(Path, Root, Rest)) {
        // Reject drive-relative and root-relative inputs: their meaning otherwise
        // depends on global per-drive/process state rather than the captured tab.
        if (Path.startsWith('/') || Path.contains(':')) return {};
        Path = QDir::fromNativeSeparators(BaseDirectory) + '/' + Path;
        if (!SplitRoot(Path, Root, Rest)) return {};
    }
    QStringList Parts;
    for (const auto& Part : Rest.split('/', Qt::SkipEmptyParts)) {
        if (Part == ".") continue;
        if (Part == "..") { if (!Parts.isEmpty()) Parts.removeLast(); continue; }
        if (!ValidLeaf(Part)) return {};
        Parts.append(Part);
    }
    if (Root.startsWith("//") && Parts.isEmpty()) return {};
    return Root + (Root.endsWith('/') || Parts.isEmpty() ? QString() : QString("/")) + Parts.join('/');
}
FileOperationDialog::FileOperationDialog(const FileOperationDialogRequest& Request, QWidget* Parent)
    : DialogShell(OperationTitle(Request.command_), Parent), request_(Request)
{
    setObjectName(QStringLiteral("hc.dialog.fileOperation"));
    resize(640, Request.command_.endsWith("copy") || Request.command_.endsWith("move") ? 760 : 560);
    CancelButton()->setText(tr("취소(&C)"));
    const bool Delete = Request.command_.endsWith("delete");
    const bool Mkdir = Request.command_.endsWith("mkdir");
    const bool Rename = Request.command_.endsWith("rename");
    const bool Copy = Request.command_.endsWith("copy");
    const bool Transfer = Copy || Request.command_.endsWith("move");
    const auto Defaults = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
    if (Copy && Request.source_.startsWith("git://") && !Request.sourceText_.isEmpty()) SetSummary(Request.sourceText_);
    else SetSummary((Mkdir ? tr("위치: ") : Request.manifestSelection_ ? tr("선택 목록 전체 · ")
        : tr("%1개 항목 · ").arg(Request.names_.size())) + (!Request.sourceText_.isEmpty() ? Request.sourceText_
            : Request.nativeSource_ ? QDir::toNativeSeparators(Request.source_) : Request.source_));
    const auto Label = [this](const QString& Text) {
        auto* Item = new QLabel(Text, this);
        Item->setTextFormat(Qt::PlainText); Item->setWordWrap(true);
        BodyLayout()->addWidget(Item); return Item;
    };
    if (!Mkdir) {
        auto* Summary = new fm::ui::FileSummaryList(this);
        QList<fm::ui::FileSummaryList::Item> Items;
        for (qsizetype At = 0; At < Request.names_.size(); ++At) {
            fm::ui::FileSummaryList::Item Item{Request.names_[At], Request.sizes_.value(At)};
            Item.isDir = Request.directories_.value(At);
            Item.icon = Request.icons_.value(At);
            Items.append(Item);
        }
        Summary->setItems(Items); Summary->setMaxVisibleRows(FileOperationSummaryRows);
        Summary->setAccessibleName(Request.names_.join(QStringLiteral(", ")));
        BodyLayout()->addWidget(Summary);
    }
    sourceSummary_ = Label(Request.nativeSource_ ? tr("선택 요약 조회 중…") : tr("공급자의 재귀 용량 요약은 후속 구현 예정입니다."));
    sourceSummary_->setObjectName("hc.operation.summary");
    summarizeSource();
    initialArchive_ = Request.archiveTarget_;
    const bool OnPeer = !Request.computer_.isEmpty();
    if (OnPeer && !Mkdir) sourceSummary_->setText(tr("%1에서 실행합니다. 파일 내용은 내 PC로 오지 않습니다.").arg(Request.computer_));
    if (Delete) {
        auto* Recycle = new QRadioButton(tr("휴지통으로 이동(&R)"), this);
        recycle_ = Recycle; Recycle->setObjectName("hc.operation.recycle");
        Recycle->setChecked(hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["deleteToRecycle"].toBool(hc::defaults::DefaultValue("options/deleteToRecycle").toBool())); Recycle->setEnabled(false);
        Recycle->setToolTip(tr("고정 로컬 볼륨 여부를 확인하고 있습니다."));
        BodyLayout()->addWidget(Recycle);
        auto* Permanent = new QRadioButton(tr("영구 삭제(&P)"), this);
        Permanent->setObjectName(QStringLiteral("hc.operation.permanent")); Permanent->setChecked(!Recycle->isChecked());
        BodyLayout()->addWidget(Permanent);
        readonly_ = new fm::ui::WrapCheckBox(tr("읽기 전용 파일도 묻지 않고 삭제(&O)"), this);
        readonly_->setObjectName("hc.operation.readonly"); BodyLayout()->addWidget(readonly_);
        readonly_->setEnabled(Request.nativeSource_ || OnPeer);
        AcceptButton()->setText(tr("삭제 방식 선택"));
        SetAcceptEnabled(false);
        SetMessage(tr("영구 삭제를 선택하면 복원할 수 없습니다. 휴지통으로 자동 대체하지 않습니다."));
        const auto Update = [this, Permanent, OnPeer] {
            const bool PermanentDelete = Permanent->isChecked();
            SetAcceptEnabled(PermanentDelete || (recycle_->isChecked() && recycle_->isEnabled()));
            SetTitle(PermanentDelete ? tr("영구 삭제") : tr("삭제"));
            AcceptButton()->setText(PermanentDelete ? tr("영구 삭제(&D)") : tr("휴지통으로(&D)"));
            AcceptButton()->setRole(PermanentDelete ? fm::ui::Button::Danger : fm::ui::Button::Primary);
            SetMessage(PermanentDelete ? tr("선택한 항목과 하위 항목을 영구 삭제합니다. 복원할 수 없습니다.")
                : OnPeer && recycle_->isEnabled() ? tr("%1의 휴지통으로 이동합니다. 그 PC에서 복원할 수 있습니다. 실패해도 영구 삭제로 전환하지 않습니다.").arg(request_.computer_)
                : recycle_->isEnabled() ? tr("Windows 휴지통에서 복원할 수 있습니다. 실패해도 영구 삭제로 전환하지 않습니다.") : tr("이 위치에서는 휴지통을 지원하지 않습니다. 영구 삭제는 직접 선택해야 합니다."), PermanentDelete);
        };
        connect(Permanent, &QRadioButton::toggled, this, Update);
        connect(Recycle, &QRadioButton::toggled, this, Update);
        if (OnPeer) {
            // 그 드라이브가 휴지통을 쓰는지는 실행할 때 그 PC가 확인한다.
            Recycle->setEnabled(true);
            Recycle->setToolTip(tr("%1의 고정 드라이브에서 지원합니다. 실행 시 그 PC가 확인합니다.").arg(Request.computer_));
            Update();
            BodyLayout()->addStretch(); arrangeCompactOperation(); AcceptButton()->setFocus(Qt::OtherFocusReason);
            return;
        }
        auto* Eligibility = new QFutureWatcher<bool>(this);
        connect(Eligibility, &QFutureWatcher<bool>::finished, this, [this, Eligibility, Update] {
            recycle_->setEnabled(Eligibility->result());
            recycle_->setToolTip(tr("고정 로컬 볼륨에서만 지원합니다. 실행 시 다시 확인합니다."));
            Update(); Eligibility->deleteLater();
        });
        Eligibility->setFuture(QtConcurrent::run([Path = Request.source_, Native = Request.nativeSource_] {
            wchar_t Root[MAX_PATH]{};
            return Native && !Path.startsWith("\\\\") && GetVolumePathNameW(QDir::toNativeSeparators(Path).toStdWString().c_str(), Root, MAX_PATH) && GetDriveTypeW(Root) == DRIVE_FIXED;
        }));
        BodyLayout()->addStretch();
        arrangeCompactOperation();
        AcceptButton()->setFocus(Qt::OtherFocusReason);
        return;
    }
    auto* InputLabel = Label(Mkdir ? tr("폴더 이름(&N)") : Rename ? tr("새 이름(&N)") : tr("대상 폴더(&D)"));
    input_ = new fm::ui::PathEdit(this);
    input_->lineEdit()->setObjectName(QStringLiteral("hc.operation.editor"));
    input_->lineEdit()->setAccessibleName(InputLabel->text()); InputLabel->setBuddy(input_->lineEdit());
    input_->setBrowseVisible(Request.nativeDestination_ && !Mkdir && !Rename);
    if (Request.resolve_.path_) connect(input_, &fm::ui::PathEdit::browseRequested, this, [this] {
        const auto At = Destination();
        const auto Path = QFileDialog::getExistingDirectory(this, tr("폴더 찾아보기"), At.id_.isEmpty() ? At.path_ : QDir::homePath());
        if (!Path.isEmpty()) input_->setPath(QDir::toNativeSeparators(Path + (Path.endsWith('/') ? QString{} : "/")));
    });
    input_->setHistoryVisible(!Mkdir && !Rename && Request.nativeDestination_);
    auto Known = Request.nativeDestination_ ? Request.panels_ + RecentTargets(Request.providerKey_) : QStringList{};
    Known.removeDuplicates();
    input_->setHistory(Known);
    input_->setPath(Request.nativeDestination_ ? QDir::toNativeSeparators(Request.initialValue_) : Request.initialValue_);
    BodyLayout()->addWidget(input_);
    preview_ = new hc::qt::ElidedLabel(this); BodyLayout()->addWidget(preview_);
    preview_->setObjectName(QStringLiteral("hc.operation.preview"));
    if (!Mkdir && !Rename) {
        Label(tr("최근 대상 — 이 공급자에서 사용한 경로 · Alt+1~3"));
        auto* Recent = new fm::ui::RecentTargetsBar(this);
        Recent->setTargets(Request.nativeDestination_ ? RecentTargets(Request.providerKey_).mid(0, 3) : QStringList{});
        BodyLayout()->addWidget(Recent);
        connect(Recent, &fm::ui::RecentTargetsBar::targetActivated, this, [this](int, const QString& Path) { input_->setPath(QDir::toNativeSeparators(Path)); });
        targetMode_ = new QComboBox(this); targetMode_->setObjectName("hc.operation.targetMode");
        targetMode_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); targetMode_->setMinimumContentsLength(12);
        targetMode_->setAccessibleName(tr("대상 경로 해석 방식"));
        targetMode_->addItem(tr("자동"), "auto"); targetMode_->addItem(tr("폴더로"), "folder"); targetMode_->addItem(tr("새 이름으로"), "name");
        targetMode_->setEnabled(Request.nativeDestination_ || OnPeer);
        if (!Request.nativeDestination_) targetMode_->setCurrentIndex(1);
        // 대상이 폴더인지 미리 확인하지 않으므로 다른 PC에서는 직접 고른다.
        if (OnPeer && !Request.resolve_.path_) qobject_cast<QStandardItemModel*>(targetMode_->model())->item(0)->setEnabled(false);
        if (Request.names_.size() != 1 || Request.manifestSelection_)
            qobject_cast<QStandardItemModel*>(targetMode_->model())->item(2)->setEnabled(false);
        targetMode_->setToolTip(tr("자동: 기존 폴더 안으로 복사하며, 파일 하나의 없는 대상은 새 이름으로 해석합니다. 끝이 \\ 또는 /이면 항상 폴더이며 없으면 만듭니다."));
        BodyLayout()->addWidget(targetMode_);
        connect(targetMode_, &QComboBox::currentIndexChanged, this, [this] { validateInput(); });
        auto* Fields = new fm::ui::WrapLayout;
        auto* ConflictGroup = new QWidget(this); auto* ConflictFields = new QVBoxLayout(ConflictGroup);
        ConflictFields->setContentsMargins(0, 0, 0, 0);
        auto* FilterGroup = new QWidget(this); auto* FilterFields = new QVBoxLayout(FilterGroup);
        FilterFields->setContentsMargins(0, 0, 0, 0);
        auto* ConflictLabel = new QLabel(tr("파일이 이미 있을 때(&E)"), this);
        conflict_ = new QComboBox(this); conflict_->setObjectName(QStringLiteral("hc.operation.conflict"));
        conflict_->setAccessibleName(tr("파일이 이미 있을 때"));
        conflict_->addItem(tr("매번 묻기"), QStringLiteral("ask"));
        conflict_->addItem(tr("덮어쓰기"), QStringLiteral("replace"));
        conflict_->addItem(tr("건너뛰기"), QStringLiteral("skip"));
        ConflictLabel->setBuddy(conflict_);
        ConflictFields->addWidget(ConflictLabel); ConflictFields->addWidget(conflict_); Fields->addWidget(ConflictGroup);
        auto* FilterLabel = new QLabel(tr("포함할 파일(&F)"), this);
        auto* Filter = new QLineEdit(Request.CopyEngine() ? Defaults["copyPattern"].toString(hc::defaults::DefaultValue("options/copyPattern").toString()) : "*", this); filter_ = Filter;
        Filter->setObjectName("hc.operation.filter"); Filter->setAccessibleName(tr("포함할 파일")); Filter->setEnabled(Request.CopyEngine());
        Filter->setToolTip(tr("파일명에 *와 ?를 사용합니다. 여러 패턴은 ;로 구분합니다. 폴더는 모두 탐색하며 빈 폴더도 포함합니다."));
        connect(Filter, &QLineEdit::textChanged, this, [this] { validateInput(); });
        FilterLabel->setBuddy(Filter); FilterFields->addWidget(FilterLabel); FilterFields->addWidget(Filter); Fields->addWidget(FilterGroup);
        BodyLayout()->addLayout(Fields);
    }
    if (Transfer) {
        Label(tr("복사 옵션"));
        auto* Options = new fm::ui::WrapLayout;
        const QStringList Names{tr("파일 속성 및 수정 시각 유지(&A)"), tr("SHA-256으로 검증(&V)"),
            tr("파일 접근 권한(DACL) 복사(&N)"), tr("파일 대체 데이터 스트림(ADS) 복사(&S)"), tr("심볼릭 링크는 링크로(&L)"), tr("빈 폴더도 복사(&M)")};
        const QStringList Keys{"copyMetadata", "copyVerify", "copyAcl", "copyStreams"};
        const QStringList Objects{"metadata", "verify", "acl", "streams"};
        for (int I = 0; I < Names.size(); ++I) {
            auto* Check = new fm::ui::WrapCheckBox(Names[I], this);
            const bool Supported = Request.CopyOption(I, Request.nativeDestination_, OnPeer);
            Check->setEnabled(Supported);
            Check->setChecked(I == 5 || (Supported && Defaults[Keys[I]].toBool(I == 0)));
            if (I < 4) { Check->setObjectName("hc.operation." + Objects[I]);
                if (I == 0) metadata_ = Check; else if (I == 1) verify_ = Check; else if (I == 2) acl_ = Check; else streams_ = Check; }
            Check->setToolTip(I == 4 ? tr("TODO: 링크 보존과 링크 대상 복사 정책은 미지원입니다. 링크가 있으면 실행 시 오류로 표시합니다.")
                : I == 5 ? tr("폴더는 필터와 무관하게 탐색하며 빈 폴더도 포함합니다.")
                : Supported ? tr("실행 시 파일 시스템·권한을 다시 확인합니다. 실패하면 기존 대상과 원본을 보존합니다. DACL·ADS는 파일에 적용합니다.")
                : tr("이 공급자 조합에서는 사용할 수 없습니다. 저장한 기본값은 유지됩니다."));
            Options->addWidget(Check);
        }
        BodyLayout()->addLayout(Options);
        auto* Rate = new QHBoxLayout; auto* RateLabel = new QLabel(tr("전송 속도 제한(&T)"), this);
        speed_ = new QSpinBox(this); speed_->setObjectName("hc.operation.speed"); speed_->setRange(0, 1048576); speed_->setSuffix(" MiB/s"); speed_->setSpecialValueText(tr("제한 없음"));
        speed_->setValue(Request.CopyEngine() ? Defaults["copySpeedMiB"].toInt(hc::defaults::DefaultValue("options/copySpeedMiB").toInt()) : 0); speed_->setEnabled(Request.CopyEngine() && !OnPeer); RateLabel->setBuddy(speed_);
        if (OnPeer) { speed_->setValue(0); speed_->setToolTip(tr("다른 PC 안에서 실행하는 작업에는 속도 제한을 쓰지 않습니다.")); }
        Rate->addWidget(RateLabel); Rate->addWidget(speed_); Rate->addStretch(); BodyLayout()->addLayout(Rate);
        auto* Completion = Label({}); Completion->setObjectName("hc.operation.completion");
        const auto UpdateCompletion = [this, Completion] {
            Completion->setText(!CopyEngine() ? tr("이 압축 공급자는 필터·속도 제한·추가 복사 옵션을 지원하지 않습니다.")
                : (VerifyCopy() ? tr("SHA-256 검증을 통과하면 대상 파일 저장을 완료합니다.")
                    : tr("해시 검증 없이 대상 파일 저장을 완료합니다."))
                    + tr(" 제외된 파일이 있는 이동은 원본 폴더를 남깁니다. 폴더 권한·링크 보존은 지원하지 않습니다."));
        };
        connect(verify_, &QCheckBox::toggled, this, UpdateCompletion);
        UpdateCompletion();
    }
    if (Transfer) {
        AddBackgroundButton("hc.operation.background", [this] {
            background_ = true;
            accept();
        });
    }
    if (Mkdir) {
        Label(tr("만들어질 폴더"));
        plan_ = new fm::ui::FolderPlanView(this); BodyLayout()->addWidget(plan_);
        openCreated_ = new fm::ui::WrapCheckBox(tr("만든 후 마지막 폴더로 이동(&G)"), this);
        openCreated_->setObjectName("hc.operation.openCreated"); openCreated_->setEnabled(Request.nativeDestination_); BodyLayout()->addWidget(openCreated_);
        Label(tr("경로 구분자로 중첩 폴더를 만듭니다. 실패·취소 전에 만들어진 중간 폴더는 유지됩니다."));
    } else if (!Copy) {
        if (Rename) {
            extension_ = new fm::ui::WrapCheckBox(tr("확장자 변경 허용(&X)"), this); BodyLayout()->addWidget(extension_);
            connect(extension_, &QCheckBox::toggled, this, [this] { validateInput(); });
        }

        Label(Rename ? tr("새 이름 또는 상대 경로를 입력합니다. 다른 폴더로의 변경은 이동 작업으로 처리합니다.")
            : tr("선택 항목을 대상 폴더로 이동합니다. 볼륨 간 이동은 복사 후 원본 제거로 처리될 수 있습니다."));
    }
    if (!Mkdir) {
        parents_ = new fm::ui::WrapCheckBox(tr("대상 폴더가 없으면 만들기(&K)"), this);
        parents_->setObjectName("hc.operation.parents"); parents_->setEnabled(Request.nativeDestination_ || OnPeer); BodyLayout()->addWidget(parents_);
        parents_->setToolTip(tr("끝이 \\ 또는 /인 경로, 폴더로 지정한 대상, 자동 모드의 여러 항목 대상은 필요한 폴더를 만듭니다. 이 옵션은 새 이름으로 지정한 파일의 상위 폴더도 만듭니다."));
    }
    // 평면 보기에서 여러 폴더의 항목을 복사 · 이동할 때만: 기준 폴더 아래의 폴더 구조를 대상에 유지하거나 한 폴더로 모은다.
    if (!Mkdir && !Rename && Request.flatFolders_ > 0) {
        auto* Structure = new QWidget(this); auto* Row = new QHBoxLayout(Structure); Row->setContentsMargins(0, 0, 0, 0);
        keepStructure_ = new QRadioButton(tr("폴더 구조 유지(&S)"), Structure); keepStructure_->setObjectName("hc.operation.keepStructure");
        auto* Gather = new QRadioButton(tr("한 폴더로 모으기(&J)"), Structure); Gather->setObjectName("hc.operation.gather");
        keepStructure_->setChecked(true); Row->addWidget(keepStructure_); Row->addWidget(Gather); Row->addStretch();
        keepStructure_->setToolTip(tr("평면 보기 기준 폴더에 대한 상대 폴더(%1개)를 대상 아래에 만들고 그 안에 둡니다.").arg(Request.flatFolders_));
        Gather->setToolTip(tr("모든 항목을 대상 폴더 바로 아래에 둡니다. 이름이 같으면 충돌 처리 방식을 따릅니다."));
        BodyLayout()->addWidget(Structure);
    }
    targetSummary_ = Mkdir ? Label({}) : new hc::qt::ElidedLabel(this);
    if (!Mkdir) BodyLayout()->addWidget(targetSummary_);
    targetSummary_->setText(Request.nativeDestination_ ? tr("대상 볼륨 조회 중…") : OnPeer ? tr("여유 공간과 권한은 실행할 때 %1에서 확인합니다.").arg(Request.computer_) : tr("공급자 대상은 실행 시 검사합니다."));
    targetSummary_->setObjectName("hc.operation.targetSummary");
    targetWatcher_ = new QFutureWatcher<QJsonObject>(this);
    probeTimer_ = new QTimer(this); probeTimer_->setSingleShot(true); probeTimer_->setInterval(150);
    connect(probeTimer_, &QTimer::timeout, this, [this] { probeTarget(); });
    connect(targetWatcher_, &QFutureWatcher<QJsonObject>::finished, this, [this] {
        const auto Result = targetWatcher_->result();
        if (Result["generation"].toVariant().toULongLong() != generation_ || Result["target"].toString() != ResolvedTarget()) {
            if (inspectedTarget_ != ResolvedTarget() || !targetMode_) probeTarget();
            return;
        }
        targetSummary_->setText(request_.command_.endsWith("mkdir") ? Result["text"].toString() : Result["compactText"].toString());
        if (!request_.command_.endsWith("mkdir")) targetSummary_->setToolTip(Result["text"].toString());
        targetSummary_->setProperty("target", Result["target"].toString());
        if (targetMode_) {
            inspectedTarget_ = Result["target"].toString(); targetKind_ = Result["kind"].toString(); sourceDirectory_ = Result["sourceDirectory"].toBool();
            driveProbe_ = {Result["drive"].toString(), Result["drives"].toString()};
            validateInput(false);
        }
        if (plan_) {
            QList<fm::ui::FolderPlanView::Node> Nodes{{request_.source_, fm::ui::FolderPlanView::Node::Current}};
            for (const auto& Part : Result["plan"].toArray()) {
                const auto Node = Part.toObject();
                Nodes.append({Node["name"].toString(), Node["state"].toInt() == 0 ? fm::ui::FolderPlanView::Node::Existing : Node["state"].toInt() == 1 ? fm::ui::FolderPlanView::Node::New : fm::ui::FolderPlanView::Node::Invalid});
            }
            plan_->setPlan(Nodes);
        }
    });
    AcceptButton()->setText(Copy ? tr("복사(&O)") : Mkdir ? tr("만들기(&O)") : tr("확인(&O)"));
    BodyLayout()->addStretch();
    connect(input_, &fm::ui::PathEdit::pathChanged, this, [this] {
        if (!settingFolder_ && verifyFolder_) {
            // 직접 고친 경로가 패널보다 우선한다. 이전 확인 결과도 쓰지 않는다.
            ++folderRevision_;
            targetWorkspace_.clear();
            targetPanel_.clear();
            targetLocation_.clear();
            remoteFolder_ = checkingFolder_ = false;
            verifyFolder_ = {};
            setCopyOptions(initialArchive_, request_.nativeDestination_, !request_.computer_.isEmpty());
            if (targetMode_) targetMode_->setEnabled(true);
            if (clearPanel_) std::exchange(clearPanel_, {})();
        }
        inspectedTarget_.clear(); targetKind_.clear(); validateInput();
    });
    input_->lineEdit()->selectAll();
    if (Rename) {
        hc::ui::SelectRenameText(input_->lineEdit(), hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["renameSelectExtension"].toBool(hc::defaults::DefaultValue("options/renameSelectExtension").toBool()));
    }
    SetInitialInput(input_->lineEdit());
    if (Request.nativeDestination_ && Request.computer_.isEmpty())
        InstallNativePathCompletion(input_->lineEdit(), Request.relativeBase_.isEmpty() ? Request.source_ : Request.relativeBase_,
            !Mkdir && (Rename || (!Request.manifestSelection_ && Request.names_.size() == 1)));
    validateInput();
    if (!Mkdir) { arrangeCompactOperation(); validateInput(); }
}
void FileOperationDialog::arrangeCompactOperation()
{
    const bool Delete = request_.command_.endsWith("delete");
    const bool Rename = request_.command_.endsWith("rename");
    auto* Files = findChild<fm::ui::FileSummaryList*>();
    auto* Completion = findChild<QLabel*>("hc.operation.completion");
    EnableCompactLayout(Rename ? 680 : 720);
    ResetBody();
    const auto Add = [this](QWidget* Widget) { BodyLayout()->addWidget(Widget); Widget->show(); };
    if (Files && !Rename) { Files->setMaxVisibleRows(Delete ? 3 : 2); Add(Files); }
    const bool GitCopy = request_.command_.endsWith("copy") && request_.source_.startsWith("git://");
    if (GitCopy) SetTitle(tr("복사"));
    if (!Rename && !GitCopy) Add(sourceSummary_);
    if (!request_.note_.isEmpty()) {
        auto* Note = new QLabel(request_.note_, this); Note->setObjectName("hc.operation.note");
        Note->setTextFormat(Qt::PlainText); Note->setWordWrap(true); Add(Note);
    }
    if (Delete) {
        auto* Row = new QHBoxLayout;
        Row->addWidget(recycle_); recycle_->show();
        auto* Permanent = findChild<QRadioButton*>("hc.operation.permanent"); Row->addWidget(Permanent); Permanent->show(); Row->addStretch();
        BodyLayout()->addLayout(Row); Add(readonly_); BodyLayout()->addStretch(); FitToContents(); return;
    }
    QWidget* Picker = nullptr;
    if (request_.targetPicker_) {
        Picker = request_.targetPicker_(this);
        if (Picker) {
            Add(Picker);
            QWidget::setTabOrder(Picker->focusProxy(), input_->lineEdit());
        }
    }
    auto* Caption = new QLabel(Rename ? tr("새 이름(&N)") : tr("대상 경로(&D)"), this); Caption->setBuddy(input_->lineEdit());
    // Label column + field column (Paper Fluent board): path, its resolution hint, then the conflict policy.
    auto* PathGrid = new QGridLayout; PathGrid->setHorizontalSpacing(12); PathGrid->setVerticalSpacing(6); PathGrid->setColumnStretch(1, 1);
    Caption->setMinimumWidth(96);
    PathGrid->addWidget(Caption, 0, 0, Qt::AlignLeft | Qt::AlignVCenter); PathGrid->addWidget(input_, 0, 1); input_->show();
    if (targetMode_) { PathGrid->addWidget(targetMode_, 0, 2); targetMode_->show(); }
    PathGrid->addWidget(preview_, 1, 1, 1, 2); preview_->show();
    BodyLayout()->addLayout(PathGrid);
    if (GitCopy) targetSummary_->setProperty("hc.git.volume", true);
    StyleSummaryBand(targetSummary_);
    if (Rename) {
        Add(extension_); Add(parents_); Add(targetSummary_);
        auto* Hint = new QLabel(tr("이름만 바꾸면 현재 폴더에 유지됩니다. 경로를 입력하면 이동 위치를 표시합니다."), this);
        Hint->setWordWrap(true); Hint->setTextFormat(Qt::PlainText); Add(Hint);
        AcceptButton()->setText(tr("이름 변경(&O)")); BodyLayout()->addStretch(); FitToContents(); return;
    }
    auto* PolicyLabel = new QLabel(tr("같은 이름이 있으면(&E)"), this); PolicyLabel->setBuddy(conflict_);
    PathGrid->addWidget(PolicyLabel, 2, 0, Qt::AlignLeft | Qt::AlignVCenter); PathGrid->addWidget(conflict_, 2, 1, 1, targetMode_ ? 2 : 1); conflict_->show();
    // 대상 패널 줄의 입력칸과 같은 자리에서 시작한다. 번역한 이름표가 더 길면 함께 넓힌다.
    if (auto* Label = Picker ? Picker->findChild<QLabel*>() : nullptr) {
        const int Column = qMax(Label->minimumWidth(), qMax(Caption->sizeHint().width(), PolicyLabel->sizeHint().width()));
        Label->setFixedWidth(Column);
        PathGrid->setColumnMinimumWidth(0, Column);
        PathGrid->setHorizontalSpacing(Picker->layout()->spacing());
    }
    if (GitCopy) {
        const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["git"].toObject();
        auto* Date = new QComboBox(this);
        Date->setObjectName("hc.git.date");
        Date->addItem(tr("파일을 마지막으로 바꾼 커밋의 날짜"), "last");
        Date->addItem(tr("열어 둔 커밋의 날짜"), "commit");
        Date->addItem(tr("꺼낸 시각"), "now");
        Date->setCurrentIndex(qMax(0, Date->findData(Options["extractDate"].toString())));
        auto* Label = new QLabel(tr("파일 날짜(&T)"), this);
        Label->setBuddy(Date);
        PathGrid->addWidget(Label, 3, 0, Qt::AlignLeft | Qt::AlignVCenter);
        PathGrid->addWidget(Date, 3, 1, 1, targetMode_ ? 2 : 1);
        auto* Raw = new QRadioButton(tr("커밋에 저장된 내용 그대로(&B)"), this);
        auto* Filtered = new QRadioButton(tr("작업 폴더에 꺼낼 때처럼 변환(&W)"), this);
        Filtered->setObjectName("hc.git.filtered");
        auto* Group = new QButtonGroup(this);
        Group->addButton(Raw);
        Group->addButton(Filtered);
        (Options["extractContent"] == "filtered" ? Filtered : Raw)->setChecked(true);
        auto* Choice = new QVBoxLayout;
        Choice->setSpacing(6);
        Choice->addWidget(Raw);
        Choice->addWidget(Filtered);
        // 실제 줄 끝은 파일마다 .gitattributes에 따라 달라질 수 있다.
        auto* Notice = fm::ui::labelTone(new QLabel(tr("줄 끝과 .gitattributes 필터를 적용합니다. LFS 파일은 실제 내용을 내려받아야 합니다."), this), fm::style::Token::Fg2);
        Notice->setContentsMargins(24, 0, 0, 0);
        Notice->setFont(fm::style::pixelFont(font(), 12));
        Notice->setWordWrap(true);
        Choice->addWidget(Notice);
        BodyLayout()->addLayout(Choice);
        if (keepStructure_) {
            keepStructure_->setToolTip(tr("저장소 기준의 상대 폴더를 대상 아래에 만들고 그 안에 둡니다."));
            if (auto* Gather = findChild<QRadioButton*>("hc.operation.gather"))
                Gather->setToolTip(tr("파일을 한 폴더에 둡니다. 같은 이름이 둘 이상이면 복사할 수 없습니다."));
            Add(keepStructure_->parentWidget());
        }
        targetSummary_->setFont(fm::style::pixelFont(font(), 12));
    }
    Add(targetSummary_);
    for (const auto& Recent : findChildren<fm::ui::RecentTargetsBar*>()) Recent->hide();
    const auto Targets = RecentTargets(request_.providerKey_).mid(0, 3);
    for (int Index = 0; request_.nativeDestination_ && Index < Targets.size(); ++Index) {
        auto* Shortcut = new QShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("indexedChoice", Index)), this);
        connect(Shortcut, &QShortcut::activated, this, [this, Target = Targets[Index]] { input_->setPath(QDir::toNativeSeparators(Target)); });
    }
    advancedToggle_ = new fm::ui::Button(tr("고급 옵션(&G) ▾"), this); advancedToggle_->setObjectName("hc.operation.advanced"); advancedToggle_->setAutoDefault(false);
    optionSummary_ = new hc::qt::ElidedLabel(this); optionSummary_->setObjectName("hc.operation.optionSummary");
    auto* SummaryRow = new QHBoxLayout; SummaryRow->addWidget(advancedToggle_); SummaryRow->addWidget(optionSummary_, 1); BodyLayout()->addLayout(SummaryRow);
    advanced_ = new QWidget(this); advanced_->setObjectName("hc.operation.advancedBody"); auto* AdvancedLayout = new QVBoxLayout(advanced_); AdvancedLayout->setContentsMargins(0,0,0,0);
    advancedTabs_ = new QTabWidget(advanced_); advancedTabs_->setObjectName("hc.operation.advancedTabs"); AdvancedLayout->addWidget(advancedTabs_);
    auto* Selection = new QWidget; auto* Form = new QFormLayout(Selection); Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    Form->addRow(tr("포함할 파일(&F)"), filter_); filter_->show(); Form->addRow(tr("속도 제한(&T)"), speed_); speed_->show(); Form->addRow(parents_); parents_->show();
    auto* Preservation = new QWidget; auto* Grid = new QGridLayout(Preservation);
    const std::array<QCheckBox*,4> Checks{metadata_, verify_, acl_, streams_};
    const QStringList Texts{tr("속성·수정 시각 유지(&A)"), tr("SHA-256 검증(&V)"), tr("파일 권한(DACL) 복사(&N)"), tr("파일 스트림(ADS) 복사(&S)")};
    for (int Index=0; Index<4; ++Index) { Checks[Index]->setText(Texts[Index]); Grid->addWidget(Checks[Index],Index/2,Index%2); Checks[Index]->show(); }
    Grid->addWidget(Completion, 2, 0, 1, 2); Completion->show();
    auto* Scope = new QLabel(tr("권한·스트림은 파일에 적용합니다. 사용할 수 없는 항목은 현재 원본·대상 조합에서 지원하지 않습니다. 빈 폴더는 포함합니다."), Preservation);
    Scope->setWordWrap(true); Grid->addWidget(Scope,3,0,1,2);
    advancedTabs_->addTab(Selection,tr("파일 선택·속도")); advancedTabs_->addTab(Preservation,tr("보존·검증"));
    BodyLayout()->addWidget(advanced_); advanced_->hide(); BodyLayout()->addStretch();
    for (auto* Check : Checks) connect(Check, &QCheckBox::toggled, this, [this] { updateOptionSummary(); });
    connect(parents_, &QCheckBox::toggled, this, [this] { updateOptionSummary(); });
    connect(filter_, &QLineEdit::textChanged, this, [this] { updateOptionSummary(); });
    connect(speed_, &QSpinBox::valueChanged, this, [this] { updateOptionSummary(); });
    connect(advancedToggle_, &QPushButton::clicked, this, [this] { toggleAdvancedOptions(); });
    AcceptButton()->setText(request_.command_.endsWith("copy") ? tr("복사(&O)") : tr("이동(&O)"));
    updateOptionSummary(); FitToContents();
}
void FileOperationDialog::updateOptionSummary()
{
    if (!optionSummary_) return;
    if (verifyFolder_ && !CopyEngine()) {
        optionSummary_->setText(tr("압축 파일에는 고급 복사 옵션을 사용하지 않습니다."));
        optionSummary_->setToolTip(optionSummary_->text());
        return;
    }
    QStringList Values;
    Values.append(PreserveMetadata() ? tr("속성·시각 유지") : tr("속성 유지 안 함"));
    if (VerifyCopy()) Values.append(tr("SHA-256 검증")); if (CopyAcl()) Values.append("DACL"); if (CopyStreams()) Values.append("ADS");
    if (CreateParents()) Values.append(tr("대상 폴더 생성"));
    Values.append(IncludePattern() == "*" ? tr("전체 파일") : IncludePattern());
    Values.append(SpeedLimit() ? tr("%1 MiB/s").arg(speed_->value()) : tr("속도 제한 없음"));
    optionSummary_->setText(Values.join(tr(" · "))); optionSummary_->setToolTip(optionSummary_->text());
}
void FileOperationDialog::toggleAdvancedOptions()
{
    if (!advanced_->isHidden()) { advanced_->hide(); advancedToggle_->setText(tr("고급 옵션(&G) ▾")); FitToContents(); return; }
    const int Limit = std::min(maximumHeight(), screen()->availableGeometry().height() - 80);
    if (height() + advancedTabs_->sizeHint().height() + 20 <= Limit) {
        advanced_->show(); advancedToggle_->setText(tr("고급 옵션 접기(&G) ▴")); FitToContents(); return;
    }
    // The same controls are borrowed by a short editor when the monitor cannot
    // fit the expanded view. Cancel restores the complete draft, never a job.
    const std::array<QCheckBox*,5> Checks{metadata_,verify_,acl_,streams_,parents_};
    std::array<bool,5> Before{}; for (int I=0; I<5; ++I) Before[I]=Checks[I]->isChecked();
    const auto Pattern=filter_->text(); const int Speed=speed_->value();
    QDialog Editor(this); Editor.setObjectName("hc.operation.advancedDialog"); Editor.setWindowTitle(tr("고급 복사·이동 옵션"));
    auto* Layout=new QVBoxLayout(&Editor); auto* Scroll=new QScrollArea(&Editor); Scroll->setWidgetResizable(true); Scroll->setFrameShape(QFrame::NoFrame);
    Scroll->setWidget(advancedTabs_); Layout->addWidget(Scroll);
    auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&Editor); Layout->addWidget(Buttons);
    connect(Buttons,&QDialogButtonBox::accepted,&Editor,&QDialog::accept); connect(Buttons,&QDialogButtonBox::rejected,&Editor,&QDialog::reject);
    hc::ui::ApplyDialogFrame(&Editor, Buttons, {{}, tr("화면에 다 들어가지 않는 고급 옵션을 따로 엽니다. 취소하면 이전 값으로 돌아갑니다."), fm::ui::glyph::Copy});
    Editor.resize(width(), std::min(advancedTabs_->sizeHint().height()+160, Limit));
    const bool Accepted=Editor.exec()==QDialog::Accepted;
    Scroll->takeWidget(); qobject_cast<QVBoxLayout*>(advanced_->layout())->addWidget(advancedTabs_);
    advancedTabs_->show();
    if (!Accepted) { for(int I=0;I<5;++I) Checks[I]->setChecked(Before[I]); filter_->setText(Pattern); speed_->setValue(Speed); }
    updateOptionSummary(); validateInput(); FitToContents();
}
QString FileOperationDialog::Input() const { return input_ ? input_->path() : QString{}; }
QString FileOperationDialog::Conflict() const { return conflict_ ? conflict_->currentData().toString() : QStringLiteral("ask"); }

FileOperationDialog::~FileOperationDialog() { stop_.request_stop(); }
bool FileOperationDialog::TargetIsName() const
{
    if (verifyFolder_) return false;
    if (!targetMode_ || (!request_.nativeDestination_ && request_.computer_.isEmpty()) || request_.manifestSelection_ || request_.names_.size() != 1) return false;
    const auto Path = QDir::fromNativeSeparators(Input());
    if (Path.endsWith('/')) return false;
    const auto Mode = targetMode_->currentData().toString();
    return Mode == "name" || (Mode == "auto" && inspectedTarget_ == ResolvedTarget() && (targetKind_ == "file" || targetKind_ == "missing"));
}
bool FileOperationDialog::PreserveMetadata() const { return metadata_ && metadata_->isEnabled() && metadata_->isChecked(); }
bool FileOperationDialog::VerifyCopy() const { return verify_ && verify_->isEnabled() && verify_->isChecked(); }
bool FileOperationDialog::CopyAcl() const { return acl_ && acl_->isEnabled() && acl_->isChecked(); }
bool FileOperationDialog::CopyStreams() const { return streams_ && streams_->isEnabled() && streams_->isChecked(); }
QString FileOperationDialog::IncludePattern() const { return filter_ && filter_->isEnabled() ? filter_->text().trimmed() : "*"; }
quint64 FileOperationDialog::SpeedLimit() const { return speed_ && speed_->isEnabled() ? quint64(speed_->value()) * 1024 * 1024 : 0; }
bool FileOperationDialog::CreateParents() const
{
    if (verifyFolder_) return false;
    if (!request_.nativeDestination_) return !request_.computer_.isEmpty() && parents_ && parents_->isChecked();
    if (request_.command_.endsWith("mkdir") || (parents_ && parents_->isChecked())) return true;
    if (!targetMode_ || TargetIsName()) return false;
    return QDir::fromNativeSeparators(Input()).endsWith('/') || targetMode_->currentData() == "folder"
        || (targetMode_->currentData() == "auto" && (request_.manifestSelection_ || request_.names_.size() != 1));
}
bool FileOperationDialog::OpenCreatedFolder() const { return openCreated_ && openCreated_->isEnabled() && openCreated_->isChecked(); }
bool FileOperationDialog::KeepStructure() const { return keepStructure_ && keepStructure_->isChecked(); }
bool FileOperationDialog::Recycle() const { return recycle_ && recycle_->isEnabled() && recycle_->isChecked(); }
bool FileOperationDialog::AllowReadOnly() const { return readonly_ && readonly_->isEnabled() && readonly_->isChecked(); }
remote::panel::PcDestination FileOperationDialog::Destination() const
{
    const auto Value = QDir::fromNativeSeparators(Input());
    const auto Path = request_.nativeDestination_
        ? ResolveNativeDestination(Value, request_.relativeBase_.isEmpty() ? request_.source_ : request_.relativeBase_) : Value;
    return request_.resolve_.path_ ? request_.resolve_.path_(Value, Path) : remote::panel::PcDestination{{}, {}, Path};
}
QString FileOperationDialog::ResolvedTarget() const
{
    const auto At = Destination();
    return request_.nativeDestination_ ? QDir::toNativeSeparators(At.Text()) : At.path_;
}
QStringList FileOperationDialog::RecentTargets(const QString& Provider)
{
    QStringList Targets;
    const auto Values = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["recentOperationTargets"].toObject()[Provider].toArray();
    for (const auto& Value : Values) if (Value.isString() && !Value.toString().isEmpty() && !Targets.contains(Value.toString()) && Targets.size() < 10) Targets.append(Value.toString());
    return Targets;
}
bool FileOperationDialog::RememberTarget(const QString& Provider, const QString& Target)
{
    if (Provider.isEmpty() || Target.isEmpty()) return false;
    auto& Settings = hc::settings::AppSettings();
    if (Settings.Editing()) return false;
    auto Targets = RecentTargets(Provider); Targets.removeAll(Target); Targets.prepend(Target);
    while (Targets.size() > 10) Targets.removeLast();
    auto Options = Settings.Read(hc::settings::Section::Options).toObject();
    auto History = Options["recentOperationTargets"].toObject(); History[Provider] = QJsonArray::fromStringList(Targets); Options["recentOperationTargets"] = History;
    const auto Before = Settings.Object();
    if (Settings.Put(hc::settings::Section::Options, Options)) return true;
    // A failed optional history save must not leave an unsaved settings draft.
    Settings.BeginEdit(); Settings.Replace(Before); Settings.DiscardEdit(); return false;
}
void FileOperationDialog::setCopyOptions(bool Archive, bool Native, bool Peer)
{
    request_.archiveTarget_ = Archive;
    // 사용자가 고른 값은 유지하고, 현재 대상에 적용할 수 있는 항목만 켠다.
    const std::array<QCheckBox*, 4> Checks{metadata_, verify_, acl_, streams_};
    for (int I = 0; I < int(Checks.size()); ++I)
        if (Checks[I]) Checks[I]->setEnabled(request_.CopyOption(I, Native, Peer));
    if (filter_) filter_->setEnabled(CopyEngine());
    if (speed_) speed_->setEnabled(CopyEngine() && request_.computer_.isEmpty());
    if (parents_) parents_->setEnabled(!verifyFolder_ && (Native || Peer));
    if (advancedToggle_) advancedToggle_->setEnabled(CopyEngine());
    if (advanced_ && !CopyEngine() && !advanced_->isHidden()) toggleAdvancedOptions();
    updateOptionSummary();
}

void FileOperationDialog::SelectPanel(const QString& Workspace, const QString& Panel, const QString& Path,
                                      std::string Location, bool Remote, bool Archive, bool Peer, VerifyFolder Verify, std::function<void()> Clear)
{
    ++folderRevision_;
    checkingFolder_ = false;
    targetWorkspace_ = Workspace;
    targetPanel_ = Panel;
    targetLocation_ = std::move(Location);
    remoteFolder_ = Archive || Remote;
    verifyFolder_ = std::move(Verify);
    setCopyOptions(Archive, !Archive && !Remote, Peer);
    clearPanel_ = std::move(Clear);
    const QScopedValueRollback<bool> Setting(settingFolder_, true);
    if (targetMode_) {
        const QSignalBlocker Block(targetMode_);
        targetMode_->setCurrentIndex(targetMode_->findData("folder"));
        targetMode_->setEnabled(false);
    }
    input_->setPath(Path);
    validateInput();
}

void FileOperationDialog::BrowsePanel()
{
    const auto Folder = QFileDialog::getExistingDirectory(this, tr("폴더 찾아보기"), QDir::homePath());
    if (!Folder.isEmpty()) input_->setPath(QDir::toNativeSeparators(QDir(Folder).absolutePath() + '/'));
}

void FileOperationDialog::accept()
{
    if (!verifyFolder_) { DialogShell::accept(); return; }
    if (!AcceptButton()->isEnabled() || checkingFolder_) return;
    checkingFolder_ = true;
    SetAcceptEnabled(false);
    SetMessage(tr("대상 폴더를 확인하고 있습니다."));
    const auto Verify = verifyFolder_;
    Verify(this, [this, Revision = folderRevision_](const QString& Error) {
        if (Revision != folderRevision_) return;
        checkingFolder_ = false;
        validateInput(false);
        if (!Error.isEmpty()) {
            background_ = false;
            SetMessage(Error, true);
            return;
        }
        DialogShell::accept();
    });
}

void FileOperationDialog::validateInput(bool RefreshProbe)
{
    if (remoteFolder_) {
        // 연결과 암호 요청은 사용자가 복사 또는 이동을 누를 때만 한다.
        probeTimer_->stop();
        ++generation_;
        preview_->setText(tr("대상 폴더는 실행할 때 확인합니다."));
        targetSummary_->setText(Input());
        const bool Valid = !filter_ || !filter_->isEnabled() || hc::operations::IsValidCopyPattern(IncludePattern().toStdString());
        SetAcceptEnabled(Valid && !checkingFolder_);
        SetMessage(Valid ? QString{} : tr("파일명 패턴을 확인하세요."), !Valid);
        return;
    }
    const auto Value = Input();
    const bool Mkdir = request_.command_.endsWith("mkdir");
    const bool Rename = request_.command_.endsWith("rename");
    const bool NameOnly = Rename || Mkdir;
    bool Valid = !Value.trimmed().isEmpty() && !Value.contains(QChar::Null);
    QString Error;
    if (NameOnly && !(request_.nativeDestination_ ? (Mkdir ? ValidRelativePath(Value) : ValidRelativePath(Value) || QDir::isAbsolutePath(Value)) : ValidLeaf(Value))) {
        Valid = false; Error = tr("유효한 이름 또는 경로를 입력하세요. 예약 이름·잘못된 문자·끝 공백은 사용할 수 없습니다.");
    }
    if (request_.nativeDestination_ && Valid) {
        const auto Target = ResolvedTarget();
        if (Target.isEmpty()) { Valid = false; Error = tr("유효한 대상 경로를 입력하세요. 상대경로는 현재 작업 폴더 기준입니다."); }
        // QFileInfo path parsing performs no filesystem access here.
        if (TargetIsName() || Rename || Mkdir) {
            if (!ValidLeaf(QFileInfo(Target).fileName())) { Valid = false; Error = tr("대상의 마지막 이름이 유효하지 않습니다."); }
        }
    }
    if (extension_ && !extension_->isChecked() && QFileInfo(Value).suffix().compare(QFileInfo(request_.initialValue_).suffix(), Qt::CaseInsensitive) != 0) {
        Valid = false; Error = tr("확장자를 바꾸려면 확장자 변경 허용을 선택하세요.");
    }
    if (Rename && QDir::cleanPath(Value) == QDir::cleanPath(request_.initialValue_)) { Valid = false; Error = tr("원본과 다른 이름을 입력하세요."); }
    const auto Target = ResolvedTarget();
    auto At = Destination();
    const bool Peer = !At.id_.isEmpty();
    if (request_.resolve_.check_ && targetMode_) {
        if (At.error_.isEmpty()) At.error_ = request_.resolve_.check_(At.id_, this, [this] { validateInput(); });
        if (!At.error_.isEmpty()) { Valid = false; Error = At.error_; }
        const QSignalBlocker Block(targetMode_);
        auto* Auto = qobject_cast<QStandardItemModel*>(targetMode_->model())->item(0);
        if (Peer && !targetMode_->currentIndex()) targetMode_->setCurrentIndex(1);
        else if (!Peer && !Auto->isEnabled() && targetMode_->currentIndex() == 1) targetMode_->setCurrentIndex(0);
        Auto->setEnabled(!Peer);
        for (auto* Option : {acl_, streams_})
            if (Option) Option->setEnabled(request_.CopyOption(2, !Peer, Peer));
        const auto& From = request_.computer_;
        if (!From.isEmpty()) sourceSummary_->setText(At.same_ ? tr("%1에서 실행합니다. 파일 내용은 내 PC로 오지 않습니다.").arg(From)
            : Peer ? tr("%1에서 %2로 전송합니다.").arg(From, At.name_) : tr("%1에서 내 PC로 전송합니다.").arg(From));
        if (Peer) {
            targetSummary_->setText(tr("여유 공간과 권한은 실행할 때 %1에서 확인합니다.").arg(At.name_));
            targetSummary_->setToolTip({});
            probeTimer_->stop();
        }
    }
    const bool NativeTransfer = targetMode_ && request_.nativeDestination_ && !Peer;
    const bool Inspected = inspectedTarget_ == Target && !targetKind_.isEmpty();
    const bool Pending = NativeTransfer && targetMode_->currentData() == "auto" && !Inspected && Valid;
    if (NativeTransfer && Inspected && Valid) {
        if (!TargetIsName() && targetKind_ == "file") { Valid = false; Error = tr("대상 경로에 파일이 있습니다. 새 이름으로 지정하거나 다른 폴더를 선택하세요."); }
        else if (TargetIsName() && targetKind_ == "directory") { Valid = false; Error = tr("대상 경로에 폴더가 있습니다. 폴더로 지정하거나 다른 이름을 입력하세요."); }
        else if (TargetIsName() && sourceDirectory_ && targetKind_ == "file") { Valid = false; Error = tr("폴더를 기존 파일 위로 복사하거나 이동할 수 없습니다."); }
        else if (targetMode_->currentData() == "auto" && targetKind_ == "unavailable") { Valid = false; Error = tr("대상 종류를 확인하지 못했습니다. 연결·접근 권한을 확인하거나 폴더로/새 이름으로 직접 지정하세요."); }
    }
    // 없는 드라이브: 입력 칸 바로 아래에 원인과 쓸 수 있는 드라이브를(시안 er-05), 칸은 오류 테두리, 실행 단추는 끈다.
    const bool NoDrive = NativeTransfer && Inspected && Valid && targetKind_ == "noDrive";
    if (NoDrive) { Valid = false; Error = tr("드라이브 %1 찾을 수 없습니다. 사용할 수 있는 드라이브: %2").arg(hc::ui::WithObject(driveProbe_.first), driveProbe_.second); }
    fm::style::setInvalid(input_->lineEdit(), NoDrive);
    preview_->setProperty("hc.error", NoDrive);
    const bool MovingName = Rename && request_.nativeDestination_ && QDir::cleanPath(QFileInfo(Target).absolutePath()).compare(QDir::cleanPath(QDir::fromNativeSeparators(request_.source_)), Qt::CaseInsensitive) != 0;
    if (Rename) {
        preview_->setText(MovingName ? tr("이동 위치: %1").arg(QDir::toNativeSeparators(Target)) : tr("%1 → %2").arg(request_.initialValue_, Value));
        if (parents_) parents_->setVisible(MovingName);
        if (targetSummary_) targetSummary_->setVisible(MovingName);
    } else if (!Mkdir && advanced_) {
        if (NativeTransfer) {
            const bool Move = request_.command_.endsWith("move");
            const auto Actual = TargetIsName() || request_.names_.size() != 1 || request_.manifestSelection_ ? Target : QDir::toNativeSeparators(QDir(Target).filePath(request_.names_.front()));
            preview_->setText(Pending ? tr("대상 종류 확인 중: %1").arg(QDir::toNativeSeparators(Target))
                : TargetIsName() ? (Move ? tr("새 이름으로 이동: %1 → %2\n저장 위치: %3") : tr("새 이름으로 복사: %1 → %2\n저장 위치: %3")).arg(request_.names_.value(0), QFileInfo(Target).fileName(), Actual)
                : Inspected && targetKind_ == "missing" && CreateParents() ? (Move ? tr("새 폴더 생성 후 이동: %1") : tr("새 폴더 생성 후 복사: %1")).arg(Actual)
                : (Move ? tr("폴더로 이동: %1") : tr("폴더로 복사: %1")).arg(Actual));
        } else preview_->setText(tr("대상: %1").arg(QDir::toNativeSeparators(Target)));
        // 경로를 바꾸거나 새 폴더를 만들게 되면 평소 안내로 돌아간다.
        if (!request_.hiddenNote_.isEmpty() && !TargetIsName() && Value == request_.initialValue_ && !(Inspected && targetKind_ == "missing"))
            preview_->setText(request_.hiddenNote_);
        if (NoDrive) preview_->setText(Error);
        preview_->show();
    } else preview_->setText(tr("대상: %1\n존재 여부·권한·충돌은 실행 시 다시 확인합니다.").arg(QDir::toNativeSeparators(Target)));
    preview_->setToolTip(preview_->text());
    if (plan_) {
        QList<fm::ui::FolderPlanView::Node> Nodes{{request_.source_, fm::ui::FolderPlanView::Node::Current}};
        for (const auto& Part : PathParts(Value)) Nodes.append({Part, Valid ? fm::ui::FolderPlanView::Node::New : fm::ui::FolderPlanView::Node::Invalid});
        plan_->setPlan(Nodes);
    }
    if (filter_ && filter_->isEnabled() && !hc::operations::IsValidCopyPattern(IncludePattern().toStdString())) {
        Valid = false; Error = tr("파일명 패턴을 확인하세요. * · ?와 ; 구분을 사용하며 경로와 빈 패턴은 허용하지 않습니다.");
    }
    // 칸 아래 글은 오류일 때만 위험 색. 아니면 팔레트를 비워 테마(부모)를 그대로 따른다.
    if (NoDrive) { auto Palette = preview_->palette(); Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(preview_)[fm::style::Token::Danger]); preview_->setPalette(Palette); }
    else if (preview_->property("hc.error").isValid()) preview_->setPalette(QPalette());
    SetAcceptEnabled(Valid && !Pending && !checkingFolder_);
    // 같은 문장을 칸 아래에 이미 보였으면 바닥 줄에는 되풀이하지 않는다.
    SetMessage(NoDrive ? QString{} : !Valid ? Error.isEmpty() ? tr("이름 또는 경로를 입력하세요.") : Error : Pending ? tr("대상 파일·폴더를 확인하고 있습니다.") : QString{}, !Valid);
    updateOptionSummary();
    if (RefreshProbe && (!NativeTransfer || !Inspected)) {
        ++generation_;
        if (probeTimer_ && request_.nativeDestination_ && !Peer && !Target.isEmpty() && (!Rename || MovingName)) { targetSummary_->setText(tr("대상 볼륨 조회 중…")); probeTimer_->start(); }
    }
}
void FileOperationDialog::probeTarget()
{
    if (remoteFolder_ || targetWatcher_->isRunning() || stop_.stop_requested() || !Destination().id_.isEmpty()) return;
    const auto Target = ResolvedTarget();
    const bool Folder = !TargetIsName() && !request_.command_.endsWith("rename") && !request_.command_.endsWith("mkdir");
    targetWatcher_->setFuture(QtConcurrent::run([Target, Folder, Source = request_.source_, SourceName = request_.paths_.isEmpty() ? request_.names_.value(0) : request_.paths_.front(), NativeSource = request_.nativeSource_, Parts = PathParts(Input()), Mkdir = bool(plan_), Generation = generation_, Stop = stop_.get_token()] {
        QJsonObject Result{{"target", Target}, {"generation", qint64(Generation)}};
        if (Stop.stop_requested()) return Result;
        auto Native = QDir::toNativeSeparators(Target);
        if (!Native.startsWith("\\\\?\\")) Native = Native.startsWith("\\\\") ? "\\\\?\\UNC\\" + Native.mid(2) : "\\\\?\\" + Native;
        const auto Attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(Native.utf16()));
        if (Attributes != INVALID_FILE_ATTRIBUTES) Result["kind"] = Attributes & FILE_ATTRIBUTE_DIRECTORY ? "directory" : "file";
        else { const auto Code = GetLastError(); Result["kind"] = Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND ? "missing" : "unavailable"; }
        // 실행 전 검증(Carbon 시안 er-05): 대상 드라이브 문자가 이 세션에 없으면 복사 · 이동을 시작해도 '경로 없음'으로 실패한다.
        // 매핑이 끊긴 네트워크 드라이브는 문자가 남으므로(GetLogicalDrives) 여기에 걸리지 않고 실행 시 다시 연결을 시도한다.
        if (const auto Drive = hc::ui::error_detail::DriveOf(Target); hc::ui::error_detail::DriveMissing(Drive)) {
            QStringList Drives; const auto Mask = GetLogicalDrives();
            for (int Bit = 0; Bit < 26; ++Bit) if (Mask & (1u << Bit)) Drives << QStringLiteral("%1:").arg(QChar('A' + Bit));
            Result["kind"] = "noDrive"; Result["drive"] = Drive; Result["drives"] = Drives.join(QStringLiteral(", "));
            Result["text"] = Result["compactText"] = QObject::tr("%1\\ · 연결된 드라이브가 아니어서 여유 공간을 확인할 수 없습니다").arg(Drive);
            return Result;
        }
        Result["sourceDirectory"] = NativeSource && QFileInfo(QDir(Source).filePath(SourceName)).isDir();
        auto Existing = Folder ? Target : QFileInfo(Target).absolutePath();
        int Missing = 0;
        for (int Depth = 0; Depth < 128 && !QFileInfo::exists(Existing); ++Depth) {
            if (Stop.stop_requested()) return Result;
            const auto Parent = QFileInfo(Existing).absolutePath(); if (Parent == Existing) break; Existing = Parent; ++Missing;
        }
        const bool Git = Source.startsWith("git://");
        const QStorageInfo Volume(Existing), SourceVolume = Git ? QStorageInfo() : QStorageInfo(Source);
        if (Volume.isValid() && Volume.isReady()) {
            if (Git) {
                auto Drive = QDir::toNativeSeparators(Volume.rootPath());
                if (Drive.endsWith('\\')) Drive.chop(1);
                auto Text = QObject::tr("%1 여유 %2").arg(Drive, QLocale().formattedDataSize(Volume.bytesAvailable()));
                if (Missing) Text += QObject::tr(" · 새 폴더 %1개를 만듭니다").arg(Missing);
                Text += QObject::tr(" · 지금 작업 폴더와 브랜치는 바뀌지 않습니다");
                Result["text"] = Text;
                Result["compactText"] = Text;
                return Result;
            }
            Result["compactText"] = QObject::tr("%1 · 사용 가능 %2 · %3")
                .arg(QDir::toNativeSeparators(Volume.rootPath()), QLocale().formattedDataSize(Volume.bytesAvailable()),
                    SourceVolume.isValid() && SourceVolume.device() == Volume.device() ? QObject::tr("같은 볼륨") : QObject::tr("다른 볼륨 또는 원본 미확인"));
            Result["text"] = QObject::tr("볼륨: %1 · %2\n사용 가능: %3 · %4\n조회 시점의 참고 정보입니다. 쓰기 시 공간을 다시 확인합니다.")
                .arg(QDir::toNativeSeparators(Volume.rootPath()), QString::fromUtf8(Volume.fileSystemType()), QLocale().formattedDataSize(Volume.bytesAvailable()),
                    SourceVolume.isValid() && SourceVolume.device() == Volume.device() ? QObject::tr("같은 볼륨") : QObject::tr("다른 볼륨 또는 원본 볼륨 미확인"));
        } else { Result["text"] = QObject::tr("대상 볼륨·사용 가능 공간을 조회하지 못했습니다. 실행 시 검사합니다."); Result["compactText"] = Result["text"]; }
        if (Mkdir) {
            QJsonArray Plan; auto Path = Source;
            for (const auto& Part : Parts) {
                if (Stop.stop_requested()) return Result;
                Path = QDir(Path).filePath(Part); const QFileInfo Info(Path);
                Plan.append(QJsonObject{{"name", Part}, {"state", Info.exists() ? Info.isDir() ? 0 : 2 : 1}});
            }
            Result["plan"] = Plan;
        }
        return Result;
    }));
}
void FileOperationDialog::summarizeSource()
{
    if (request_.command_.endsWith("mkdir")) { sourceSummary_->hide(); return; }
    if (!request_.nativeSource_) return;
    if (request_.manifestSelection_) { sourceSummary_->setText(tr("선택 목록 전체 · 재귀 요약은 실행 계획에서 확인합니다.")); return; }
    auto* Watcher = new QFutureWatcher<QJsonObject>(this);
    connect(Watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, Watcher] {
        const auto Text = Watcher->result()["text"].toString(); sourceSummary_->setText(Text.section('\n',0,0)); sourceSummary_->setToolTip(Text);
        Watcher->deleteLater();
    });
    Watcher->setFuture(QtConcurrent::run([Source = request_.source_, Names = request_.paths_.isEmpty() ? request_.names_ : request_.paths_, Stop = stop_.get_token()] {
        quint64 Files = 0, Folders = 0, Bytes = 0; bool Partial = false;
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        const auto Count = [&](const QFileInfo& Info) {
            if (!Info.exists() || !Info.isReadable()) { Partial = true; return; }
            if (Info.isDir()) ++Folders; else { ++Files; Bytes += quint64(qMax<qint64>(0, Info.size())); }
        };
        for (const auto& Name : Names) {
            if (Stop.stop_requested()) return QJsonObject{};
            const QFileInfo Top(QDir(Source).filePath(Name)); Count(Top);
            if (Top.isDir() && !Top.isSymLink()) {
                QDirIterator Items(Top.filePath(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
                while (Items.hasNext()) {
                    if (Stop.stop_requested()) return QJsonObject{};
                    if (Files + Folders >= 50000 || std::chrono::steady_clock::now() >= Deadline) { Partial = true; break; }
                    Items.next(); Count(Items.fileInfo());
                }
            }
            if (Partial && std::chrono::steady_clock::now() >= Deadline) break;
        }
        return QJsonObject{{"text", QObject::tr("파일 %1개 · 폴더 %2개 · %3%4\n조회 시점의 요약입니다. 링크 대상은 재귀 탐색하지 않습니다.").arg(Files).arg(Folders).arg(QLocale().formattedDataSize(qint64(Bytes)), Partial ? QObject::tr(" 이상 · 일부 조회") : QString{})}};
    }));
}
} // namespace hc::ui


namespace hc::ui {
ArchiveExtractDialog::ArchiveExtractDialog(const QStringList& Names, const QString& Destination, bool InsideArchive, QWidget* Parent, const QString& BaseDirectory, const QString& Computer, remote::panel::ResolvePc Resolve)
    : DialogShell(tr("파일 압축 해제"), Parent), baseDirectory_(BaseDirectory.isEmpty() ? Destination : BaseDirectory) {
    setObjectName("hc.archive.extract"); EnableCompactLayout(720);
    computer_ = Computer; resolve_ = std::move(Resolve);
    summaryText_ = InsideArchive ? tr("압축 파일 안에서 선택한 항목을 꺼냅니다.") : tr("선택한 압축 파일을 대상 폴더에 풉니다.");
    auto* Card = new QWidget(this); auto* Form = new QFormLayout(Card); Form->setContentsMargins(0,0,0,0); Form->setRowWrapPolicy(QFormLayout::WrapLongRows); BodyLayout()->addWidget(Card);
    auto* Sources = new QLabel(Names.mid(0,3).join("\n") + (Names.size()>3 ? tr("\n외 %1개").arg(Names.size()-3) : QString{}), Card); Sources->setTextFormat(Qt::PlainText); Sources->setWordWrap(true); Sources->setToolTip(Names.join("\n")); Sources->setObjectName("hc.archive.extract.sources"); Form->addRow(tr("원본"), Sources);
    auto* PathRow = new QHBoxLayout; destination_ = new QLineEdit(resolve_.path_ && resolve_.path_(Destination, {}).server_ ? Destination : QDir::toNativeSeparators(Destination), Card); hc::theme::BindCodeFont(destination_); destination_->setObjectName("hc.archive.extract.path"); destination_->setAccessibleName(tr("압축 해제 대상 폴더")); PathRow->addWidget(destination_, 1);
    auto* Browse = new fm::ui::Button(tr("찾아보기(&B)"), Card); Browse->setAutoDefault(false); PathRow->addWidget(Browse);
    auto* DestinationLabel = new QLabel(tr("대상 폴더(&D)"), Card); DestinationLabel->setBuddy(destination_); Form->addRow(DestinationLabel, PathRow);
    connect(Browse, &QPushButton::clicked, this, [this] { const auto Path = QFileDialog::getExistingDirectory(this, tr("압축 해제 대상 폴더"), Target().id_.isEmpty() ? this->Destination() : QDir::homePath()); if (!Path.isEmpty()) destination_->setText(QDir::toNativeSeparators(Path)); });
    separate_ = new QCheckBox(tr("압축 파일 이름으로 각각 하위 폴더 만들기(&S)"), Card); separate_->setObjectName("hc.archive.extract.separate"); separate_->setChecked(!InsideArchive); separate_->setEnabled(!InsideArchive); Form->addRow(separate_);
    paths_ = new QCheckBox(tr("경로명도 파일과 함께 압축 해제하기(&U)"), Card); paths_->setObjectName("hc.archive.extract.paths"); paths_->setChecked(true); Form->addRow(paths_);
    overwrite_ = new QCheckBox(tr("기존 파일 덮어쓰기(&O)"), Card); overwrite_->setObjectName("hc.archive.extract.overwrite"); Form->addRow(overwrite_);
    pattern_ = new QLineEdit(QStringLiteral("*.*"), Card); pattern_->setObjectName("hc.archive.extract.pattern");
    auto* PatternLabel = new QLabel(tr("압축 해제할 파일(&F)"), Card); PatternLabel->setBuddy(pattern_); Form->addRow(PatternLabel, pattern_);
    connect(pattern_, &QLineEdit::textChanged, this, [this] { validate(); });
    AddBackgroundButton("hc.archive.extract.background", [this] {
        background_ = true;
        accept();
    });
    auto* Resolved = new hc::qt::ElidedLabel(this); Resolved->setObjectName("hc.archive.extract.resolved"); BodyLayout()->addWidget(Resolved);
    const auto UpdateResolved = [this, Resolved] {
        const auto At = Target();
        const auto Shown = At.server_ ? At.Text() : QDir::toNativeSeparators(At.Text());
        // 서버의 폴더는 '이름:/폴더', 다른 PC의 폴더는 '이름 D:\폴더'로 적는다.
        const bool Server = !computer_.isEmpty() && baseDirectory_.startsWith('/') && !baseDirectory_.startsWith("//");
        const auto Base = Server ? computer_ + ':' + baseDirectory_ : (computer_.isEmpty() ? QString() : computer_ + ' ') + QDir::toNativeSeparators(baseDirectory_);
        Resolved->SetText(tr("대상: %1").arg(Shown));
        Resolved->setToolTip(tr("상대경로 기준: %1\n해석된 대상: %2").arg(Base, Shown));
    };
    connect(destination_, &QLineEdit::textChanged, this, UpdateResolved); UpdateResolved();
    auto* Note = new QLabel(tr("원본은 유지합니다. 파일 패턴은 세미콜론으로 구분합니다. 비밀번호가 필요하면 작업 중 입력을 요청합니다."), this); Note->setWordWrap(true); BodyLayout()->addWidget(Note); BodyLayout()->addStretch();
    AcceptButton()->setText(tr("압축 해제(&X)")); connect(destination_, &QLineEdit::textChanged, this, [this] { validate(); });
    destination_->selectAll(); SetInitialInput(destination_); validate(); FitToContents();
    if (Computer.isEmpty()) InstallNativePathCompletion(destination_, baseDirectory_, false);
}

remote::panel::PcDestination ArchiveExtractDialog::Target() const
{
    const auto Path = ResolveNativeDestination(destination_->text(), baseDirectory_);
    return resolve_.path_ ? resolve_.path_(destination_->text(), Path) : remote::panel::PcDestination{{}, {}, Path};
}
QString ArchiveExtractDialog::Destination() const { return Target().Text(); }
QString ArchiveExtractDialog::Conflict() const { return overwrite_->isChecked() ? QStringLiteral("replace") : QStringLiteral("ask"); }
bool ArchiveExtractDialog::PreservePaths() const { return paths_->isChecked(); }
QString ArchiveExtractDialog::IncludePattern() const { return pattern_->text().trimmed(); }
bool ArchiveExtractDialog::SeparateFolders() const { return separate_->isChecked(); }
void ArchiveExtractDialog::validate() {
    auto At = Target();
    if (resolve_.check_ && At.error_.isEmpty()) At.error_ = resolve_.check_(At.id_, this, [this] { validate(); });
    SetSummary(At.same_ ? tr("%1에서 풉니다. 파일 내용은 내 PC로 오지 않습니다.").arg(computer_)
        : !computer_.isEmpty() ? (At.id_.isEmpty() ? tr("압축 파일을 내 PC로 받아서 풉니다.")
            : tr("%1의 압축 파일을 내 PC로 받아서 풀어 %2에 저장합니다.").arg(computer_, At.name_))
        : !At.id_.isEmpty() ? tr("내 PC에서 풀어 %1에 저장합니다.").arg(At.name_) : summaryText_);
    const bool ValidPath = !At.path_.isEmpty() && At.error_.isEmpty();
    const bool ValidPattern = hc::operations::IsValidCopyPattern(IncludePattern().toStdString());
    const bool Valid = ValidPath && ValidPattern;
    SetAcceptEnabled(Valid); SetMessage(Valid ? QString() : !At.error_.isEmpty() ? At.error_ : !ValidPath ? tr("대상 경로를 입력하세요. . · .. 상대경로는 현재 작업 폴더 기준입니다.") : tr("올바른 파일 패턴을 입력하세요. 예: *.*; *.txt; *.jpg"), !Valid);
}
}
