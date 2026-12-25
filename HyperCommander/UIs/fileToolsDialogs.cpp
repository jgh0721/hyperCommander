#include "stdafx.h"
#include "fileToolsDialogs.hpp"
#include "UniqueLibs/remote/panelName.hpp"
#include "commonLibs/Qt/elidedLabel.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "permissionDialogs.hpp"
#include <fmwidgets/WrapLayout.h>
#include <QDir>
#include <QtConcurrent>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/RenameComparisonView.h>
#include <fmwidgets/SegmentedControl.h>
#include <QScreen>
#include <QShortcut>
#include "UniqueLibs/settings/appSettings.hpp"

namespace hc::ui {
namespace {
void RestoreToolGeometry(QDialog* Dialog, const QString& Key) {
    const auto Stored = settings::AppSettings().Read(settings::Section::Options).toObject()[Key].toString();
    if (!Stored.isEmpty()) Dialog->restoreGeometry(QByteArray::fromBase64(Stored.toLatin1()));
}
void SaveToolGeometry(QDialog* Dialog, const QString& Key) {
    auto& Store = settings::AppSettings(); if (Store.Editing()) return;
    auto Options = Store.Read(settings::Section::Options).toObject(); Options[Key] = QString::fromLatin1(Dialog->saveGeometry().toBase64()); Store.Put(settings::Section::Options, Options);
}
}
NewFileDialog::NewFileDialog(const QString& Folder, bool Supported, QWidget* Parent)
    : DialogShell(tr("새 파일 만들기"), Parent), folder_(Folder), supported_(Supported) {
    setObjectName("hc.newFile"); resize(680, 520);
    SetSummary(remote::panel::IsRemote(Folder) ? remote::panel::Readable(Folder) : QDir::toNativeSeparators(Folder));
    RestoreToolGeometry(this, "newFileGeometry");
    controls_ = new QWidget(this); auto* Layout = new QVBoxLayout(controls_); Layout->setContentsMargins(0,0,0,0); BodyLayout()->addWidget(controls_);
    auto* Form = new QFormLayout; Form->setRowWrapPolicy(QFormLayout::WrapLongRows); Layout->addLayout(Form);
    name_ = new QLineEdit(tr("새 파일"), this); name_->setObjectName("hc.newFile.name");
    auto* Type = new QComboBox(controls_); Type->setObjectName("hc.newFile.type"); Type->setAccessibleName(tr("파일 형식"));
    Form->addRow(tr("파일 형식(&T)"), Type); Form->addRow(tr("파일 이름(&N)"), name_);
    const auto Templates = filetools::Templates();
    for (int I = 0; I < Templates.size(); ++I) {
        const auto Detail = !Templates[I].fixedName_.isEmpty() ? Templates[I].fixedName_ : Templates[I].extension_.isEmpty() ? tr("확장자 없음") : '.' + Templates[I].extension_;
        Type->addItem(Templates[I].label_ + " · " + Detail);
        auto* Shortcut = new QShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("indexedChoice", I)), controls_);
        Shortcut->setAutoRepeat(false); connect(Shortcut, &QShortcut::activated, this, [Type,I] { Type->setCurrentIndex(I); });
    }
    open_ = new QCheckBox(tr("만든 후 텍스트 편집기로 열기(&O)"), controls_); open_->setObjectName("hc.newFile.open"); Layout->addWidget(open_);
    editor_ = new QComboBox(controls_); editor_->setObjectName("hc.newFile.editor");
    editor_->addItem(tr("메모장"), QJsonObject{{"program", QDir(qEnvironmentVariable("SystemRoot", "C:/Windows")).filePath("System32/notepad.exe")}});
    for (const auto& Value : hc::document::EditorItems(settings::AppSettings().Read(settings::Section::Editors))) {
        const auto Record = Value.toObject(); if (!Record["program"].toString().isEmpty()) editor_->addItem(Record["name"].toString(Record["program"].toString()), Record);
    }
    auto* EditorRow = new QWidget(controls_); auto* EditorForm = new QFormLayout(EditorRow); EditorForm->setContentsMargins(0,0,0,0);
    EditorForm->setRowWrapPolicy(QFormLayout::WrapLongRows); Layout->addWidget(EditorRow); EditorForm->addRow(tr("텍스트 편집기"), editor_); EditorRow->hide(); editor_->setEnabled(false);
    editor_->setToolTip(tr("설정의 편집기 목록을 사용합니다. 인자의 %FILE%를 생성된 파일 경로로 바꾸며, 토큰이 없으면 마지막 인자로 추가합니다."));
    connect(open_, &QCheckBox::toggled, editor_, &QComboBox::setEnabled);
    connect(open_, &QCheckBox::toggled, this, [this,EditorRow](bool Checked) { EditorRow->setVisible(Checked); FitToContents(); });
    bom_ = new QCheckBox(tr("UTF-8 BOM 포함(&U)"), controls_); bom_->setObjectName("hc.newFile.bom"); Layout->addWidget(bom_);
    auto* Note = new QLabel(tr("기존 파일은 덮어쓰지 않습니다. 빈 파일은 항상 0바이트로 만듭니다."), controls_); Note->setWordWrap(true); Layout->addWidget(Note);
    connect(Type, &QComboBox::currentIndexChanged, this, [this](int Index) { type_=Index; name_->setText(filetools::TemplateName(name_->text(), Index)); validate(); FitToContents(); });
    Layout->addStretch(); EnableCompactLayout(680);
    AcceptButton()->setText(tr("만들기(&S)")); connect(name_, &QLineEdit::textChanged, this, [this] { validate(); }); validate(); SetInitialInput(name_); name_->selectAll(); FitToContents();
}
void NewFileDialog::validate() {
    bom_->setEnabled(type_ != 0);
    bom_->setVisible(type_ != 0);
    const auto Error = supported_ ? filetools::NameError(name_->text()) : tr("이 위치의 새 파일 생성을 지원하지 않습니다. 압축 컨테이너의 파일 추가는 별도 구현이 필요합니다.");
    SetMessage(Error, !Error.isEmpty()); SetAcceptEnabled(!busy_ && Error.isEmpty());
}
bool NewFileDialog::OpenEditor() const { return open_->isChecked(); }
QString NewFileDialog::EditorProgram() const { return editor_->currentData().toJsonObject()["program"].toString(); }
QStringList NewFileDialog::EditorArguments() const {
    auto Arguments = QProcess::splitCommand(editor_->currentData().toJsonObject()["arguments"].toString()); bool Found = false;
    for (auto& Argument : Arguments) if (Argument.contains("%FILE%")) { Argument.replace("%FILE%", QDir::toNativeSeparators(createdPath_)); Found = true; }
    if (!Found) Arguments.append(QDir::toNativeSeparators(createdPath_)); return Arguments;
}
void NewFileDialog::SetProvider(std::shared_ptr<storage::IWritableStorage> Writer, storage::Locator Location,
    std::function<storage::Result<operations::JobHandle>(operations::PreparedJob)> Submit, std::function<void(const std::string&)> Cancel) {
    writer_ = std::move(Writer); location_ = std::move(Location); submit_ = std::move(Submit); cancel_ = std::move(Cancel);
    supported_ = bool(writer_) && bool(submit_);
    open_->setEnabled(location_.kind_ != storage::LocatorKind::Plugin);
    if (!open_->isEnabled()) open_->setChecked(false);
    validate();
}
void NewFileDialog::done(int Result) { SaveToolGeometry(this, "newFileGeometry"); QDialog::done(Result); }
void NewFileDialog::accept() {
    if (busy_ || !AcceptButton()->isEnabled()) return;
    if (submit_) {
        const auto Resolve = remote::panel::NewName(location_, settings::AppSettings().CommittedObject()["connections"].toObject());
        auto Prepared = filetools::PrepareCreate(writer_, location_, name_->text(), type_, bom_->isChecked(), {}, {}, true, Resolve);
        if (!Prepared.HasValue()) { SetMessage(hc::ui::ErrorText(Prepared.Failure()), true); return; }
        auto Submitted = submit_(std::move(Prepared.Value()));
        if (!Submitted.HasValue()) { SetMessage(hc::ui::ErrorText(Submitted.Failure()), true); return; }
        busy_ = true; controls_->setEnabled(false); SetAcceptEnabled(false); CancelButton()->setEnabled(true); SetMessage(tr("작업 관리자를 통해 파일을 만들고 있습니다…"));
        const auto Handle = Submitted.Value(); jobId_ = Handle.id_; const auto Name = name_->text(); auto* Timer = new QTimer(this);
        connect(Timer, &QTimer::timeout, this, [this, Timer, Handle, Name, Resolve] {
            if (Handle.completion_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            const auto Result = Handle.completion_.get(); Timer->stop(); Timer->deleteLater(); busy_ = false; jobId_.clear(); controls_->setEnabled(true);
            if (Result.snapshot_.state_ == operations::JobState::Completed) {
                createdPath_ = Resolve ? remote::panel::Path(*Resolve(Name)) : QDir(folder_).filePath(Name);
                QDialog::accept();
            }
            else { validate(); SetMessage(Result.snapshot_.error_ ? hc::ui::ErrorText(*Result.snapshot_.error_) : tr("생성을 취소했습니다."), true); }
        }); Timer->start(50); return;
    }
    busy_ = true; controls_->setEnabled(false); SetAcceptEnabled(false); CancelButton()->setEnabled(false); SetMessage(tr("파일을 만들고 있습니다…"));
    using Result = QPair<QString,QJsonObject>; auto* Watcher = new QFutureWatcher<Result>(this); const auto Name = name_->text();
    connect(Watcher, &QFutureWatcher<Result>::finished, this, [this, Watcher, Name] {
        const auto Result = Watcher->result(); const auto Error=Result.first; Watcher->deleteLater(); busy_ = false; controls_->setEnabled(true); CancelButton()->setEnabled(true);
        if (Error.isEmpty()) { createdPath_ = QDir(folder_).filePath(Name); QDialog::accept(); }
        else {
            validate(); SetMessage(Error, true);
            if (!Result.second.isEmpty()) {
                PermissionDialog Permission({"A06",Name,folder_,Error,Result.second},this); Permission.exec();
                if (Permission.ResultDecision()==PermissionDialog::Succeeded) { createdPath_=QDir(folder_).filePath(Name); QDialog::accept(); }
                else if (Permission.ResultDecision()==PermissionDialog::Alternate) { folder_=Permission.AlternateFolder(); SetSummary(folder_); SetMessage(tr("위치를 변경했습니다. 이름과 템플릿을 확인하고 만들기를 누르세요.")); }
            }
        }
    });
    Watcher->setFuture(QtConcurrent::run([Folder = folder_, Name, Type = type_, Bom = bom_->isChecked()] { const auto Error=filetools::Create(Folder,Name,Type,Bom); return Result{Error, Error.contains(QRegularExpression(QStringLiteral("Windows 오류 5(?![0-9])"))) ? permissions::Request("create",Folder,Name,{},Type,Bom) : QJsonObject{}}; }));
}
void NewFileDialog::reject() { if (busy_ && cancel_ && !jobId_.empty()) { cancel_(jobId_); SetMessage(tr("생성 취소를 요청했습니다. 정리 결과를 기다립니다…")); } else if (!busy_) QDialog::reject(); }
void NewFileDialog::closeEvent(QCloseEvent* Event) { if (busy_) { reject(); Event->ignore(); } else DialogShell::closeEvent(Event); }

} // namespace hc::ui
