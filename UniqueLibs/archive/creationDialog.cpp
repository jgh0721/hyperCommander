#include "stdafx.h"
#include "creationDialog.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include <fmstyle/StylePaint.h>
#include <QSpinBox>
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

#include "UniqueLibs/settings/appSettings.hpp"
#include "commonLibs/Qt/elidedLabel.hpp"
#include "UniqueLibs/qtDialogFrame.hpp"
#include <QtConcurrent>
#include <QTableWidget>
#include <QHeaderView>
#include <QKeyEvent>
#include <QScreen>
#include <QShowEvent>

namespace hc::archive {
using namespace plugins;
using namespace storage;
namespace {
QLineEdit* NewPasswordField(QWidget* Parent, const QString& Name)
{
    auto* Field = new QLineEdit(Parent);
    Field->setObjectName(Name);
    Field->setEchoMode(QLineEdit::Password);
    Field->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    return Field;
}

void WipeField(QLineEdit* Field)
{
    const QSignalBlocker Block(Field);
    Field->setEchoMode(QLineEdit::Password);
    Field->setText(QString(Field->text().size(), QChar::Null));
    Field->setText({});
}

Password ConsumePassword(QLineEdit* Field, QLineEdit* Confirmation)
{
    auto Bytes = Field->text().toUtf8();
    WipeField(Field);
    WipeField(Confirmation);
    Password Result(std::string(Bytes.constData(), size_t(Bytes.size())));
    SecureZeroMemory(Bytes.data(), size_t(Bytes.size()));
    return Result;
}

QString CheckPassword(const std::string& Format, QLineEdit* Field, QLineEdit* Confirmation)
{
    if (Field->text().isEmpty() || Confirmation->text().isEmpty()) return QObject::tr("비밀번호와 확인 값을 모두 입력하세요.");
    if (Field->text() != Confirmation->text()) return QObject::tr("두 비밀번호가 일치하지 않습니다.");
    if (!ValidCreationPassword(Field->text(), Format))
        return (Format == "zip" || Format == "zipx") ? QObject::tr("ZIP 비밀번호는 공백 포함 인쇄 가능한 ASCII 1~99자만 사용할 수 있습니다.")
                               : QObject::tr("비밀번호의 문자와 길이(최대 4096)를 확인하세요.");
    return {};
}

class OptionLabel final : public QLabel {
public:
    OptionLabel(const QString& Text, QCheckBox* Check, QWidget* Parent) : QLabel(Text, Parent), check_(Check) { setBuddy(Check); }
protected:
    void mouseReleaseEvent(QMouseEvent* Event) override { if (Event->button() == Qt::LeftButton && check_->isEnabled()) check_->click(); QLabel::mouseReleaseEvent(Event); }
private:
    QCheckBox* check_;
};
}
CreationDialog::CreationDialog(settings::Repository& Settings, Locator SourceRoot, QString Directory, uint64_t SelectionCount,
    QWidget* Parent, const std::string& InitialFormat, std::vector<EntrySnapshot> SelectionEntries, QString Computer,
    remote::panel::ResolvePc Resolve, bool ReadOnly)
    : QDialog(Parent), settingsRepository_(Settings), sourceRoot_(std::move(SourceRoot)), directory_(std::move(Directory)), computer_(std::move(Computer)),
      resolve_(std::move(Resolve)), readOnly_(ReadOnly),
      catalog_(CreatorCatalog(Settings)), checked_(catalog_.size(), false), preferences_(CreationPreferences(Settings)),
      selection_(std::move(SelectionEntries)), selectionCount_(SelectionCount)
{
    setObjectName("hc.archive.create"); setWindowTitle(tr("파일 압축")); resize(760, 610); setMinimumWidth(340);
    if (!computer_.isEmpty()) {
        // 그 PC에 어떤 플러그인이 있는지 알 수 없으므로 어디에나 있는 내장 작성기만 보인다.
        std::erase_if(catalog_, [](const auto& One) { return One.descriptor_.kind_ != ArchiveCreatorKind::BuiltinSevenZip && One.descriptor_.kind_ != ArchiveCreatorKind::BuiltinIso; });
        checked_.assign(catalog_.size(), false);
    }
    auto* Layout = new QVBoxLayout(this);
    auto* Selection = new QLabel(tr("선택한 %1개 파일·폴더로 압축 파일 또는 ISO 이미지를 생성합니다.").arg(QLocale().toString(SelectionCount)), this);
    Selection->hide(); Layout->addWidget(Selection);
    auto* Scroll = bodyScroll_ = new QScrollArea(this); Scroll->setWidgetResizable(true); Scroll->setFrameShape(QFrame::NoFrame); Scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); Layout->addWidget(Scroll, 1);
    auto* Content = new QWidget(Scroll); Scroll->setWidget(Content); Content->installEventFilter(this);
    const bool Compact = screen()->availableGeometry().height() < 800;
    auto* Rows = new QVBoxLayout(Content); Rows->setContentsMargins(0,0,0,0); Rows->setSpacing(Compact ? 4 : 8);
    auto* Form = new QFormLayout; Form->setHorizontalSpacing(12); Form->setVerticalSpacing(Compact ? 3 : 6); Form->setRowWrapPolicy(QFormLayout::WrapLongRows); Rows->addLayout(Form);
    auto* OutputRow = new QWidget(Content); auto* OutputLayout = new QHBoxLayout(OutputRow); OutputLayout->setContentsMargins(0, 0, 0, 0);
    output_ = new QLineEdit((computer_.isEmpty() ? QString{} : computer_ + ' ') + QDir::toNativeSeparators(directory_), OutputRow); hc::theme::BindCodeFont(output_); output_->setObjectName("hc.archive.create.path"); output_->setAccessibleName(tr("저장 폴더")); OutputLayout->addWidget(output_, 1);
    auto* Browse = new QPushButton(tr("찾아보기…"), OutputRow); Browse->setAutoDefault(false); OutputLayout->addWidget(Browse);
    outputLabel_ = new QLabel(tr("저장 폴더(&P)"), Content); outputLabel_->setBuddy(output_); Form->addRow(outputLabel_, OutputRow);
    auto* NameRow = new QWidget(Content); auto* NameLayout = new QHBoxLayout(NameRow); NameLayout->setContentsMargins(0,0,0,0); NameLayout->setSpacing(8);
    filename_ = new QLineEdit(NameRow); filename_->setObjectName("hc.archive.create.filename"); filename_->setAccessibleName(tr("생성 파일명")); NameLayout->addWidget(filename_,1);
    auto* Restore = new QPushButton(tr("추천 이름 적용"), NameRow); Restore->setAutoDefault(false); Restore->setObjectName("hc.archive.create.recommend"); NameLayout->addWidget(Restore,0,Qt::AlignLeft);
    filenameLabel_ = new QLabel(tr("파일명(&M)"), Content); filenameLabel_->setBuddy(filename_); Form->addRow(filenameLabel_,NameRow);
    formats_ = new QComboBox(Content); formats_->setObjectName("hc.archive.create.format");
    std::set<std::string> Formats; for (const auto& Creator : catalog_) for (const auto& Format : Creator.descriptor_.formats_) Formats.insert(Format.format_);
    for (const auto Name : {"7z","zip","zipx","iso"}) if (Formats.erase(Name)) formats_->addItem(QString::fromLatin1(Name).toUpper(),Name);
    for (const auto& Name : Formats) formats_->addItem(QString::fromStdString(Name).toUpper(),QString::fromStdString(Name)); Form->addRow(tr("형식(&F)"),formats_);
    auto* CreatorRow = new QWidget(Content); auto* CreatorLayout = new QHBoxLayout(CreatorRow); CreatorLayout->setContentsMargins(0,0,0,0);
    creators_ = new QComboBox(CreatorRow); creators_->setObjectName("hc.archive.create.creator"); creators_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); CreatorLayout->addWidget(creators_,1);
    configure_ = new QPushButton(tr("플러그인 설정…(&G)"),CreatorRow); configure_->setObjectName("hc.archive.create.settings"); configure_->setAutoDefault(false); CreatorLayout->addWidget(configure_); Form->addRow(tr("플러그인(&I)"),CreatorRow);
    summary_ = new QLabel(Content); summary_->setObjectName("hc.archive.create.summary"); summary_->setTextFormat(Qt::PlainText); summary_->setWordWrap(true); summary_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); Form->addRow(tr("현재 설정"),summary_);
    notice_ = new QLabel(Content); notice_->setWordWrap(true); Rows->addWidget(notice_);
    auto* OptionsWidget = new QWidget(Content); auto* OptionRows = new QVBoxLayout(OptionsWidget);
    OptionRows->setContentsMargins(0,0,0,0); OptionRows->setSpacing(Compact ? 2 : 4); Rows->addWidget(OptionsWidget);
    const auto Options = ReadComposition(preferences_);
    const auto AddOption = [&](const QString& Text,const char* Name,bool Checked) {
        auto* Row = new QWidget(Content); auto* Line = new QHBoxLayout(Row); Line->setContentsMargins(0,0,0,0); Line->setSpacing(8);
        auto* Check = new QCheckBox(Row); Check->setObjectName(Name); Check->setChecked(Checked); Check->setAccessibleName(Text);
        auto* Label = new OptionLabel(Text,Check,Row); Label->setWordWrap(true); Label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        Line->addWidget(Check,0,Qt::AlignVCenter); Line->addWidget(Label,1); OptionRows->addWidget(Row); return Check;
    };
    paths_ = AddOption(tr("경로명 압축 · 폴더 구조 보존(&N)"),"hc.archive.create.paths",Options.preservePaths_);
    recursive_ = AddOption(tr("하위 폴더 재귀 압축(&R)"),"hc.archive.create.recursive",Options.includeSubdirectories_);
    individual_ = AddOption(tr("선택한 파일·폴더를 각각의 압축 파일로 만들기(&A)"),"hc.archive.create.individual",Options.separateArchives_);
    omitRoot_ = AddOption(tr("폴더 압축 시 기본 폴더 빼기(&B)"),"hc.archive.create.omitRoot",Options.omitSelectedFolderRoot_);
    deleteSources_ = AddOption(tr("검증 및 저장 후 원본 영구 삭제(&D)"), "hc.archive.create.deleteSources", false);
    auto* SplitRow = new QWidget(OptionsWidget);
    auto* Split = new QHBoxLayout(SplitRow);
    Split->setContentsMargins(0, 0, 0, 0);
    splitSize_ = new QSpinBox(SplitRow);
    splitSize_->setObjectName("hc.archive.create.volumeMiB");
    splitSize_->setRange(0, 4095);
    splitSize_->setSuffix(" MiB");
    splitSize_->setSpecialValueText(tr("분할 안 함"));
    auto* Caption = new QLabel(tr("분할 크기(&Z)"), SplitRow);
    Caption->setBuddy(splitSize_);
    Split->addWidget(Caption);
    Split->addWidget(splitSize_);
    auto* Preview = new QLabel(SplitRow);
    Split->addWidget(Preview, 1);
    OptionRows->addWidget(SplitRow);
    connect(splitSize_, &QSpinBox::valueChanged, this, [this, Preview](int Size) {
        Preview->setText(Size ? tr("%1 바이트 · .zx01, .zx02, …, .zipx").arg(QLocale().toString(qint64(Size) << 20)) : QString{});
        validate();
    });
    encrypt_ = AddOption(tr("비밀번호 설정(&E)"), "hc.archive.create.encrypt", false);
    passwordPanel_ = new QWidget(Content);
    passwordPanel_->setObjectName("hc.archive.create.passwordPanel");
    auto* Security = new QFormLayout(passwordPanel_);
    Security->setContentsMargins(24, 2, 4, 4);
    Security->setRowWrapPolicy(QFormLayout::WrapLongRows);
    password_ = NewPasswordField(passwordPanel_, "hc.archive.create.password");
    confirmation_ = NewPasswordField(passwordPanel_, "hc.archive.create.confirm");
    Security->addRow(tr("비밀번호(&W)"), password_);
    Security->addRow(tr("비밀번호 확인(&V)"), confirmation_);
    showPassword_ = new QCheckBox(tr("비밀번호 표시(&L)"), passwordPanel_);
    showPassword_->setObjectName("hc.archive.create.showPassword");
    Security->addRow(showPassword_);
    encryptHeaders_ = new QCheckBox(tr("파일 이름도 암호화(&H)"), passwordPanel_);
    encryptHeaders_->setObjectName("hc.archive.create.encryptHeaders");
    encryptHeaders_->setChecked(true);
    Security->addRow(encryptHeaders_);
    protectNames_ = new QPushButton(tr("7z로 전환해 파일 이름 보호"), passwordPanel_);
    protectNames_->setObjectName("hc.archive.create.protectNames");
    protectNames_->setAutoDefault(false);
    Security->addRow(protectNames_);
    connect(protectNames_, &QPushButton::clicked, this, [this] {
        formats_->setCurrentIndex(formats_->findData("7z"));
        for (int I = 0; I < creators_->count(); ++I)
            if (catalog_[creators_->itemData(I).toInt()].descriptor_.kind_ == ArchiveCreatorKind::BuiltinSevenZip) {
                creators_->setCurrentIndex(I);
                break;
            }
        encrypt_->setChecked(true);
        encryptHeaders_->setChecked(true);
        password_->setFocus();
    });
    directWcx_ = new QCheckBox(tr("WCX에 비밀번호 직접 전달"), passwordPanel_);
    directWcx_->setObjectName("hc.archive.create.directWcx");
    Security->addRow(directWcx_);
    protectionHint_ = new QLabel(passwordPanel_);
    protectionHint_->setWordWrap(true);
    Security->addRow(protectionHint_);
    confirmPublic_ = new QCheckBox(tr("파일 이름 공개 확인"), passwordPanel_);
    confirmPublic_->setObjectName("hc.archive.create.confirmPublic");
    Security->addRow(confirmPublic_);
    OptionRows->addWidget(passwordPanel_);
    sfx_ = AddOption(tr("자동 풀림 파일 만들기(&X) · Windows x64 (.exe)"), "hc.archive.create.sfx", false);
    adapterHint_ = new QLabel(Content);
    adapterHint_->setWordWrap(true);
    adapterHint_->setContentsMargins(24, 0, 0, 0);
    OptionRows->addWidget(adapterHint_);
    preview_ = new hc::qt::ElidedLabel(Content); preview_->setObjectName("hc.archive.create.preview"); Rows->addWidget(preview_);
    filesToggle_ = new QPushButton(tr("생성 파일명 확인 · 이름 수정"),Content); filesToggle_->setObjectName("hc.archive.create.filesToggle"); filesToggle_->setCheckable(true); filesToggle_->setAutoDefault(false); Rows->addWidget(filesToggle_,0,Qt::AlignLeft);
    files_ = new QTableWidget(Content); files_->setObjectName("hc.archive.create.files"); files_->setColumnCount(2); files_->setHorizontalHeaderLabels({tr("선택 항목"),tr("생성 파일명")});
    files_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); files_->setMaximumHeight(170); files_->hide(); Rows->addWidget(files_); Rows->addStretch();
    auto* Footer = new QHBoxLayout; Layout->addLayout(Footer);
    queue_ = new QPushButton(tr("백그라운드로(%1)").arg(QKeySequence(hc::defaults::AuxiliaryShortcut("background")).toString(QKeySequence::NativeText)),this); queue_->setShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("background"))); queue_->setObjectName("hc.archive.create.queue"); queue_->setAutoDefault(false); Footer->addWidget(queue_);
    error_ = new hc::qt::ElidedLabel(this); error_->setObjectName("hc.archive.create.error"); Footer->addWidget(error_,1);
    auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,this); Footer->addWidget(Buttons);
    create_ = Buttons->button(QDialogButtonBox::Ok); create_->setObjectName("hc.archive.create.submit"); create_->setText(tr("생성(&S)")); create_->setDefault(true); Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소(&C)"));
    // 작은 작업 영역에서는 선택 개수를 제목에 합쳐 파일명 편집 표가 들어갈 자리를 남긴다.
    const auto Title = Compact ? tr("파일 압축 · %1개 선택").arg(QLocale().toString(SelectionCount)) : windowTitle();
    auto* Band = hc::ui::ApplyDialogFrame(this,{Title, Compact ? QString{} : Selection->text(), fm::ui::glyph::File});
    if (Compact) {
        Layout->setContentsMargins(12, 4, 12, 4);
        Band->setContentsMargins(12, 6, 12, 6);
    }
    queue_->setParent(Band->parentWidget()); Band->insertWidget(0,queue_); error_->setParent(Band->parentWidget()); Band->insertWidget(1,error_,1); hc::ui::MoveToFooter(Band,Buttons);
    connect(encrypt_, &QCheckBox::toggled, this, [this](bool On) {
        if (!On) {
            clearPassword();
            confirmDisclosure_ = false;
        }
        validate();
        if (On && password_->isEnabled()) password_->setFocus();
    });
    connect(showPassword_, &QCheckBox::toggled, this, [this](bool Show) {
        for (auto* Field : {password_, confirmation_}) Field->setEchoMode(Show ? QLineEdit::Normal : QLineEdit::Password);
    });
    for (auto* Field : {password_, confirmation_}) connect(Field, &QLineEdit::textChanged, this, &CreationDialog::validate);
    for (auto* Check : {encryptHeaders_, confirmPublic_}) connect(Check, &QCheckBox::toggled, this, &CreationDialog::validate);
    connect(directWcx_, &QCheckBox::toggled, this, [this] {
        WipeField(password_); WipeField(confirmation_); showPassword_->setChecked(false); validate();
    });
    connect(sfx_, &QCheckBox::toggled, this, [this](bool On) {
        changeExtension(On ? QString::fromStdString(format_) : QStringLiteral("exe"));
        validate();
    });
    connect(Buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
    connect(Buttons,&QDialogButtonBox::accepted,this,[this] { create_->setFocus(Qt::OtherFocusReason); validate(); if(create_->isEnabled()){ queued_=false;remember();accept(); } });
    connect(queue_,&QPushButton::clicked,this,[this] { queue_->setFocus(Qt::ShortcutFocusReason); validate(); if(queue_->isEnabled()){ queued_=true;remember();accept(); } });
    connect(formats_,&QComboBox::currentIndexChanged,this,&CreationDialog::formatChanged); connect(creators_,&QComboBox::currentIndexChanged,this,&CreationDialog::creatorChanged);
    connect(configure_,&QPushButton::clicked,this,&CreationDialog::configure); connect(output_,&QLineEdit::textChanged,this,&CreationDialog::validate); connect(filename_,&QLineEdit::textChanged,this,&CreationDialog::validate);
    connect(individual_,&QCheckBox::toggled,this,&CreationDialog::separateChanged); for(auto* Check:{paths_,recursive_,omitRoot_})connect(Check,&QCheckBox::toggled,this,&CreationDialog::validate);
    connect(filesToggle_,&QPushButton::toggled,this,[this](bool Show){files_->setVisible(Show&&individual_->isChecked()&&selectionCount_>1);});
    connect(files_,&QTableWidget::cellChanged,this,[this]{validate();});
    connect(Restore,&QPushButton::clicked,this,[this]{filename_->setText(suggestedName());files_->setRowCount(0);refreshPreview();validate();});
    connect(Browse,&QPushButton::clicked,this,[this]{const auto Path=QFileDialog::getExistingDirectory(this,tr("압축 파일을 저장할 폴더"),Target().id_.isEmpty() ? output_->text() : QDir::homePath());if(!Path.isEmpty())output_->setText(QDir::toNativeSeparators(Path));});
    const auto Initial=InitialFormat.empty()?preferences_["lastFormat"].toString(hc::defaults::DefaultValue("archiveCreation/lastFormat").toString()):QString::fromStdString(InitialFormat);
    auto Index=formats_->findData(Initial);if(Index<0)Index=0;formats_->blockSignals(true);formats_->setCurrentIndex(Index);formats_->blockSignals(false);
    filename_->setText(suggestedName());formatChanged();separateChanged();
    for (size_t I = 0; I < catalog_.size(); ++I) {
        auto* Watcher = new QFutureWatcher<Result<Unit>>(this); const auto Creator = catalog_[I];
        connect(Watcher, &QFutureWatcher<Result<Unit>>::finished, this, [this, Watcher, I] { const auto Result = Watcher->result(); Watcher->deleteLater(); checked_[I] = true; if (!Result.HasValue()) { catalog_[I].available_ = false; catalog_[I].status_ = tr("플러그인 파일 또는 실행 승인을 확인하십시오."); } validate(); });
        Watcher->setFuture(QtConcurrent::run([Creator, Stop = stop_] { OperationContext Context; Context.stopToken_ = Stop->get_token(); Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(10); return RevalidateCreator(Creator, Context); }));
    }
    qApp->installEventFilter(this);
    output_->setFocus(); output_->selectAll();
}
CreationDialog::~CreationDialog() { stop_->request_stop(); clearPassword(); }
void CreationDialog::clearPassword()
{
    WipeField(password_); WipeField(confirmation_);
    showPassword_->setChecked(false);
    const QSignalBlocker Direct(directWcx_), Public(confirmPublic_);
    directWcx_->setChecked(false);
    confirmPublic_->setChecked(false);
}
std::optional<Password> CreationDialog::TakePassword()
{
    if (!encrypt_->isChecked()) return {};
    return ConsumePassword(password_, confirmation_);
}
Result<Password> CreationDialog::ConfirmPassword(QWidget* Parent, const std::string& Format)
{
    QDialog Dialog(Parent);
    Dialog.setWindowTitle(tr("압축 재시도 · 새 비밀번호 설정"));
    auto* Form = new QFormLayout(&Dialog);
    auto* Field = NewPasswordField(&Dialog, "hc.archive.retry.password");
    auto* Confirmation = NewPasswordField(&Dialog, "hc.archive.retry.confirm");
    Form->addRow(tr("비밀번호"), Field);
    Form->addRow(tr("비밀번호 확인"), Confirmation);
    auto* Hint = new QLabel(&Dialog);
    Form->addRow(Hint);
    auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &Dialog);
    Form->addRow(Buttons);
    const auto Check = [&] {
        Hint->setText(CheckPassword(Format, Field, Confirmation));
        Buttons->button(QDialogButtonBox::Ok)->setEnabled(Hint->text().isEmpty());
    };
    for (auto* Edit : {Field, Confirmation}) connect(Edit, &QLineEdit::textChanged, &Dialog, Check);
    connect(Buttons, &QDialogButtonBox::accepted, &Dialog, &QDialog::accept);
    connect(Buttons, &QDialogButtonBox::rejected, &Dialog, &QDialog::reject);
    Check();
    if (Dialog.exec() != QDialog::Accepted) {
        WipeField(Field); WipeField(Confirmation);
        return Error{ErrorCategory::Cancelled, "archive-password-cancelled"};
    }
    return ConsumePassword(Field, Confirmation);
}
bool CreationDialog::eventFilter(QObject* Object,QEvent* Event)
{
    if (Object == bodyScroll_->widget() && Event->type() == QEvent::LayoutRequest) scheduleFit();
    if(Event->type()==QEvent::KeyPress||Event->type()==QEvent::ShortcutOverride){
        const auto* Key=static_cast<QKeyEvent*>(Event);auto* Widget=qobject_cast<QWidget*>(Object);
        if(Widget&&Widget->window()==this&&isVisible()&&Key->key()==Qt::Key_F2&&Key->modifiers()==Qt::NoModifier){
            Event->accept();if(Event->type()==QEvent::KeyPress&&queue_->isEnabled())queue_->click();return true;
        }
    }
    return QDialog::eventFilter(Object,Event);
}
bool CreationDialog::event(QEvent* Event)
{
    if(Event->type()==QEvent::ShortcutOverride){
        const auto* Key=static_cast<QKeyEvent*>(Event);
        if(Key->keyCombination()==hc::defaults::AuxiliaryShortcut("background")){Event->accept();return true;}
    }
    const auto Result = QDialog::event(Event);
    if (Event->type() == QEvent::LayoutRequest || Event->type() == QEvent::Resize) scheduleFit();
    return Result;
}
void CreationDialog::scheduleFit()
{
    if (!isVisible() || fitPending_) return;
    fitPending_ = true;
    QTimer::singleShot(0, this, [this] { fitPending_ = false; fitToContents(); });
}
void CreationDialog::showEvent(QShowEvent* Event)
{
    QDialog::showEvent(Event); fitToContents();
}
void CreationDialog::fitToContents()
{
    // Use the actual content height after wrapping and visibility changes. A
    // scroll area is only a fallback when the work area cannot fit the controls.
    const auto Available = screen()->availableGeometry();
    const auto Width = qMin(width(), Available.width() - 40);
    if (width() != Width) resize(Width, height());
    layout()->activate();
    auto* ContentLayout = bodyScroll_->widget()->layout(); ContentLayout->activate();
    // 테두리와 본문 여백을 뺀 실제 너비로 줄바꿈을 계산한다.
    const auto ContentWidth = qMax(1, bodyScroll_->contentsRect().width());
    const auto MeasureContent = [&] { return qMax(ContentLayout->minimumSize().height(), ContentLayout->hasHeightForWidth()
        ? ContentLayout->totalHeightForWidth(ContentWidth) : ContentLayout->sizeHint().height()); };
    auto ContentHeight = MeasureContent();
    const auto FrameHeight = layout()->hasHeightForWidth()
        ? layout()->totalHeightForWidth(Width) : layout()->totalSizeHint().height();
    const auto Chrome = qMax(FrameHeight - bodyScroll_->sizeHint().height(), height() - bodyScroll_->height());
    // 배율이 높아 작업 영역이 좁으면 바깥 여백부터 줄이고 표 안에서만 스크롤한다.
    const int MaxHeight = Available.height() - 8;
    if (files_->isVisible()) {
        // Keep the list's own scrolling for many entries, rather than scrolling
        // the entire form when the optional name editor is expanded.
        const auto TableHeight = qMin(files_->sizeHint().height(), files_->maximumHeight());
        const auto Limit = qBound(files_->minimumSizeHint().height(),
            MaxHeight - 2 - Chrome - (ContentHeight - TableHeight), 170);
        if (files_->maximumHeight() != Limit) {
            files_->setMaximumHeight(Limit); ContentLayout->activate(); ContentHeight = MeasureContent();
        }
    }
    const auto Height = qMin(ContentHeight + Chrome + 2, MaxHeight);
    setMinimumHeight(Height); resize(Width, Height);
    const auto Margin = qBound(0, (Available.height() - height()) / 2, 20);
    move(std::clamp(x(), Available.left() + 20, Available.right() - width() - 19),
        std::clamp(y(), Available.top() + Margin, qMax(Available.top() + Margin, Available.bottom() - height() + 1 - Margin)));
}
void CreationDialog::keyPressEvent(QKeyEvent* Event)
{
    if(Event->keyCombination()==hc::defaults::AuxiliaryShortcut("background")){Event->accept();if(queue_->isEnabled())queue_->click();return;}
    QDialog::keyPressEvent(Event);
}
void CreationDialog::remember()
{
    if (creator_ < 0 || !value_) return;
    WriteCreatorSettings(preferences_, catalog_[creator_], format_, *value_);
    auto Last = preferences_["lastCreatorByFormat"].toObject(); Last[QString::fromStdString(format_)] = QString::fromStdString(catalog_[creator_].descriptor_.id_); preferences_["lastCreatorByFormat"] = Last;
    preferences_["lastFormat"] = QString::fromStdString(format_);
    WriteComposition(preferences_, {paths_->isChecked(), recursive_->isChecked(), individual_->isChecked(), omitRoot_->isChecked()});
}
void CreationDialog::formatChanged()
{
    remember();
    const auto Previous = QString::fromStdString(format_);
    if (Previous == "7z" && encrypt_->isChecked() && encryptHeaders_->isChecked()) confirmDisclosure_ = true;
    format_ = formats_->currentData().toString().toStdString();
    if (format_ == "7z") confirmDisclosure_ = false;
    if (!Previous.isEmpty() && !sfx_->isChecked()) changeExtension(Previous);
    creators_->blockSignals(true); creators_->clear(); const auto Last = preferences_["lastCreatorByFormat"].toObject()[QString::fromStdString(format_)].toString(); int Choice = -1;
    for (size_t I = 0; I < catalog_.size(); ++I) {
        const auto& C = catalog_[I]; if (std::ranges::none_of(C.descriptor_.formats_, [&](const auto& F) { return F.format_ == format_; })) continue;
        const auto Kind = C.descriptor_.kind_; const auto Tag = Kind == ArchiveCreatorKind::Wcx ? "WCX" : Kind == ArchiveCreatorKind::DopusVfs ? "DOpus" : QObject::tr("기본 제공");
        creators_->addItem(QString::fromStdString(C.descriptor_.displayName_) + " [" + Tag + ']', int(I));
        if (Last == QString::fromStdString(C.descriptor_.id_)) Choice = creators_->count() - 1;
    }
    notice_->setText(!Last.isEmpty() && Choice < 0 ? tr("이전에 선택한 플러그인을 사용할 수 없어 다른 처리기를 선택했습니다.") : QString{});
    notice_->setVisible(!notice_->text().isEmpty());
    creators_->setCurrentIndex(Choice >= 0 ? Choice : 0); creators_->blockSignals(false); creator_ = -1; value_.reset(); creatorChanged();
}
void CreationDialog::creatorChanged()
{
    if (creator_ >= 0 && value_) WriteCreatorSettings(preferences_, catalog_[creator_], format_, *value_);
    creator_ = creators_->currentIndex() >= 0 ? creators_->currentData().toInt() : -1; value_.reset(); settingsUnsupported_ = false;
    creators_->setToolTip(creators_->currentText());
    if (creator_ >= 0) {
        auto Settings = ReadCreatorSettings(preferences_, catalog_[creator_], format_);
        if (Settings.HasValue()) value_ = std::move(Settings.Value()); else settingsUnsupported_ = Settings.Failure().category_ == ErrorCategory::Unsupported;
    }
    clearPassword();
    {
        const QSignalBlocker Encrypt(encrypt_), Headers(encryptHeaders_);
        const auto* Seven = value_ ? std::get_if<SevenZipCreateSettings>(&*value_) : nullptr;
        if (Seven && Seven->encrypt_) encrypt_->setChecked(true);
        if (format_ == "7z" && !encrypt_->isChecked()) encryptHeaders_->setChecked(!Seven || Seven->encryptHeaders_);
        else if (format_ == "7z" && Seven && Seven->encrypt_) encryptHeaders_->setChecked(Seven->encryptHeaders_);
    }
    validate();
}
QString CreationDialog::extension() const
{
    return sfx_->isChecked() ? QStringLiteral("exe") : formats_->currentData().toString();
}
void CreationDialog::changeExtension(const QString& Previous)
{
    const auto Change = [&](QString Name) {
        if (Name.endsWith('.' + Previous, Qt::CaseInsensitive)) {
            Name.chop(Previous.size());
            Name += extension();
        }
        return Name;
    };
    const QSignalBlocker NameBlock(filename_), FilesBlock(files_);
    filename_->setText(Change(filename_->text()));
    for (int Row = 0; Row < files_->rowCount(); ++Row) {
        auto* Item = files_->item(Row, 1);
        Item->setText(Change(Item->text()));
    }
}
void CreationDialog::separateChanged()
{
    separate_ = individual_->isChecked();refreshPreview();validate();
}
remote::panel::PcDestination CreationDialog::Target() const
{
    const auto Path = ResolveArchiveDestination(output_->text(), directory_);
    return resolve_.path_ ? resolve_.path_(output_->text(), Path) : remote::panel::PcDestination{{}, {}, Path};
}
QString CreationDialog::outputPath() const
{
    auto Path=Target().path_;if(Path.isEmpty()||individual_->isChecked())return Path;
    return QDir(Path).filePath(filename_->text());
}
QString CreationDialog::updateProtection()
{
    const bool On = encrypt_->isChecked(), Sfx = sfx_->isChecked(), SevenFormat = format_ == "7z";
    const bool External = value_ && std::holds_alternative<ExternalArchiveCreateSettings>(*value_);
    bool Available = value_ && std::holds_alternative<SevenZipCreateSettings>(*value_);
    bool NativeWcx = false;
    if (External && creator_ >= 0) {
        const auto& Formats = catalog_[creator_].descriptor_.formats_;
        const auto It = std::ranges::find(Formats, format_, &ArchiveCreateCapabilities::format_);
        if (It != Formats.end()) {
            Available = It->verifiedRepack_;
            NativeWcx = It->verifiedWcxPassword_;
        }
    }
    const bool SplitAvailable = Available && !External && format_ == "zipx";
    splitSize_->parentWidget()->setVisible(SplitAvailable || splitSize_->value() > 0);
    encrypt_->parentWidget()->setEnabled(Available || On);
    sfx_->parentWidget()->setEnabled((Available && SevenFormat) || Sfx);
    passwordPanel_->setVisible(On);
    passwordPanel_->setEnabled(On && Available);
    encryptHeaders_->setVisible(SevenFormat);
    protectNames_->setVisible(format_ == "zipx" && !External && formats_->findData("7z") >= 0);
    const bool Headers = On && SevenFormat && encryptHeaders_->isChecked();
    const bool Direct = On && NativeWcx && directWcx_->isChecked();
    directWcx_->setVisible(NativeWcx);
    directWcx_->setEnabled(Direct || (!Sfx && !Headers));
    confirmPublic_->setVisible(confirmDisclosure_ && !SevenFormat);
    QString Hint = SevenFormat ? (Headers ? tr("파일 목록도 비밀번호로 보호합니다.") : tr("파일 이름은 공개됩니다."))
                              : tr("ZIP 비밀번호는 공백 포함 인쇄 가능한 ASCII 1~99자입니다. 파일 이름은 공개됩니다.");
    if (format_ == "zipx" && !External) Hint = tr("ZIPX AES-256은 내용만 보호합니다. 파일 이름은 공개됩니다. 비밀번호는 인쇄 가능한 ASCII 1~99자입니다.");
    if (individual_->isChecked() && selectionCount_ > 1) Hint += tr(" 모든 결과에 같은 비밀번호를 사용합니다.");
    protectionHint_->setText(Hint);
    QString Adapter;
    if (External && !Available) Adapter = tr("7z·ZIP 보호 기능은 플러그인 관리에서 생성 지원을 다시 확인하세요.");
    else if (Direct) Adapter = tr("선택한 WCX 플러그인이 비밀번호를 받습니다. 암호화 방식은 플러그인에 따릅니다.");
    else if (External && (On || Sfx)) Adapter = tr("플러그인이 만든 임시 압축 파일은 평문일 수 있습니다. 내용을 대조한 뒤 내장 7-Zip으로 다시 압축합니다.");
    adapterHint_->setText(Adapter);
    adapterHint_->setVisible(!Adapter.isEmpty());
    if (!value_) return {};
    if (auto* Seven = std::get_if<SevenZipCreateSettings>(&*value_)) {
        Seven->encrypt_ = On;
        Seven->encryptHeaders_ = SevenFormat && encryptHeaders_->isChecked();
        if (Sfx && SevenFormat && !SupportsSfxMethod(*Seven)) return tr("자동 풀림에는 LZMA2, LZMA, PPMd, 저장 방식만 사용할 수 있습니다.");
    } else if (External) *value_ = ExternalArchiveCreateSettings{On, Headers, Direct};
    if (On && !Available) return tr("비밀번호 설정을 해제하거나 지원하는 플러그인을 선택하세요.");
    if (!SplitAvailable && splitSize_->value()) return tr("분할 크기를 ‘분할 안 함’으로 변경하거나 내장 ZIPX를 선택하세요.");
    if (Sfx && (!Available || !SevenFormat)) return tr("자동 풀림을 해제하거나 지원하는 7z 작성기를 선택하세요.");
    if (Direct && (Sfx || Headers)) return tr("자동 풀림과 파일 이름 보호를 사용하려면 WCX 직접 전달을 해제하세요.");
    if (On && confirmDisclosure_ && !SevenFormat && !confirmPublic_->isChecked()) return tr("파일 이름 공개 여부를 확인하세요.");
    return On ? CheckPassword(format_, password_, confirmation_) : QString{};
}
void CreationDialog::validate()
{
    omitRoot_->parentWidget()->setEnabled(individual_->isChecked()&&paths_->isChecked()&&(selection_.empty()||std::ranges::any_of(selection_,[](const auto& Entry){return Entry.directory_;})));
    refreshPreview();
    bool Valid = creator_ >= 0 && creator_ < int(catalog_.size()); QString Error;
    if (!Valid) Error = tr("이 형식으로 생성할 수 있는 플러그인이 없습니다.");
    else if (!checked_[creator_]) { Valid = false; Error = tr("플러그인을 확인하고 있습니다…"); }
    else if (!catalog_[creator_].available_) { Valid = false; Error = catalog_[creator_].status_; }
    if (!value_ || preferences_["schemaVersion"] != 1) { Valid = false; Error = tr("저장된 설정을 읽을 수 없습니다. 플러그인 설정을 확인하십시오."); }
    const auto ValidName=[&](const QString& Name){return IsSafeArchiveName(Name)&&QFileInfo(Name).suffix().compare(extension(),Qt::CaseInsensitive)==0;};
    if(!individual_->isChecked()||selectionCount_==1){if(!ValidName(filename_->text())){Valid=false;Error=tr("올바른 생성 파일명과 확장자를 입력하십시오.");}}
    else{std::set<QString> Names;for(int Row=0;Row<files_->rowCount();++Row){const auto Name=files_->item(Row,1)->text();if(!ValidName(Name)||!Names.insert(ArchivePathKey(Name)).second){Valid=false;Error=tr("생성 파일명이 올바르지 않거나 서로 겹칩니다.");}}}
    const ArchiveCompositionOptions Composition{paths_->isChecked(), recursive_->isChecked()};
    const bool UnknownSelection = selection_.size() < selectionCount_;
    auto At = Target();
    if (resolve_.check_ && At.error_.isEmpty()) At.error_ = resolve_.check_(At.id_, this, [this] { validate(); });
    const bool Removable = !readOnly_ && !At.same_ && (!UnknownSelection || SupportsArchiveSourceRemoval(sourceRoot_, true, Composition))
        && std::ranges::all_of(selection_, [&](const EntrySnapshot& Entry) {
            return SupportsArchiveSourceRemoval(Entry.locator_, Entry.directory_, Composition);
        });
    if (!Removable) deleteSources_->setChecked(false);
    deleteSources_->setEnabled(Removable);
    const auto RemovalHint = Removable
        ? tr("결과를 모두 검증하고 저장한 뒤 원본을 휴지통을 거치지 않고 삭제합니다.")
        : tr("파일 시스템 항목만 삭제할 수 있습니다. 폴더는 구조 보존과 하위 폴더 재귀 압축을 켜세요.");
    deleteSources_->setToolTip(RemovalHint);
    deleteSources_->parentWidget()->setToolTip(RemovalHint);
    const auto Path = outputPath();
    if (!At.error_.isEmpty()) { Valid = false; Error = At.error_; }
    else if (Path.isEmpty()) { Valid = false; Error = tr("저장할 경로를 입력하십시오."); }
    else if (!individual_->isChecked() && QFileInfo(Path).suffix().compare(extension(), Qt::CaseInsensitive)) { Valid = false; Error = tr("선택한 형식의 확장자 .%1을 사용하십시오.").arg(extension()); }
    const auto SecurityError = updateProtection();
    if (Valid && !SecurityError.isEmpty()) { Valid = false; Error = SecurityError; }
    error_->setText(Error); error_->setToolTip(Error); create_->setEnabled(Valid); queue_->setEnabled(Valid);
    configure_->setEnabled(creator_ >= 0 && checked_[creator_] && catalog_[creator_].available_ && !settingsUnsupported_
        && catalog_[creator_].descriptor_.configuration_ != ArchiveConfigurationKind::None && preferences_["schemaVersion"] == 1);
    auto Summary = value_ ? CreationSettingsSummary(*value_, format_) : tr("설정을 확인하십시오.");
    const auto Where = At.same_ ? tr("%1에서 압축합니다. 파일 내용은 내 PC로 오지 않습니다.").arg(computer_)
        : !computer_.isEmpty() ? (At.id_.isEmpty() ? tr("%1의 파일을 읽어 내 PC에서 압축합니다.").arg(computer_)
            : tr("%1의 파일을 읽어 내 PC에서 압축한 뒤 %2에 저장합니다.").arg(computer_, At.name_))
        : !At.id_.isEmpty() ? tr("내 PC에서 압축한 뒤 %1에 저장합니다.").arg(At.name_) : QString{};
    if (!Where.isEmpty()) Summary = Where + ' ' + Summary;
    summary_->setText(Summary);
}
void CreationDialog::configure()
{
    if (creator_ < 0) return;
    if (catalog_[creator_].descriptor_.configuration_ == ArchiveConfigurationKind::BuiltinDialog) {
        if (!value_) { if (format_ == "iso") value_ = hc::defaults::IsoCreation<IsoCreateSettings>(); else { auto V = hc::defaults::SevenZipCreation<SevenZipCreateSettings>(format_ != "7z"); value_ = V; } }
        auto Draft = *value_; if (EditBuiltinCreationSettings(this, format_, Draft)) { value_ = std::move(Draft); WriteCreatorSettings(preferences_, catalog_[creator_], format_, *value_); }
    } else {
        auto Result = ConfigureCreator(this, catalog_[creator_]); if (!Result.HasValue() && Result.Failure().category_ != ErrorCategory::Cancelled) hc::ui::MessageDialog::warning(this, tr("플러그인 설정"), hc::ui::ErrorText(Result.Failure()));
    }
    validate();
}
ArchiveCreateRequest CreationDialog::Request() const
{
    ArchiveCreateRequest R; R.sourceRoot_ = sourceRoot_; R.creator_ = catalog_[creator_].descriptor_; R.format_ = format_;
    const auto Path = outputPath(); R.output_ = {Path.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local, Path.toStdString()};
    R.composition_ = {paths_->isChecked(), recursive_->isChecked(), individual_->isChecked(), omitRoot_->isChecked()}; R.composition_.omitSelectedFolderRoot_ = R.composition_.OmitSelectedFolderRoot();
    if(individual_->isChecked())for(int Row=0;Row<files_->rowCount();++Row)R.outputNames_[Serialize(selection_[Row].id_)]=(selectionCount_==1?filename_->text():files_->item(Row,1)->text()).toStdString();
    R.deleteSources_ = deleteSources_->isChecked(); R.selfExtracting_ = sfx_->isChecked(); R.volumeBytes_ = uint64_t(splitSize_->value()) << 20;
    R.settings_ = *value_; R.schedule_ = ArchiveCreateSchedule::Immediate; R.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString(); return R;
}
QString CreationDialog::suggestedName() const
{
    const auto Format = extension();
    if (selection_.size() == selectionCount_ && !selection_.empty()) {
        const auto First = SuggestedArchiveName(selection_.front(),Format);
        if (std::ranges::all_of(selection_,[&](const auto& Entry){return SuggestedArchiveName(Entry,Format).compare(First,Qt::CaseInsensitive)==0;})) return First;
    }
    auto Path = QDir::fromNativeSeparators(computer_.isEmpty() ? QString::fromStdString(sourceRoot_.root_) : directory_);
    if (sourceRoot_.kind_ == LocatorKind::Archive && !sourceRoot_.nesting_.empty()) Path = QString::fromStdString(sourceRoot_.nesting_.back().entry_);
    auto Name = QFileInfo(QDir::cleanPath(Path)).fileName();
    if (Name.isEmpty()) Name = Path.size()>=2&&Path[1]==':'?tr("%1 드라이브").arg(Path.left(1).toUpper()):tr("선택 항목");
    return Name+'.'+Format;
}
void CreationDialog::refreshPreview()
{
    const bool Multiple=individual_->isChecked()&&selectionCount_>1;
    filename_->parentWidget()->setVisible(!Multiple);filenameLabel_->setVisible(!Multiple);filesToggle_->setVisible(Multiple&&!selection_.empty());
    files_->setVisible(Multiple&&filesToggle_->isChecked());
    // 다른 PC에서 각각 압축하면 그 PC가 이름을 정한다.
    if (!computer_.isEmpty()) files_->setEditTriggers(Target().same_ ? QAbstractItemView::NoEditTriggers : QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    if(files_->rowCount()!=int(selection_.size())){
        const QSignalBlocker Block(files_);files_->setRowCount(int(selection_.size()));std::set<QString> Names;
        for(int Row=0;Row<int(selection_.size());++Row){
            auto Name=SuggestedArchiveName(selection_[Row],extension());const auto Base=QFileInfo(Name).completeBaseName();unsigned Number=2;
            while(!Names.insert(ArchivePathKey(Name)).second)Name=Base+QString(" (%1).").arg(Number++)+extension();
            auto* Source=new QTableWidgetItem(QString::fromStdString(selection_[Row].name_));Source->setFlags(Source->flags()&~Qt::ItemIsEditable);files_->setItem(Row,0,Source);files_->setItem(Row,1,new QTableWidgetItem(Name));
        }
    }
    QString Name=filename_->text();
    if(Multiple)Name=files_->rowCount()?files_->item(0,1)->text():tr("선택 항목 이름별 압축 파일");
    const auto At = Target();
    auto Path = (At.id_.isEmpty() ? QString{} : At.name_ + ' ') + QDir::toNativeSeparators(QDir(At.path_).filePath(Name));if(Multiple)Path+=tr(" 외 %1개").arg(selectionCount_-1);
    preview_->setText(tr("생성 파일 %1개 · %2").arg(individual_->isChecked()?selectionCount_:1).arg(Path));preview_->setToolTip(Path);
}
CreatorRuntime CreationDialog::Creator() const { return catalog_[creator_]; }
Result<Unit> CreationDialog::SavePreferences() { remember(); return SaveCreationPreferences(settingsRepository_, preferences_); }
}
