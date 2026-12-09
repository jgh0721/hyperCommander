#include "stdafx.h"
#include "batchRenameWidgets.hpp"
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/SegmentedControl.h>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QTextCharFormat>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace hc::ui::rename {
using filetools::MaskGroup;
using filetools::RenameRow;
using filetools::RenameStatus;

QColor GroupColor(MaskGroup Group) {
    using fm::style::Token;
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    switch (Group) {
    case MaskGroup::Name: return Colors[Token::Accent];
    case MaskGroup::Folder: return Colors[Token::Folder];
    case MaskGroup::Counter: return Colors[Token::Ok];
    case MaskGroup::Date: return Colors[Token::Warn];
    case MaskGroup::Case: return Colors[Token::Fg3];
    case MaskGroup::Meta: return Colors[Token::KImg];
    case MaskGroup::Function: return Colors[Token::KCode];
    case MaskGroup::String: return Colors[Token::KDoc];
    case MaskGroup::Escape: return Colors[Token::Fg2];
    case MaskGroup::Replace: return Colors[Token::KExe];
    case MaskGroup::Error: return Colors[Token::Danger];
    case MaskGroup::Manual: case MaskGroup::Literal: break;
    }
    return Colors[Token::Fg];
}

namespace {
// Segments are QPushButtons in a QButtonGroup, so each would stop Tab. Only the selected one does.
class SegmentKeys final : public QObject {
public:
    explicit SegmentKeys(fm::ui::SegmentedControl* Control) : QObject(Control), control_(Control) {
        Control->setProperty("hc.segmentKeys", QVariant::fromValue<QObject*>(this));
        connect(Control, &fm::ui::SegmentedControl::currentIndexChanged, this, [this] { Refresh(); });
        Refresh();
    }
    void Refresh() {
        for (int I = 0; I < control_->count(); ++I) if (auto* Button = control_->button(I)) {
            Button->setFocusPolicy(I == control_->currentIndex() ? Qt::StrongFocus : Qt::ClickFocus);
            if (!Button->property("hc.segmentKeys").toBool()) { Button->installEventFilter(this); Button->setProperty("hc.segmentKeys", true); }
        }
    }
protected:
    bool eventFilter(QObject*, QEvent* Event) override {
        if (Event->type() != QEvent::KeyPress) return false;
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->modifiers() & (Qt::AltModifier | Qt::ControlModifier | Qt::MetaModifier)) return false;
        int Delta = 0;
        if (Key->key() == Qt::Key_Left || Key->key() == Qt::Key_Up) Delta = -1;
        else if (Key->key() == Qt::Key_Right || Key->key() == Qt::Key_Down) Delta = 1;
        else return false;
        const int Next = qBound(0, control_->currentIndex() + Delta, control_->count() - 1);
        if (Next != control_->currentIndex()) control_->setCurrentIndex(Next);
        if (auto* Button = control_->button(Next)) Button->setFocus(Qt::TabFocusReason);
        return true;
    }
private:
    fm::ui::SegmentedControl* control_;
};
}

void SingleTabStop(fm::ui::SegmentedControl* Control) {
    if (auto* Existing = Control->property("hc.segmentKeys").value<QObject*>()) static_cast<SegmentKeys*>(Existing)->Refresh();
    else new SegmentKeys(Control);
}
QList<QWidget*> Segments(fm::ui::SegmentedControl* Control) {
    QList<QWidget*> List; for (int I = 0; I < Control->count(); ++I) if (auto* Button = Control->button(I)) List.append(Button);
    return List;
}

QString FormatOffset(int Seconds) {
    if (Seconds == 0) return QStringLiteral("0");
    const QChar Sign = Seconds < 0 ? '-' : '+'; const qint64 Value = qAbs(qint64(Seconds));
    if (Value % 86400 == 0) return QStringLiteral("%1%2d").arg(Sign).arg(Value / 86400);
    const auto Hours = Value / 3600, Minutes = Value % 3600 / 60, Rest = Value % 60;
    if (Rest) return QStringLiteral("%1%2:%3:%4").arg(Sign).arg(Hours).arg(Minutes, 2, 10, QChar('0')).arg(Rest, 2, 10, QChar('0'));
    return QStringLiteral("%1%2:%3").arg(Sign).arg(Hours).arg(Minutes, 2, 10, QChar('0'));
}
std::optional<int> ParseOffset(const QString& Raw) {
    const auto Text = Raw.trimmed();
    if (Text == "0") return 0;
    static const QRegularExpression Days("^([+-]?)(\\d{1,2})d$"), Clock("^([+-]?)(\\d{1,3})(?::(\\d{1,2}))?(?::(\\d{1,2}))?$");
    if (const auto M = Days.match(Text); M.hasMatch()) { const int Value = M.captured(2).toInt() * 86400; return M.captured(1) == "-" ? -Value : Value; }
    if (const auto M = Clock.match(Text); M.hasMatch()) {
        const int Minutes = M.captured(3).toInt(), Rest = M.captured(4).toInt();
        if (Minutes > 59 || Rest > 59) return std::nullopt;
        const int Value = M.captured(2).toInt() * 3600 + Minutes * 60 + Rest; return M.captured(1) == "-" ? -Value : Value;
    }
    return std::nullopt;
}
OffsetSpinBox::OffsetSpinBox(QWidget* Parent) : QSpinBox(Parent) {
    setRange(-864000, 864000); setSingleStep(60); setAccelerated(true);
    setToolTip(tr("날짜 보정: ±시:분, ±시:분:초 또는 ±일d (예: +9:00, -0:00:30, +1d)"));
}
QString OffsetSpinBox::textFromValue(int Value) const { return FormatOffset(Value); }
int OffsetSpinBox::valueFromText(const QString& Text) const { return ParseOffset(Text).value_or(value()); }
QValidator::State OffsetSpinBox::validate(QString& Text, int&) const {
    if (const auto Value = ParseOffset(Text)) return *Value >= minimum() && *Value <= maximum() ? QValidator::Acceptable : QValidator::Invalid;
    static const QRegularExpression Partial("^[+-]?\\d{0,3}(:\\d{0,2}){0,2}$|^[+-]?\\d{0,2}d?$");
    return Partial.match(Text.trimmed()).hasMatch() ? QValidator::Intermediate : QValidator::Invalid;
}

MaskEdit::MaskEdit(Kind Type, QWidget* Parent) : QLineEdit(Parent), kind_(Type) {
    popup_ = new QListWidget(this);
    popup_->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    popup_->setAttribute(Qt::WA_ShowWithoutActivating);
    popup_->setFocusPolicy(Qt::NoFocus);
    popup_->setUniformItemSizes(true);
    popup_->setObjectName(QStringLiteral("hc.rename.completion"));
    popup_->hide();
    connect(popup_, &QListWidget::itemClicked, this, [this](QListWidgetItem* Item) { popup_->setCurrentItem(Item); acceptCompletion(); });
    connect(this, &QLineEdit::textChanged, this, [this] { recompile(); if (activeOpen_ >= 0) updateCompletion(); });
    connect(this, &QLineEdit::cursorPositionChanged, this, [this] { if (activeOpen_ >= 0) updateCompletion(); emit hintChanged(); });
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { scheduleFormats(); });
    recompile();
}
void MaskEdit::SetRegex(bool Regex) { if (regex_ == Regex) return; regex_ = Regex; closeCompletion(); recompile(); }
void MaskEdit::recompile() {
    if (kind_ == Kind::Find && regex_) program_ = {};
    else program_ = filetools::CompileMask(text(), {kind_ == Kind::Replace && regex_, kind_ == Kind::Find});
    QString First;
    for (const auto& Diagnostic : program_.Diagnostics()) if (Diagnostic.error_) { First = Diagnostic.message_; break; }
    setAccessibleDescription(First);
    emit programChanged(); emit hintChanged();
    scheduleFormats();
}
void MaskEdit::scheduleFormats() {
    if (formatsPending_) return;
    formatsPending_ = true; QTimer::singleShot(0, this, [this] { applyFormats(); });
}
void MaskEdit::applyFormats() {
    formatsPending_ = false;
    // A format event carries an empty preedit: sending it mid-composition would drop the Hangul syllable.
    if (composing_) return;
    QList<QInputMethodEvent::Attribute> Attributes;
    const int Cursor = cursorPosition();
    for (const auto& Span : program_.Spans()) {
        if (Span.group_ == MaskGroup::Literal) continue;
        QTextCharFormat Format; const auto Color = GroupColor(Span.group_);
        Format.setForeground(Color);
        if (Span.group_ == MaskGroup::Error) { Format.setUnderlineStyle(QTextCharFormat::WaveUnderline); Format.setUnderlineColor(Color); }
        Attributes.append({QInputMethodEvent::TextFormat, Span.begin_ - Cursor, Span.length_, Format});
    }
    QInputMethodEvent Event(QString(), Attributes);
    applying_ = true; QCoreApplication::sendEvent(this, &Event); applying_ = false;
}
void MaskEdit::inputMethodEvent(QInputMethodEvent* Event) {
    QLineEdit::inputMethodEvent(Event);
    if (applying_) return;
    composing_ = !Event->preeditString().isEmpty();
    if (!composing_) scheduleFormats();
}
void MaskEdit::changeEvent(QEvent* Event) {
    QLineEdit::changeEvent(Event);
    if (Event->type() == QEvent::PaletteChange || Event->type() == QEvent::StyleChange || Event->type() == QEvent::FontChange) scheduleFormats();
}
void MaskEdit::ApplyFix(const filetools::MaskFix& Fix) {
    const int Size = int(text().size()), Begin = qBound(0, Fix.begin_, Size), End = qBound(Begin, Fix.end_, Size);
    setSelection(Begin, End - Begin); insert(Fix.text_); setFocus(Qt::OtherFocusReason);
}
void MaskEdit::ReplaceAll(const QString& Text) { if (Text == text()) return; selectAll(); insert(Text); }
int MaskEdit::openBracket() const {
    // An unpaired '[' before the cursor whose body so far is a plain token (not a function argument list).
    const auto Text = text(); const int Cursor = cursorPosition();
    for (int I = Cursor - 1; I >= 0; --I) {
        const auto C = Text[I];
        if (C == ']' || C == '(' || C == ')' || C == ',' || C == '"' || C == ' ') return -1;
        if (C == '[') { int Run = 0; for (int J = I; J >= 0 && Text[J] == '['; --J) ++Run; return Run % 2 ? I : -1; }
    }
    return -1;
}
void MaskEdit::InsertToken(const QString& Body, bool Raw) {
    closeCompletion();
    if (!Raw) if (const int Open = openBracket(); Open >= 0) {
        int End = cursorPosition(); if (End < text().size() && text()[End] == ']') ++End;
        setSelection(Open, End - Open);
    }
    insert(Raw ? Body : '[' + Body + ']'); setFocus(Qt::OtherFocusReason);
}
QString MaskEdit::FunctionHint() const {
    struct Frame { QString name_; int commas_ = 0; };
    QList<Frame> Stack; const auto Text = text(); bool Quote = false;
    for (int I = 0; I < cursorPosition() && I < Text.size(); ++I) {
        const auto C = Text[I];
        if (C == '"') { Quote = !Quote; continue; }
        if (Quote) continue;
        if (C == '(') { int J = I; while (J > 0 && (Text[J-1].isLetterOrNumber() || Text[J-1] == '_')) --J; Stack.append({Text.mid(J, I - J), 0}); }
        else if (C == ')') { if (!Stack.isEmpty()) Stack.removeLast(); }
        else if (C == ',' && !Stack.isEmpty()) ++Stack.last().commas_;
    }
    if (Stack.isEmpty()) return {};
    for (const auto& Function : filetools::MaskFunctions())
        if (Function.name_.compare(Stack.last().name_, Qt::CaseInsensitive) == 0)
            return tr("%1 — %2 · %3번째 인수").arg(Function.signature_, Function.label_).arg(Stack.last().commas_ + 1);
    return {};
}
bool MaskEdit::CompletionVisible() const { return popup_->isVisible(); }
void MaskEdit::OpenCompletion() {
    if (kind_ == Kind::Find && regex_) return;
    int Open = openBracket();
    if (Open < 0) { insert(QStringLiteral("[")); Open = cursorPosition() - 1; }
    activeOpen_ = Open; updateCompletion();
}
void MaskEdit::closeCompletion() { activeOpen_ = -1; popup_->hide(); }
void MaskEdit::updateCompletion() {
    const int Open = openBracket();
    if (Open < 0 || Open != activeOpen_ || (kind_ == Kind::Find && regex_) || !hasFocus()) { closeCompletion(); return; }
    const auto Prefix = text().mid(Open + 1, cursorPosition() - Open - 1);
    QList<filetools::MaskCatalogItem> Starts, Contains;
    for (const auto& Item : filetools::MaskCatalog()) {
        if (Item.raw_) continue;
        if (kind_ == Kind::Find && Item.body_.size() == 1 && QStringLiteral("ULFn").contains(Item.body_)) continue;
        if (Item.body_.startsWith(Prefix, Qt::CaseInsensitive)) Starts.append(Item);
        else if (Item.label_.contains(Prefix, Qt::CaseInsensitive) || Item.body_.contains(Prefix, Qt::CaseInsensitive)) Contains.append(Item);
    }
    auto Items = Starts + Contains; if (Items.size() > 8) Items.resize(8);
    popup_->clear();
    if (Items.isEmpty()) { popup_->hide(); return; }
    for (const auto& Item : Items) {
        auto* Row = new QListWidgetItem(QStringLiteral("[%1]   %2").arg(Item.body_, Item.label_), popup_);
        Row->setData(Qt::UserRole, Item.body_); Row->setData(Qt::UserRole + 1, Item.raw_); Row->setToolTip(Item.group_);
    }
    popup_->setCurrentRow(0);
    const int Width = qMax(280, popup_->sizeHintForColumn(0) + 28);
    popup_->resize(Width, popup_->sizeHintForRow(0) * popup_->count() + 2 * popup_->frameWidth() + 2);
    QPoint At = mapToGlobal(QPoint(cursorRect().left(), height()));
    if (const auto* Screen = screen()) {
        const auto Area = Screen->availableGeometry();
        At.setX(qBound(Area.left(), At.x(), Area.right() - popup_->width()));
        if (At.y() + popup_->height() > Area.bottom()) At.setY(mapToGlobal(QPoint(0, 0)).y() - popup_->height());
    }
    popup_->move(At); popup_->show(); popup_->raise();
}
void MaskEdit::acceptCompletion() {
    auto* Item = popup_->currentItem(); const int Open = activeOpen_;
    closeCompletion();
    if (!Item || Open < 0) return;
    const auto Body = Item->data(Qt::UserRole).toString(); const bool Raw = Item->data(Qt::UserRole + 1).toBool();
    int End = cursorPosition(); if (!Raw && End < text().size() && text()[End] == ']') ++End;
    setSelection(Open, End - Open); insert(Raw ? Body : '[' + Body + ']');
}
bool MaskEdit::event(QEvent* Event) {
    if (Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress) {
        auto* Key = static_cast<QKeyEvent*>(Event); const int K = Key->key();
        const bool Popup = CompletionVisible() && (K == Qt::Key_Tab || K == Qt::Key_Backtab || K == Qt::Key_Escape || K == Qt::Key_Return
            || K == Qt::Key_Enter || K == Qt::Key_Up || K == Qt::Key_Down || K == Qt::Key_PageUp || K == Qt::Key_PageDown);
        const bool Own = Key->modifiers() == Qt::ControlModifier && (K == Qt::Key_Space || ((K == Qt::Key_Up || K == Qt::Key_Down) && !recent_.isEmpty()));
        if (Popup || Own) {
            if (Event->type() == QEvent::ShortcutOverride) { Event->accept(); return true; }
            keyPressEvent(Key); return true;
        }
    }
    return QLineEdit::event(Event);
}
void MaskEdit::keyPressEvent(QKeyEvent* Event) {
    const int K = Event->key();
    if (CompletionVisible()) {
        const int Count = popup_->count(), Row = popup_->currentRow();
        switch (K) {
        case Qt::Key_Up: popup_->setCurrentRow((Row + Count - 1) % Count); Event->accept(); return;
        case Qt::Key_Down: popup_->setCurrentRow((Row + 1) % Count); Event->accept(); return;
        case Qt::Key_PageUp: popup_->setCurrentRow(0); Event->accept(); return;
        case Qt::Key_PageDown: popup_->setCurrentRow(Count - 1); Event->accept(); return;
        case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Tab: acceptCompletion(); Event->accept(); return;
        case Qt::Key_Escape: case Qt::Key_Backtab: closeCompletion(); Event->accept(); return;
        default: break;
        }
    }
    if (Event->modifiers() == Qt::ControlModifier && K == Qt::Key_Space) { OpenCompletion(); Event->accept(); return; }
    if (Event->modifiers() == Qt::ControlModifier && (K == Qt::Key_Up || K == Qt::Key_Down) && !recent_.isEmpty()) {
        recentAt_ = qBound(0, recentAt_ + (K == Qt::Key_Up ? 1 : -1), int(recent_.size()) - 1);
        ReplaceAll(recent_[recentAt_]); Event->accept(); return;
    }
    QLineEdit::keyPressEvent(Event);
    if (Event->text() == QStringLiteral("[") && !(kind_ == Kind::Find && regex_)) {
        const int Open = openBracket();
        if (Open >= 0 && Open == cursorPosition() - 1) { activeOpen_ = Open; updateCompletion(); }
    }
}
void MaskEdit::focusInEvent(QFocusEvent* Event) { QLineEdit::focusInEvent(Event); emit hintChanged(); }
void MaskEdit::focusOutEvent(QFocusEvent* Event) { closeCompletion(); QLineEdit::focusOutEvent(Event); }

namespace {
QString Leaf(const QString& Path) { return Path.mid(qMax(Path.lastIndexOf('/'), Path.lastIndexOf('\\')) + 1); }
}
bool PreviewModel::IsError(const RenameRow& Row) { return Row.status_ == RenameStatus::Error || Row.status_ == RenameStatus::MaskError; }
bool PreviewModel::IsChanged(const RenameRow& Row) { return Row.status_ == RenameStatus::Ok; }
bool PreviewModel::accepts(const RenameRow& Row) const {
    switch (filter_) {
    case Changed: return IsChanged(Row);
    case Errors: return IsError(Row) || Row.status_ == RenameStatus::Skipped;
    case Warnings: return !Row.warnings_.isEmpty();
    case Unchanged: return Row.status_ == RenameStatus::Unchanged || Row.status_ == RenameStatus::Excluded;
    default: return true;
    }
}
void PreviewModel::rebuild() {
    visible_.clear(); visible_.reserve(rows_.size());
    for (int I = 0; I < rows_.size(); ++I) if (accepts(rows_[I])) visible_.append(I);
    // Source index -> visible row, for selection restore after every plan.
    int Largest = -1; for (const auto& Row : rows_) Largest = qMax(Largest, Row.sourceIndex_);
    rowOf_.fill(-1, Largest + 1);
    for (int I = 0; I < visible_.size(); ++I) if (const int Source = rows_[visible_[I]].sourceIndex_; Source >= 0) rowOf_[Source] = I;
}
void PreviewModel::SetRows(QList<RenameRow> Rows) {
    beginResetModel(); rows_ = std::move(Rows); counts_.fill(0);
    for (const auto& Row : rows_) {
        ++counts_[All];
        if (IsChanged(Row)) ++counts_[Changed];
        if (IsError(Row) || Row.status_ == RenameStatus::Skipped) ++counts_[Errors];
        if (!Row.warnings_.isEmpty()) ++counts_[Warnings];
        if (Row.status_ == RenameStatus::Unchanged || Row.status_ == RenameStatus::Excluded) ++counts_[Unchanged];
    }
    // Only the longest names decide one line or two; measuring every row on each plan is too slow for 100,000.
    const auto Length = [](const QString& Path) { return Path.size() - qMax(Path.lastIndexOf('/'), Path.lastIndexOf('\\')) - 1; };
    qsizetype Longest = 0; longest_.clear();
    for (const auto& Row : rows_) Longest = qMax(Longest, qMax(Length(Row.source_.path_), Length(Row.target_)));
    for (const auto& Row : rows_) {
        for (const auto* Path : {&Row.source_.path_, &Row.target_}) if (Length(*Path) * 4 >= Longest * 3) longest_.append(Leaf(*Path));
        if (longest_.size() > 200) break;
    }
    rebuild(); endResetModel();
}
void PreviewModel::SetFilter(Filter Value) { if (Value == filter_) return; beginResetModel(); filter_ = Value; rebuild(); endResetModel(); }
void PreviewModel::SetPaired(bool Paired) {
    if (Paired == paired_) return; paired_ = Paired;
    emit headerDataChanged(Qt::Horizontal, Original, Original);
    if (!visible_.isEmpty()) emit dataChanged(index(0, Original), index(int(visible_.size()) - 1, Original));
}
void PreviewModel::SetDateSource(int Source, int OffsetSeconds) {
    dateSource_ = Source; offset_ = OffsetSeconds;
    emit headerDataChanged(Qt::Horizontal, Date, Date);
    if (!visible_.isEmpty()) emit dataChanged(index(0, Date), index(int(visible_.size()) - 1, Date));
}
const RenameRow* PreviewModel::At(int Row) const { return Row >= 0 && Row < visible_.size() ? &rows_[visible_[Row]] : nullptr; }
int PreviewModel::RowOfSource(int Source) const { return Source >= 0 && Source < rowOf_.size() ? rowOf_[Source] : -1; }
int PreviewModel::NameWidth(const QFontMetrics& Metrics) const {
    int Width = 0; for (const auto& Name : longest_) Width = qMax(Width, Metrics.horizontalAdvance(Name));
    return Width;
}
namespace {
QString StatusText(const RenameRow& Row) {
    switch (Row.status_) {
    case RenameStatus::Ok: {
        auto Warnings = Row.warnings_; QString Text = Row.numbered_ ? QObject::tr("번호 붙임") : QObject::tr("정상");
        Warnings.removeAll(QObject::tr("충돌 → 번호 붙임"));
        if (!Warnings.isEmpty()) Text += " · " + Warnings.join(QStringLiteral(" · "));
        return Text;
    }
    case RenameStatus::Unchanged: return Row.warnings_.isEmpty() ? QObject::tr("변경 없음") : QObject::tr("변경 없음 · %1").arg(Row.warnings_.join(QStringLiteral(" · ")));
    case RenameStatus::Excluded: return QObject::tr("제외");
    case RenameStatus::Skipped: return QObject::tr("건너뜀 · %1").arg(Row.error_);
    case RenameStatus::Error: case RenameStatus::MaskError: break;
    }
    return Row.error_;
}
QString ProposedLeaf(const RenameRow& Row) { return Row.status_ == RenameStatus::Skipped || Row.status_ == RenameStatus::Excluded ? Leaf(Row.source_.path_) : Leaf(Row.target_); }
}
QVariant PreviewModel::data(const QModelIndex& Index, int Role) const {
    const auto* Row = At(Index.row()); if (!Row) return {};
    using fm::style::Token;
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    const int Column = Index.column();
    if (Role == SourceRole) return Row->sourceIndex_;
    if (Role == ManualRole) return Row->manual_;
    if (Role == Qt::CheckStateRole && Column == Include) return Row->status_ == RenameStatus::Excluded ? Qt::Unchecked : Qt::Checked;
    if (Role == Qt::DisplayRole || Role == Qt::EditRole) {
        switch (Column) {
        case Order: return QString::number(visible_[Index.row()] + 1);
        case Original: return paired_ ? Leaf(Row->source_.path_) + QStringLiteral("\n  ↳ ") + ProposedLeaf(*Row) : Leaf(Row->source_.path_);
        case Proposed: return ProposedLeaf(*Row);
        case Size: return Row->source_.directory_ ? tr("폴더") : QLocale().formattedDataSize(qint64(Row->source_.size_));
        case Date: {
            const auto& E = Row->source_;
            const auto Value = dateSource_ == 1 ? E.captured_ : dateSource_ == 2 ? E.created_ : E.modified_;
            return Value.isValid() ? QLocale().toString(Value.addSecs(offset_), QLocale::ShortFormat) : QString();
        }
        case Status: return StatusText(*Row);
        default: return {};
        }
    }
    if (Role == Qt::ToolTipRole) {
        QStringList Lines;
        if (Column == Include) Lines.append(tr("이번 이름 바꾸기에 포함 · Space로 빼기"));
        if (!Row->error_.isEmpty()) Lines.append(Row->error_);
        Lines.append(Row->warnings_);
        if (Row->manual_) Lines.append(tr("직접 입력한 이름 (규칙을 바꿔도 유지)"));
        if (Lines.isEmpty()) Lines.append(data(Index, Qt::DisplayRole).toString());
        return Lines.join('\n');
    }
    if (Role == Qt::ForegroundRole) {
        if (IsError(*Row)) return Colors[Token::Danger];
        if (Row->status_ == RenameStatus::Excluded || Row->status_ == RenameStatus::Skipped) return Colors[Token::Fg3];
        if (Column == Status && !Row->warnings_.isEmpty()) return Colors[Token::Warn];
        return {};
    }
    if (Role == Qt::BackgroundRole && IsError(*Row)) return Colors[Token::DangerBg];
    if (Role == Qt::FontRole && Column == Proposed && Row->manual_) { QFont Font; Font.setItalic(true); return Font; }
    if (Role == Qt::TextAlignmentRole && Column == Order) return int(Qt::AlignRight | Qt::AlignVCenter);
    return {};
}
QVariant PreviewModel::headerData(int Section, Qt::Orientation Orientation, int Role) const {
    if (Orientation != Qt::Horizontal) return {};
    if (Role == Qt::ToolTipRole) {
        if (Section == Order) return tr("번호 순서 바꾸기");
        if (Section == Original) return tr("이름순으로 번호 매기기");
        if (Section == Include) return tr("체크를 풀면 이번 이름 바꾸기에서 빠지고 번호를 차지하지 않습니다.");
        return {};
    }
    if (Role != Qt::DisplayRole) return {};
    switch (Section) {
    case Include: return QString();
    case Order: return tr("순서 ▾");
    case Original: return paired_ ? tr("원래 이름 → 새 이름") : tr("원래 이름 ↕");
    case Proposed: return tr("새 이름");
    case Size: return tr("크기");
    case Date: return dateSource_ == 1 ? tr("촬영 날짜") : dateSource_ == 2 ? tr("만든 날짜") : tr("수정 날짜");
    case Status: return tr("상태");
    default: return {};
    }
}
Qt::ItemFlags PreviewModel::flags(const QModelIndex& Index) const {
    auto Flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (Index.column() == Include) Flags |= Qt::ItemIsUserCheckable;
    if (Index.column() == Proposed) if (const auto* Row = At(Index.row()); Row && Row->status_ != RenameStatus::Excluded) Flags |= Qt::ItemIsEditable;
    return Flags;
}
bool PreviewModel::setData(const QModelIndex& Index, const QVariant& Value, int Role) {
    const auto* Row = At(Index.row()); if (!Row) return false;
    if (Index.column() == Include && Role == Qt::CheckStateRole) { emit excludeToggled(Row->sourceIndex_); return true; }
    if (Index.column() == Proposed && Role == Qt::EditRole) {
        const auto List = Value.toList(); if (List.size() != 2) return false;
        const auto Text = List[0].toString(); if (Text.isEmpty() || Text == ProposedLeaf(*Row)) return false;
        emit edited(Row->sourceIndex_, Text, List[1].toInt()); return true;
    }
    return false;
}

namespace {
void DrawParts(QPainter* Painter, const RenameRow& Row, const QRect& Rect, QFont Font, bool Selected, const QPalette& Palette, const QString& Lead) {
    QList<filetools::MaskPart> Parts;
    if (!Lead.isEmpty()) Parts.append({Lead, MaskGroup::Literal});
    if (Row.status_ == RenameStatus::Skipped || Row.status_ == RenameStatus::Excluded) Parts.append({Leaf(Row.source_.path_), MaskGroup::Literal});
    else {
        Parts.append(Row.nameParts_);
        if (!Row.extParts_.isEmpty()) { Parts.append({QStringLiteral("."), MaskGroup::Literal}); Parts.append(Row.extParts_); }
    }
    const auto Muted = fm::style::ThemeManager::instance().colors()[fm::style::Token::Fg3];
    const bool Dim = Row.status_ == RenameStatus::Skipped || Row.status_ == RenameStatus::Excluded;
    const QFontMetrics Plain(Font); const int Ellipsis = Plain.horizontalAdvance(QStringLiteral("…"));
    int X = Rect.left();
    for (int I = 0; I < Parts.size(); ++I) {
        const auto& Part = Parts[I]; if (Part.text_.isEmpty()) continue;
        QFont PartFont = Font; PartFont.setItalic(Part.group_ == MaskGroup::Manual); Painter->setFont(PartFont);
        const QFontMetrics Metrics(PartFont);
        QColor Color = Selected ? Palette.color(QPalette::HighlightedText) : Dim ? Muted : Part.group_ == MaskGroup::Literal || Part.group_ == MaskGroup::Manual ? Palette.color(QPalette::Text) : GroupColor(Part.group_);
        Painter->setPen(Color);
        const int Width = Metrics.horizontalAdvance(Part.text_);
        const bool Last = I + 1 == Parts.size();
        if (X + Width > Rect.right() - (Last ? 0 : Ellipsis)) {
            const auto Shown = Metrics.elidedText(Part.text_, Qt::ElideRight, qMax(0, Rect.right() - X));
            Painter->drawText(QRect(X, Rect.top(), Rect.right() - X, Rect.height()), Qt::AlignLeft | Qt::AlignVCenter, Shown.endsWith(QStringLiteral("…")) ? Shown : Shown + QStringLiteral("…"));
            return;
        }
        Painter->drawText(QRect(X, Rect.top(), Width + 1, Rect.height()), Qt::AlignLeft | Qt::AlignVCenter, Part.text_);
        X += Width;
    }
}
}
void PreviewDelegate::paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const {
    const auto* Model = qobject_cast<const PreviewModel*>(Index.model());
    const bool Colored = Model && (Index.column() == PreviewModel::Proposed || (Index.column() == PreviewModel::Original && Model->Paired()));
    const auto* Row = Model ? Model->At(Index.row()) : nullptr;
    if (!Colored || !Row) { QStyledItemDelegate::paint(Painter, Option, Index); return; }
    QStyleOptionViewItem Item(Option); initStyleOption(&Item, Index); Item.text.clear();
    const auto* Widget = Item.widget; auto* Style = Widget ? Widget->style() : QApplication::style();
    Style->drawControl(QStyle::CE_ItemViewItem, &Item, Painter, Widget);
    const auto Rect = Style->subElementRect(QStyle::SE_ItemViewItemText, &Item, Widget).adjusted(3, 0, -3, 0);
    const bool Selected = Item.state & QStyle::State_Selected;
    Painter->save(); Painter->setClipRect(Rect);
    if (Index.column() == PreviewModel::Original) {
        const int Line = QFontMetrics(Item.font).height(), Top = Rect.top() + (Rect.height() - 2 * Line) / 2;
        Painter->setFont(Item.font);
        Painter->setPen(Selected ? Item.palette.color(QPalette::HighlightedText) : Item.palette.color(QPalette::Text));
        Painter->drawText(QRect(Rect.left(), Top, Rect.width(), Line), Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(Item.font).elidedText(Leaf(Row->source_.path_), Qt::ElideMiddle, Rect.width()));
        DrawParts(Painter, *Row, QRect(Rect.left(), Top + Line, Rect.width(), Line), Item.font, Selected, Item.palette, QStringLiteral("  ↳ "));
    } else DrawParts(Painter, *Row, Rect, Item.font, Selected, Item.palette, {});
    Painter->restore();
}
QSize PreviewDelegate::sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const { return QStyledItemDelegate::sizeHint(Option, Index); }
QWidget* PreviewDelegate::createEditor(QWidget* Parent, const QStyleOptionViewItem& Option, const QModelIndex& Index) const {
    if (Index.column() != PreviewModel::Proposed) return QStyledItemDelegate::createEditor(Parent, Option, Index);
    auto* Editor = new QLineEdit(Parent); Editor->setObjectName(QStringLiteral("hc.rename.exampleEditor"));
    Editor->setToolTip(tr("Enter 모든 행 (왼쪽 기준) · Shift+Enter 모든 행 (오른쪽 기준) · Ctrl+Enter 이 행만 · Esc 취소"));
    return Editor;
}
void PreviewDelegate::setEditorData(QWidget* Editor, const QModelIndex& Index) const {
    auto* Line = qobject_cast<QLineEdit*>(Editor); if (!Line) { QStyledItemDelegate::setEditorData(Editor, Index); return; }
    const auto Text = Index.data(Qt::EditRole).toString(); Line->setText(Text);
    const auto Dot = Text.lastIndexOf('.'); Line->setSelection(0, Dot > 0 ? int(Dot) : int(Text.size()));
}
void PreviewDelegate::setModelData(QWidget* Editor, QAbstractItemModel* Model, const QModelIndex& Index) const {
    auto* Line = qobject_cast<QLineEdit*>(Editor); if (!Line) { QStyledItemDelegate::setModelData(Editor, Model, Index); return; }
    Model->setData(Index, QVariantList{Line->text(), Line->property("hc.mode").toInt()}, Qt::EditRole);
}
bool PreviewDelegate::eventFilter(QObject* Object, QEvent* Event) {
    if (Event->type() == QEvent::KeyPress) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter)
            Object->setProperty("hc.mode", Key->modifiers() & Qt::ControlModifier ? 2 : Key->modifiers() & Qt::ShiftModifier ? 1 : 0);
    }
    return QStyledItemDelegate::eventFilter(Object, Event);
}

PreviewView::PreviewView(QWidget* Parent) : QTableView(Parent), model_(new PreviewModel(this)) {
    setModel(model_); setItemDelegate(new PreviewDelegate(this));
    setSelectionBehavior(SelectRows); setSelectionMode(SingleSelection); setEditTriggers(NoEditTriggers);
    setWordWrap(false); setTextElideMode(Qt::ElideMiddle); setAlternatingRowColors(false);
    verticalHeader()->hide(); verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    auto* Header = horizontalHeader(); Header->setSectionsClickable(true); Header->setHighlightSections(false);
    Header->setSectionResizeMode(QHeaderView::Interactive);
    Header->setSectionResizeMode(PreviewModel::Original, QHeaderView::Stretch); Header->setSectionResizeMode(PreviewModel::Proposed, QHeaderView::Stretch);
    Header->setSectionResizeMode(PreviewModel::Include, QHeaderView::Fixed);
    setColumnWidth(PreviewModel::Include, 28); setColumnWidth(PreviewModel::Order, 64); setColumnWidth(PreviewModel::Size, 84);
    setColumnWidth(PreviewModel::Date, 128); setColumnWidth(PreviewModel::Status, 180);
    connect(Header, &QHeaderView::sectionClicked, this, [this, Header](int Section) {
        if (Section == PreviewModel::Original) emit nameOrderRequested();
        else if (Section == PreviewModel::Order) emit orderMenuRequested(Header->mapToGlobal(QPoint(Header->sectionViewportPosition(Section), Header->height())));
    });
    connect(this, &QAbstractItemView::doubleClicked, this, [this](const QModelIndex& Index) {
        if (Index.isValid() && Index.column() != PreviewModel::Include) edit(Index.sibling(Index.row(), PreviewModel::Proposed));
    });
    connect(selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] { emit currentSourceChanged(CurrentSource()); });
    connect(model_, &QAbstractItemModel::modelReset, this, [this] { updatePaired(); });
    updatePaired();
}
void PreviewView::SetMode(int Mode) { mode_ = Mode; updatePaired(); }
void PreviewView::updatePaired() {
    // Between the rules and token panels the list is narrow (about 540 px at 1150 px): size, then date give way
    // before the names go to two lines. Two lines leave one name column, so they may come back then.
    constexpr int SizeWidth = 84, DateWidth = 128;
    const int Names = model_->NameWidth(fontMetrics()) + 16;
    const int Base = viewport()->width() - columnWidth(PreviewModel::Include) - columnWidth(PreviewModel::Order) - columnWidth(PreviewModel::Status);
    const auto Room = [&](bool Size, bool Date) { return Base - (Size ? SizeWidth : 0) - (Date ? DateWidth : 0); };
    bool Paired = mode_ == 1, Size = true, Date = true;
    const int Need = Paired ? Names : 2 * Names;
    if (Room(true, true) < Need) {
        Size = false;
        if (Room(false, true) < Need) {
            Date = false;
            if (mode_ == 2 && Room(false, false) < 2 * Names) { Paired = true; Date = Room(false, true) >= Names; Size = Date && Room(true, true) >= Names; }
        }
    }
    setColumnHidden(PreviewModel::Size, !Size); setColumnHidden(PreviewModel::Date, !Date);
    if (Size) setColumnWidth(PreviewModel::Size, qMax(columnWidth(PreviewModel::Size), SizeWidth));
    if (Date) setColumnWidth(PreviewModel::Date, qMax(columnWidth(PreviewModel::Date), DateWidth));
    model_->SetPaired(Paired); setColumnHidden(PreviewModel::Proposed, Paired);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() * (Paired ? 2 : 1) + 12);
}
void PreviewView::resizeEvent(QResizeEvent* Event) { QTableView::resizeEvent(Event); updatePaired(); }
int PreviewView::CurrentSource() const { const auto Index = currentIndex(); return Index.isValid() ? Index.data(PreviewModel::SourceRole).toInt() : -1; }
void PreviewView::SelectSource(int Source, bool Scroll) {
    const int Row = model_->RowOfSource(Source); if (Row < 0) return;
    const auto Index = model_->index(Row, PreviewModel::Original);
    selectionModel()->setCurrentIndex(Index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (Scroll) scrollTo(Index);
}
void PreviewView::keyPressEvent(QKeyEvent* Event) {
    const auto Index = currentIndex(); const auto Mods = Event->modifiers() & ~Qt::KeypadModifier;
    if (Index.isValid() && Event->key() == Qt::Key_Space && Mods == Qt::NoModifier) {
        model_->setData(Index.sibling(Index.row(), PreviewModel::Include), Qt::Unchecked, Qt::CheckStateRole); Event->accept(); return;
    }
    if (Index.isValid() && (Event->key() == Qt::Key_Up || Event->key() == Qt::Key_Down) && Mods == Qt::AltModifier) {
        emit moveRequested(CurrentSource(), Event->key() == Qt::Key_Up ? -1 : 1); Event->accept(); return;
    }
    if (Index.isValid() && Event->key() == Qt::Key_F4 && Mods == Qt::NoModifier) { edit(Index.sibling(Index.row(), PreviewModel::Proposed)); Event->accept(); return; }
    if ((Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) && Mods == Qt::NoModifier && state() != EditingState) { emit returnRequested(); Event->accept(); return; }
    QTableView::keyPressEvent(Event);
}

RangePicker::RangePicker(QWidget* Parent) : QWidget(Parent) {
    setFocusPolicy(Qt::StrongFocus); setObjectName(QStringLiteral("hc.rename.range"));
    QSizePolicy Policy(QSizePolicy::Preferred, QSizePolicy::Preferred); Policy.setHeightForWidth(true); setSizePolicy(Policy);
    setAccessibleName(tr("범위 선택: 화살표로 글자를 고르고 Shift로 넓힙니다"));
}
void RangePicker::SetSample(const QString& Stem, const QList<int>& Lengths) {
    QStringList Chars; const auto Points = Stem.toUcs4();
    for (const auto Point : Points) Chars.append(QString::fromUcs4(&Point, 1));
    if (Chars != chars_) { chars_ = Chars; anchor_ = caret_ = -1; updateGeometry(); }
    lengths_ = Lengths; update(); emit changed();
}
void RangePicker::SetFromEnd(bool FromEnd) { fromEnd_ = FromEnd; update(); emit changed(); }
int RangePicker::cellWidth() const { int Width = 18; for (const auto& C : chars_) Width = qMax(Width, fontMetrics().horizontalAdvance(C) + 8); return Width; }
QSize RangePicker::sizeHint() const { return {240, minimumSizeHint().height()}; }
QSize RangePicker::minimumSizeHint() const {
    const int Width = qMax(1, width()), Cell = cellWidth(), PerRow = qMax(1, (Width - 2) / Cell);
    const int Rows = qMax(1, int((chars_.size() + PerRow - 1) / PerRow));
    return {Cell * 4, Rows * (fontMetrics().height() * 2 + 6) + 2};
}
int RangePicker::cellAt(const QPoint& Point) const {
    const int Cell = cellWidth(), PerRow = qMax(1, (width() - 2) / Cell), Height = fontMetrics().height() * 2 + 6;
    const int Column = Point.x() / Cell, Row = Point.y() / Height;
    if (Column >= PerRow) return -1;
    const int I = Row * PerRow + Column; return I >= 0 && I < chars_.size() ? I : -1;
}
QString RangePicker::Token() const {
    if (anchor_ < 0 || caret_ < 0 || chars_.isEmpty()) return {};
    const int First = qMin(anchor_, caret_), Last = qMax(anchor_, caret_), Count = int(chars_.size());
    if (!fromEnd_) {
        if (First == Last) return QStringLiteral("N%1").arg(First + 1);
        if (Last == Count - 1) return QStringLiteral("N%1-").arg(First + 1);
        return QStringLiteral("N%1-%2").arg(First + 1).arg(Last + 1);
    }
    const int Start = -(Count - First), End = -(Count - Last);
    if (First == Last) return QStringLiteral("N%1").arg(Start);
    if (End == -1) return QStringLiteral("N%1-").arg(Start);
    return QStringLiteral("N%1-%2").arg(Start).arg(End);
}
int RangePicker::EmptyRows() const {
    if (anchor_ < 0 || caret_ < 0) return 0;
    const int First = qMin(anchor_, caret_), Last = qMax(anchor_, caret_), Count = int(chars_.size());
    int Empty = 0;
    for (const int Length : lengths_) if (fromEnd_ ? Length < Count - Last : Length <= First) ++Empty;
    return Empty;
}
void RangePicker::paintEvent(QPaintEvent*) {
    QPainter Painter(this); using fm::style::Token;
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    const int Cell = cellWidth(), PerRow = qMax(1, (width() - 2) / Cell), Line = fontMetrics().height(), Height = Line * 2 + 6;
    const int First = qMin(anchor_, caret_), Last = qMax(anchor_, caret_), Count = int(chars_.size());
    QFont Small = font(); Small.setPointSizeF(qMax(6.0, font().pointSizeF() * 0.75));
    if (chars_.isEmpty()) { Painter.setPen(Colors[Token::Fg3]); Painter.drawText(rect(), Qt::AlignCenter, tr("미리보기에서 행을 고르세요")); return; }
    for (int I = 0; I < Count; ++I) {
        const QRect Box((I % PerRow) * Cell + 1, (I / PerRow) * Height + 1, Cell - 2, Height - 2);
        const bool In = anchor_ >= 0 && I >= First && I <= Last;
        Painter.setPen(I == caret_ && hasFocus() ? Colors[Token::Focus] : Colors[Token::Line]);
        Painter.setBrush(In ? Colors[Token::AccentSoft] : Colors[Token::Field]);
        Painter.drawRoundedRect(Box, 3, 3);
        Painter.setPen(Colors[Token::Fg]); Painter.setFont(font());
        Painter.drawText(QRect(Box.left(), Box.top() + 2, Box.width(), Line), Qt::AlignCenter, chars_[I]);
        Painter.setPen(Colors[Token::Fg3]); Painter.setFont(Small);
        Painter.drawText(QRect(Box.left(), Box.top() + Line + 2, Box.width(), Line), Qt::AlignCenter, QString::number(fromEnd_ ? -(Count - I) : I + 1));
    }
}
void RangePicker::mousePressEvent(QMouseEvent* Event) {
    const int I = cellAt(Event->position().toPoint()); if (I < 0) return;
    if (!(Event->modifiers() & Qt::ShiftModifier) || anchor_ < 0) anchor_ = I;
    caret_ = I; update(); emit changed();
}
void RangePicker::mouseMoveEvent(QMouseEvent* Event) {
    if (!(Event->buttons() & Qt::LeftButton)) return;
    const int I = cellAt(Event->position().toPoint()); if (I < 0 || I == caret_) return;
    caret_ = I; update(); emit changed();
}
void RangePicker::keyPressEvent(QKeyEvent* Event) {
    if (chars_.isEmpty()) { QWidget::keyPressEvent(Event); return; }
    const int Count = int(chars_.size()); int Next = caret_ < 0 ? 0 : caret_;
    switch (Event->key()) {
    case Qt::Key_Left: Next = qMax(0, Next - (caret_ < 0 ? 0 : 1)); break;
    case Qt::Key_Right: Next = qMin(Count - 1, Next + (caret_ < 0 ? 0 : 1)); break;
    case Qt::Key_Home: Next = 0; break;
    case Qt::Key_End: Next = Count - 1; break;
    case Qt::Key_Return: case Qt::Key_Enter: if (!Token().isEmpty()) emit insertRequested(); Event->accept(); return;
    default: QWidget::keyPressEvent(Event); return;
    }
    if (!(Event->modifiers() & Qt::ShiftModifier) || anchor_ < 0) anchor_ = Next;
    caret_ = Next; update(); emit changed(); Event->accept();
}
void RangePicker::focusInEvent(QFocusEvent* Event) { QWidget::focusInEvent(Event); update(); }
void RangePicker::focusOutEvent(QFocusEvent* Event) { QWidget::focusOutEvent(Event); update(); }

TokenPalette::TokenPalette(QWidget* Parent) : QWidget(Parent) {
    auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(6);
    filter_ = new QLineEdit(this); filter_->setObjectName(QStringLiteral("hc.rename.tokenFilter")); filter_->setPlaceholderText(tr("토큰 찾기"));
    filter_->setClearButtonEnabled(true); filter_->setAccessibleName(tr("토큰 찾기")); Layout->addWidget(filter_);
    tree_ = new QTreeWidget(this); tree_->setObjectName(QStringLiteral("hc.rename.tokens")); tree_->setColumnCount(2);
    tree_->setHeaderLabels({tr("토큰"), tr("이 행 값")}); tree_->setRootIsDecorated(false); tree_->setUniformRowHeights(true);
    tree_->setAccessibleName(tr("토큰 목록: Enter 넣기, Ctrl+Enter 넣고 머물기")); tree_->header()->setStretchLastSection(true);
    tree_->setColumnWidth(0, 150); Layout->addWidget(tree_, 1);
    auto* RangeTitle = new QLabel(tr("범위 선택 (선택한 행의 이름)"), this); Layout->addWidget(RangeTitle);
    range_ = new RangePicker(this); Layout->addWidget(range_);
    auto* Row = new QHBoxLayout; Layout->addLayout(Row);
    fromEnd_ = new QCheckBox(tr("뒤에서 세기"), this); fromEnd_->setObjectName(QStringLiteral("hc.rename.rangeFromEnd")); Row->addWidget(fromEnd_);
    Row->addStretch();
    insert_ = new QPushButton(tr("넣기"), this); insert_->setObjectName(QStringLiteral("hc.rename.rangeInsert")); insert_->setAutoDefault(false); insert_->setEnabled(false); Row->addWidget(insert_);
    rangeInfo_ = new QLabel(this); rangeInfo_->setObjectName(QStringLiteral("hc.rename.rangeInfo")); rangeInfo_->setWordWrap(true); Layout->addWidget(rangeInfo_);
    RangeTitle->setBuddy(range_);
    connect(filter_, &QLineEdit::textChanged, this, [this] { refill(); });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* Item) {
        if (Item && Item->parent()) emit insertRequested(Item->data(0, Qt::UserRole).toString(), Item->data(0, Qt::UserRole + 1).toBool(), false);
    });
    connect(range_, &RangePicker::changed, this, [this] { updateRange(); });
    connect(range_, &RangePicker::insertRequested, this, [this] { if (!range_->Token().isEmpty()) emit insertRequested(range_->Token(), false, false); });
    connect(fromEnd_, &QCheckBox::toggled, range_, &RangePicker::SetFromEnd);
    connect(insert_, &QPushButton::clicked, this, [this] { if (!range_->Token().isEmpty()) emit insertRequested(range_->Token(), false, false); });
    tree_->installEventFilter(this); filter_->installEventFilter(this);
    refill(); updateRange();
}
void TokenPalette::refill() {
    tree_->clear(); const auto Needle = filter_->text().trimmed();
    QHash<QString, QTreeWidgetItem*> Groups; QTreeWidgetItem* First = nullptr;
    for (const auto& Item : filetools::MaskCatalog()) {
        const auto Shown = Item.raw_ ? Item.body_ : '[' + Item.body_ + ']';
        if (!Needle.isEmpty() && !Shown.contains(Needle, Qt::CaseInsensitive) && !Item.label_.contains(Needle, Qt::CaseInsensitive)) continue;
        auto*& Group = Groups[Item.group_];
        if (!Group) {
            Group = new QTreeWidgetItem(tree_, {Item.group_}); Group->setFirstColumnSpanned(true); Group->setFlags(Qt::ItemIsEnabled);
            QFont Bold = Group->font(0); Bold.setBold(true); Group->setFont(0, Bold); Group->setExpanded(true);
        }
        auto* Child = new QTreeWidgetItem(Group, {Shown});
        Child->setToolTip(0, Item.label_); Child->setData(0, Qt::UserRole, Item.body_); Child->setData(0, Qt::UserRole + 1, Item.raw_);
        Child->setData(0, Qt::AccessibleTextRole, Shown + ' ' + Item.label_);
        if (!First) First = Child;
    }
    tree_->expandAll(); if (First) tree_->setCurrentItem(First);
    refreshValues();
}
void TokenPalette::refreshValues() {
    filetools::MaskRow Row; Row.entry_ = &entry_;
    const QFileInfo File(entry_.path_);
    Row.stem_ = entry_.directory_ ? File.fileName() : File.completeBaseName(); Row.extension_ = entry_.directory_ ? QString() : File.suffix();
    for (int G = 0; G < tree_->topLevelItemCount(); ++G) {
        auto* Group = tree_->topLevelItem(G);
        for (int C = 0; C < Group->childCount(); ++C) {
            auto* Child = Group->child(C);
            const auto Body = Child->data(0, Qt::UserRole).toString(); const bool Raw = Child->data(0, Qt::UserRole + 1).toBool();
            const auto Value = !sampled_ ? QString() : Raw ? (Body == "[[" ? QStringLiteral("[") : QStringLiteral("]")) : filetools::EvaluateTokenText(Body, Row, environment_);
            Child->setText(1, Value); Child->setToolTip(1, Value);
            Child->setText(0, (Raw ? Body : '[' + Body + ']') + QStringLiteral("  ") + Child->toolTip(0));
        }
    }
}
void TokenPalette::SetSample(const filetools::Entry& Entry, const filetools::MaskEnvironment& Environment, const QList<int>& StemLengths) {
    // Every plan and every selection change land here; recompute the ~45 values only when the sample changed.
    const auto Key = QStringList{Entry.path_, QString::number(Entry.captured_.toMSecsSinceEpoch()), QString::number(Entry.modified_.toMSecsSinceEpoch()),
        Entry.cameraModel_, Entry.lensModel_, Environment.parentName_, Environment.grandName_, Environment.dateFormat_,
        QStringLiteral("%1/%2/%3/%4/%5/%6/%7/%8").arg(Environment.start_).arg(Environment.step_).arg(Environment.digits_).arg(Environment.counterCount_)
            .arg(Environment.dateSource_).arg(Environment.dateFallback_).arg(Environment.offsetSeconds_).arg(StemLengths.size())}.join(QChar(0x1f));
    if (Key == sampleKey_) return;
    sampleKey_ = Key;
    entry_ = Entry; environment_ = Environment; sampled_ = !Entry.path_.isEmpty(); refreshValues();
    const QFileInfo File(Entry.path_);
    range_->SetSample(Entry.directory_ ? File.fileName() : File.completeBaseName(), StemLengths);
}
void TokenPalette::updateRange() {
    const auto Token = range_->Token(); insert_->setEnabled(!Token.isEmpty());
    if (Token.isEmpty()) { rangeInfo_->setText(tr("글자 칸을 끌거나 화살표 · Shift로 고르세요.")); return; }
    const int Empty = range_->EmptyRows();
    rangeInfo_->setText(Empty ? tr("[%1] · 이름이 짧아 비는 행 %2개").arg(Token).arg(Empty) : tr("[%1] · 모든 행에 값이 있습니다").arg(Token));
}
bool TokenPalette::eventFilter(QObject* Object, QEvent* Event) {
    if (Event->type() != QEvent::KeyPress) return QWidget::eventFilter(Object, Event);
    const auto* Key = static_cast<QKeyEvent*>(Event);
    const bool Enter = Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter;
    if (Object == filter_ && (Key->key() == Qt::Key_Down || Enter)) {
        auto* Current = tree_->currentItem();
        if (!Current || !Current->parent()) for (int G = 0; G < tree_->topLevelItemCount() && (!Current || !Current->parent()); ++G)
            if (tree_->topLevelItem(G)->childCount()) Current = tree_->topLevelItem(G)->child(0);
        if (!Current || !Current->parent()) return false;
        tree_->setCurrentItem(Current);
        if (Enter) emit insertRequested(Current->data(0, Qt::UserRole).toString(), Current->data(0, Qt::UserRole + 1).toBool(), Key->modifiers() & Qt::ControlModifier);
        else tree_->setFocus(Qt::OtherFocusReason);
        return true;
    }
    if (Object == tree_ && Enter) {
        if (auto* Current = tree_->currentItem(); Current && Current->parent())
            emit insertRequested(Current->data(0, Qt::UserRole).toString(), Current->data(0, Qt::UserRole + 1).toBool(), Key->modifiers() & Qt::ControlModifier);
        return true;
    }
    return QWidget::eventFilter(Object, Event);
}
}
