#include "stdafx.h"
#include "registryEditors.hpp"

/// 모듈
/// UIs
#include "registryPathCaret.hpp"
#include "registryDetailLayout.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmwidgets/ValueInputs.h>
#include <fmwidgets/ContentStack.h>
#include <fmwidgets/HexBufferEditor.h>
#include <fmwidgets/DataInterpreter.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Button.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScopedValueRollback>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcRegistryEditors, "hc.ui.registryEditors")

namespace hc::registry {
RegistryValueEditor::RegistryValueEditor(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.registry.valueEditor");
    auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(0, 0, 0, 0);
    heading_ = new fm::ui::Label({}, fm::ui::Label::Meta, this); Layout->addWidget(heading_);
    heading_->setObjectName("hc.registry.heading");
    heading_->setTextFormat(Qt::PlainText); heading_->setWordWrap(true);
    pages_ = new fm::ui::ContentStack(this); Layout->addWidget(pages_);
    text_ = new fm::ui::TextField(this); text_->setObjectName("hc.registry.text"); text_->setMonospace(true); text_->setMaxLength(int(WinRegistryBackend::MaxValueBytes / 2));
    fm::style::bindMonoFont(text_, 3);
    multi_ = new fm::ui::MultilineField(this); multi_->setObjectName("hc.registry.multi");
    number_ = new fm::ui::UnsignedNumberEdit(this); number_->setObjectName("hc.registry.number");
    fm::style::bindMonoFont(number_->editor(), 3);
    number_->editor()->setTextMargins(6, 0, 6, 0);
    auto* BinaryPage = new QWidget(this); auto* BinaryLayout = new QVBoxLayout(BinaryPage); BinaryLayout->setContentsMargins(0, 0, 0, 0);
    hex_ = new fm::ui::HexBufferEditor(BinaryPage); hex_->setObjectName("hc.registry.hex"); BinaryLayout->addWidget(hex_, 1);
    auto* Mode = new fm::ui::Label(tr("16진 숫자를 입력 · Ins: 삽입 / 덮어쓰기 · 현재 덮어쓰기"), fm::ui::Label::Help, BinaryPage); BinaryLayout->addWidget(Mode);
    connect(hex_, &fm::ui::HexBufferEditor::insertModeChanged, Mode, [Mode](bool Insert) { Mode->setText(Insert ? tr("16진 숫자를 입력 · Ins: 삽입 / 덮어쓰기 · 현재 삽입") : tr("16진 숫자를 입력 · Ins: 삽입 / 덮어쓰기 · 현재 덮어쓰기")); });
    interpreter_ = new fm::ui::DataInterpreter(BinaryPage); BinaryLayout->addWidget(interpreter_);
    path_ = new hc::ui::PathListEditor(this);
    for (QWidget* PageWidget : std::initializer_list<QWidget*>{text_, multi_, number_, BinaryPage, path_})
        pages_->addWidget(PageWidget);
    expanded_ = new fm::ui::Label({}, fm::ui::Label::Help, this); expanded_->setTextFormat(Qt::PlainText); expanded_->setWordWrap(true); Layout->addWidget(expanded_);
    warning_ = new fm::ui::Label({}, fm::ui::Label::Help, this); warning_->setTextFormat(Qt::PlainText); warning_->setWordWrap(true); Layout->addWidget(warning_);
    save_ = new fm::ui::Button(tr("저장"), this); save_->setObjectName("hc.registry.save");
    cancel_ = new fm::ui::Button(tr("취소"), this); cancel_->setObjectName("hc.registry.cancel");
    hc::ui::ValueEditorActions(Layout, save_, cancel_);
    const auto Caret = [this] { if (!loading_ && loaded_) emit caretChanged(); };
    for (auto* Field : path_->findChildren<QLineEdit*>()) connect(Field, &QLineEdit::cursorPositionChanged, this, Caret);
    connect(text_, &QLineEdit::cursorPositionChanged, this, Caret);
    connect(number_->editor(), &QLineEdit::cursorPositionChanged, this, Caret);
    connect(multi_, &QPlainTextEdit::cursorPositionChanged, this, Caret);
    connect(hex_, &fm::ui::HexBufferEditor::cursorChanged, this, Caret);
    connect(text_, &QLineEdit::textChanged, this, [this] { changed(); });
    connect(multi_, &QPlainTextEdit::textChanged, this, [this] { changed(); });
    connect(number_, &fm::ui::UnsignedNumberEdit::draftChanged, this, [this] { changed(); });
    connect(hex_, &fm::ui::HexBufferEditor::dataChanged, this, [this] { interpreter_->setData(hex_->data(), hex_->cursorOffset()); changed(); });
    connect(hex_, &fm::ui::HexBufferEditor::cursorChanged, this, [this](qsizetype Offset) { interpreter_->setData(hex_->data(), Offset); });
    connect(hex_, &fm::ui::HexBufferEditor::editRejected, this, &RegistryValueEditor::ShowError);
    connect(path_, &hc::ui::PathListEditor::ModifiedChanged, this, [this] { changed(); });
    connect(save_, &QPushButton::clicked, this, [this] {
        const auto Value = Draft(); if (busy_ || !IsModified() || !Value) return;
        emit SaveRequested(expected_.value_or(original_), Value.value);
    });
    connect(cancel_, &QPushButton::clicked, this, [this] { if (!busy_) { Discard(); emit CancelRequested(); } });
    SetBusy(false);
}
bool RegistryValueEditor::SetValue(const RegistryValue& Value, bool PathValue)
{
    if (busy_ || IsModified() || Value.bytes.size() > fm::ui::HexBufferEditor::MaximumBytes) return false;
    const QScopedValueRollback Loading(loading_, true);
    expected_.reset(); original_ = Value; loaded_ = true; pathValue_ = PathValue;
    const auto TextValue = RegistryValueCodec::DecodeText(Value);
    const auto NumberValue = RegistryValueCodec::DecodeNumber(Value);
    QString Warning;
    if ((Value.type == REG_SZ || Value.type == REG_EXPAND_SZ || Value.type == REG_MULTI_SZ) && TextValue.lossless) {
        if (PathValue && Value.type != REG_MULTI_SZ && path_->SetValue(TextValue.text)) page_ = Path;
        else if (Value.type == REG_MULTI_SZ) { page_ = Multi; multi_->setPlainText(TextValue.text); }
        else { page_ = Text; text_->setText(TextValue.text); }
    } else if (NumberValue) {
        page_ = Number; number_->setBitWidth(Value.type == REG_QWORD ? 64 : 32); number_->setValue(NumberValue.value);
    } else {
        page_ = Binary; hex_->setData(Value.bytes); interpreter_->setData(Value.bytes);
        Warning = Value.Warning();
        if (Warning.isEmpty() && (Value.type == REG_SZ || Value.type == REG_EXPAND_SZ || Value.type == REG_MULTI_SZ)) Warning = TextValue.warning;
    }
    heading_->setText(tr("%1 · 형식 %2 · %3바이트").arg(Value.name.isEmpty() ? tr("(기본값)") : Value.name).arg(Value.type).arg(Value.bytes.size()));
    warning_->setText(Warning); warning_->setVisible(!Warning.isEmpty());
    expanded_->clear(); expanded_->setVisible(Value.type == REG_EXPAND_SZ && page_ == Text);
    pages_->setCurrentIndex(page_);
    hc::ui::FitValueEditor(pages_, page_ == Multi || page_ == Binary || page_ == Path);
    hc::ui::EnableValueSave(save_, false); cancel_->setEnabled(true);
    emit ModifiedChanged(false);
    if (Value.type == REG_EXPAND_SZ && page_ == Text) emit ExpansionRequested(text_->text());
    return true;
}
RegistryResult<RegistryValue> RegistryValueEditor::Draft() const
{
    if (!loaded_) return {{}, ERROR_INVALID_STATE};
    RegistryResult<QByteArray> Encoded;
    switch (page_) {
    case Text: Encoded = RegistryValueCodec::EncodeText(original_.type, text_->text()); break;
    case Multi: Encoded = RegistryValueCodec::EncodeText(original_.type, multi_->toPlainText()); break;
    case Number: {
        const auto Value = number_->value(); if (!Value) return {{}, ERROR_INVALID_DATA};
        Encoded = RegistryValueCodec::EncodeNumber(original_.type, *Value); break;
    }
    case Binary: Encoded = {hex_->data()}; break;
    case Path: Encoded = RegistryValueCodec::EncodeText(original_.type, path_->Value()); break;
    }
    if (!Encoded) return {{}, Encoded.error};
    return {{original_.name, original_.type, Encoded.value}};
}
bool RegistryValueEditor::IsModified() const
{
    if (!loaded_ || loading_) return false;
    const auto Value = Draft();
    return !Value || Value.value != (expected_ ? *expected_ : original_);
}
QJsonObject RegistryValueEditor::CaptureInput() const
{
    const auto& Before = expected_ ? *expected_ : original_;
    QJsonObject Input{{"name", original_.name}, {"type", qint64(original_.type)}, {"pathValue", pathValue_},
        {"before", QString::fromLatin1(Before.bytes.toBase64())}, {"beforeType", qint64(Before.type)}, {"page", int(page_)}};
    // 숫자를 다 치지 않았거나 여러 줄의 마지막 줄이 비어 있어도 입력한 그대로 보관한다.
    switch (page_) {
    case Text: Input["text"] = text_->text(); Input["cursor"] = text_->cursorPosition(); break;
    case Number:
        Input["text"] = number_->draft(); Input["radix"] = number_->radix();
        Input["cursor"] = number_->editor()->cursorPosition(); break;
    case Multi: Input["text"] = multi_->toPlainText(); Input["cursor"] = multi_->textCursor().position(); break;
    case Binary:
        Input["bytes"] = QString::fromLatin1(hex_->data().toBase64()); Input["cursor"] = qint64(hex_->cursorOffset());
        Input["insert"] = hex_->isInsertMode(); break;
    case Path: Input["text"] = path_->Value(); Input["caret"] = hc::ui::CapturePathCaret(path_); break;
    }
    if (expected_) Input["initial"] = QString::fromLatin1(original_.bytes.toBase64());
    return Input;
}
bool RegistryValueEditor::RestoreInput(const QJsonObject& Input)
{
    if (busy_ || IsModified() || !Input["name"].isString() || !Input["before"].isString()) return false;
    const auto Bytes = QByteArray::fromBase64Encoding(Input["initial"].toString(Input["before"].toString()).toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!Bytes || !SetValue({Input["name"].toString(), quint32(Input["type"].toInteger()), Bytes.decoded}, Input["pathValue"].toBool())
        || Input["page"].toInt(-1) != page_) return false;
    const auto TextValue = Input["text"].toString();
    const int Cursor = std::clamp(Input["cursor"].toInt(), 0, int(TextValue.size()));
    if (page_ != Binary && !Input["text"].isString()) return false;
    {
        const QScopedValueRollback Guard(loading_, true);
        switch (page_) {
        case Text: text_->setText(TextValue); text_->setCursorPosition(Cursor); break;
        case Number:
            number_->setRadix(Input["radix"].toInt() == 10 ? 10 : 16);
            number_->setDraft(TextValue); number_->editor()->setCursorPosition(Cursor); break;
        case Multi: {
            multi_->setPlainText(TextValue); auto Position = multi_->textCursor();
            Position.setPosition(Cursor); multi_->setTextCursor(Position); break;
        }
        case Binary: {
            if (!Input["bytes"].isString()) return false;
            const auto Data = QByteArray::fromBase64Encoding(Input["bytes"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!Data || !hex_->setData(Data.decoded)) return false;
            hex_->setInsertMode(Input["insert"].toBool()); hex_->setCursorOffset(Input["cursor"].toInteger()); break;
        }
        case Path:
            if (!path_->SetValue(TextValue)) return false;
            hc::ui::RestorePathCaret(path_, Input["caret"].toObject()); break;
        }
        if (Input.contains("initial"))
            expected_ = RegistryValue{original_.name, quint32(Input["beforeType"].toInteger()), QByteArray::fromBase64(Input["before"].toString().toLatin1())};
    }
    changed(); return true;
}
void RegistryValueEditor::Rebase(const RegistryValue& Current)
{
    // 형식까지 바뀐 경우에도 고치던 형식으로 편집하고, 실제 저장 직전에는 새로 확인한 값과 비교한다.
    expected_ = Current; changed();
}
void RegistryValueEditor::SetBusy(bool Busy)
{
    busy_ = Busy; pages_->setEnabled(!Busy); cancel_->setEnabled(loaded_ && !Busy);
    hc::ui::EnableValueSave(save_, !Busy && IsModified() && bool(Draft()));
}
void RegistryValueEditor::SetPathResolver(hc::ui::PathResolver Resolver) { path_->SetResolver(std::move(Resolver)); }
void RegistryValueEditor::SetExpandedText(const QString& Expanded, const QString& Warning)
{
    expanded_->setText(Warning.isEmpty() ? tr("→ %1").arg(Expanded) : Warning);
}
void RegistryValueEditor::Discard()
{
    if (busy_ || !loaded_) return;
    const auto Original = expected_.value_or(original_); loaded_ = false; SetValue(Original, pathValue_);
}
void RegistryValueEditor::AcceptSaved(const RegistryValue& Saved)
{
    busy_ = false; loaded_ = false; SetValue(Saved, pathValue_); SetBusy(false);
}
void RegistryValueEditor::ShowError(const QString& Error) { warning_->setText(Error); warning_->setVisible(!Error.isEmpty()); }
void RegistryValueEditor::FocusEditor()
{
    if (page_ == Number) number_->editor()->setFocus();
    else if (page_ == Binary) hex_->setFocus();
    else pages_->currentWidget()->setFocus();
}
void RegistryValueEditor::changed()
{
    if (loading_) return;
    hc::ui::EnableValueSave(save_, !busy_ && IsModified() && bool(Draft())); emit ModifiedChanged(IsModified());
    if (original_.type == REG_EXPAND_SZ && page_ == Text) emit ExpansionRequested(text_->text());
}
}
