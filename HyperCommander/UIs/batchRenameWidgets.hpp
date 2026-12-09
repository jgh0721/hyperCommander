#pragma once
#include "UniqueLibs/renameMask.hpp"
#include <QAbstractTableModel>
#include <QLineEdit>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QWidget>
#include <array>
#include <optional>

class QListWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QPushButton;
class QCheckBox;
namespace fm::ui { class SegmentedControl; }

// Presentation pieces of the batch rename dialog. Planning stays in renameMask (UniqueLibs).
namespace hc::ui::rename {
QColor GroupColor(filetools::MaskGroup Group);
// A segmented control stops Tab once, on its selected segment; arrows move and select.
void SingleTabStop(fm::ui::SegmentedControl* Control);
// Every segment, in order, for the dialog's tab chain (only the selected one takes Tab focus).
QList<QWidget*> Segments(fm::ui::SegmentedControl* Control);

// "+1:30" · "-0:00:05" · "+2d". Seconds; nullopt when the text is not an offset.
QString FormatOffset(int Seconds);
std::optional<int> ParseOffset(const QString& Text);
class OffsetSpinBox final : public QSpinBox {
public:
    explicit OffsetSpinBox(QWidget* Parent = nullptr);
protected:
    QString textFromValue(int Value) const override;
    int valueFromText(const QString& Text) const override;
    QValidator::State validate(QString& Text, int& Position) const override;
};

// Mask, extension, find and replace fields: token colours, wavy error underline, completion.
class MaskEdit final : public QLineEdit {
    Q_OBJECT
public:
    enum class Kind { Mask, Find, Replace };
    explicit MaskEdit(Kind Type, QWidget* Parent = nullptr);
    // Find with regex is a plain regular expression; replace with regex accepts $n groups.
    void SetRegex(bool Regex);
    const filetools::MaskProgram& Program() const { return program_; }
    void SetRecent(const QStringList& Recent) { recent_ = Recent; recentAt_ = -1; }
    // One undo step each.
    void ApplyFix(const filetools::MaskFix& Fix);
    void InsertToken(const QString& Body, bool Raw);
    void ReplaceAll(const QString& Text);
    // Signature of the function whose argument list holds the cursor, or empty.
    QString FunctionHint() const;
    bool CompletionVisible() const;
    void OpenCompletion();
    QListWidget* CompletionList() const { return popup_; }
Q_SIGNALS:
    void programChanged();
    void hintChanged();
protected:
    bool event(QEvent* Event) override;
    void keyPressEvent(QKeyEvent* Event) override;
    void focusInEvent(QFocusEvent* Event) override;
    void focusOutEvent(QFocusEvent* Event) override;
    void inputMethodEvent(QInputMethodEvent* Event) override;
    void changeEvent(QEvent* Event) override;
private:
    void recompile();
    void scheduleFormats();
    void applyFormats();
    void updateCompletion();
    void acceptCompletion();
    void closeCompletion();
    int openBracket() const;
    Kind kind_;
    bool regex_ = false, composing_ = false, applying_ = false, formatsPending_ = false;
    int activeOpen_ = -1;
    filetools::MaskProgram program_;
    QListWidget* popup_ = nullptr;
    QStringList recent_;
    int recentAt_ = -1;
};

// Rows of the plan in counter order, filtered by the chips above the list.
class PreviewModel final : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Include, Order, Original, Proposed, Size, Date, Status, ColumnCount };
    enum Filter { All, Changed, Errors, Warnings, Unchanged, FilterCount };
    static constexpr int PartsRole = Qt::UserRole + 1, SourceRole = Qt::UserRole + 2, ManualRole = Qt::UserRole + 3;
    explicit PreviewModel(QObject* Parent = nullptr) : QAbstractTableModel(Parent) {}
    void SetRows(QList<filetools::RenameRow> Rows);
    void SetFilter(Filter Value);
    Filter CurrentFilter() const { return filter_; }
    void SetPaired(bool Paired);
    bool Paired() const { return paired_; }
    void SetDateSource(int Source, int OffsetSeconds);
    const QList<filetools::RenameRow>& Rows() const { return rows_; }
    const filetools::RenameRow* At(int Row) const;
    int RowOfSource(int Source) const;
    int Count(Filter Value) const { return counts_[Value]; }
    static bool IsError(const filetools::RenameRow& Row);
    static bool IsChanged(const filetools::RenameRow& Row);
    // Widest original or new name, for the automatic one-line/two-line choice.
    int NameWidth(const QFontMetrics& Metrics) const;
    int rowCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : int(visible_.size()); }
    int columnCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : ColumnCount; }
    QVariant data(const QModelIndex& Index, int Role) const override;
    QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override;
    Qt::ItemFlags flags(const QModelIndex& Index) const override;
    bool setData(const QModelIndex& Index, const QVariant& Value, int Role) override;
Q_SIGNALS:
    void excludeToggled(int Source);
    // Mode 0 all rows (left anchor) · 1 all rows (right anchor) · 2 this row only.
    void edited(int Source, const QString& Leaf, int Mode);
private:
    bool accepts(const filetools::RenameRow& Row) const;
    void rebuild();
    QList<filetools::RenameRow> rows_;
    QList<int> visible_, rowOf_;
    QStringList longest_;
    std::array<int, FilterCount> counts_{};
    Filter filter_ = All;
    bool paired_ = false;
    int dateSource_ = 0, offset_ = 0;
};

class PreviewDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override;
    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override;
    QWidget* createEditor(QWidget* Parent, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override;
    void setEditorData(QWidget* Editor, const QModelIndex& Index) const override;
    void setModelData(QWidget* Editor, QAbstractItemModel* Model, const QModelIndex& Index) const override;
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
};

class PreviewView final : public QTableView {
    Q_OBJECT
public:
    explicit PreviewView(QWidget* Parent = nullptr);
    PreviewModel* Model() const { return model_; }
    // 0 one line · 1 two lines · 2 automatic.
    void SetMode(int Mode);
    int CurrentSource() const;
    void SelectSource(int Source, bool Scroll = true);
Q_SIGNALS:
    void moveRequested(int Source, int Delta);
    void returnRequested();
    void currentSourceChanged(int Source);
    void orderMenuRequested(const QPoint& Global);
    void nameOrderRequested();
protected:
    void keyPressEvent(QKeyEvent* Event) override;
    void resizeEvent(QResizeEvent* Event) override;
private:
    void updatePaired();
    PreviewModel* model_;
    int mode_ = 2;
};

// Characters of the selected row's name as cells; a dragged range becomes a [N…] token.
class RangePicker final : public QWidget {
    Q_OBJECT
public:
    explicit RangePicker(QWidget* Parent = nullptr);
    void SetSample(const QString& Stem, const QList<int>& Lengths);
    void SetFromEnd(bool FromEnd);
    bool FromEnd() const { return fromEnd_; }
    QString Token() const;
    int EmptyRows() const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
Q_SIGNALS:
    void changed();
    void insertRequested();
protected:
    void paintEvent(QPaintEvent* Event) override;
    void mousePressEvent(QMouseEvent* Event) override;
    void mouseMoveEvent(QMouseEvent* Event) override;
    void keyPressEvent(QKeyEvent* Event) override;
    void focusInEvent(QFocusEvent* Event) override;
    void focusOutEvent(QFocusEvent* Event) override;
private:
    int cellAt(const QPoint& Point) const;
    int cellWidth() const;
    QStringList chars_;
    QList<int> lengths_;
    int anchor_ = -1, caret_ = -1;
    bool fromEnd_ = false;
};

// Token groups with values for the selected row; insertion goes to the last mask field.
class TokenPalette final : public QWidget {
    Q_OBJECT
public:
    explicit TokenPalette(QWidget* Parent = nullptr);
    void SetSample(const filetools::Entry& Entry, const filetools::MaskEnvironment& Environment, const QList<int>& StemLengths);
    QLineEdit* Filter() const { return filter_; }
    QTreeWidget* Tree() const { return tree_; }
    RangePicker* Range() const { return range_; }
    QCheckBox* FromEnd() const { return fromEnd_; }
    QPushButton* InsertRange() const { return insert_; }
Q_SIGNALS:
    void insertRequested(const QString& Body, bool Raw, bool Stay);
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    void refill();
    void refreshValues();
    void updateRange();
    QLineEdit* filter_;
    QTreeWidget* tree_;
    RangePicker* range_;
    QCheckBox* fromEnd_;
    QPushButton* insert_;
    QLabel* rangeInfo_;
    filetools::Entry entry_;
    filetools::MaskEnvironment environment_;
    bool sampled_ = false;
    QString sampleKey_;
};
}
