#pragma once
#include "fileBatchOperations.hpp"
#include "commonLibs/columns/columnContracts.hpp"
#include <functional>
#include <optional>
#include <memory>

// Batch rename mask grammar (documentation/source/261209_batch_rename_mask_ux_design.rst §3).
// A mask is compiled once into a program; evaluation per row never re-parses the text.
namespace hc::filetools {
struct MaskFix { int begin_ = 0, end_ = 0; QString text_, label_; };
struct MaskDiagnostic {
    int begin_ = 0;
    bool error_ = true;
    // Unclosed "[": the editor treats it as "typing a token" while completion is open.
    bool open_ = false;
    QString message_;
    QList<MaskFix> fixes_;
};
struct MaskSpan { int begin_ = 0, length_ = 0; MaskGroup group_ = MaskGroup::Literal; };
struct MaskOptions {
    // Replace field in regex mode: $1 · \1 · $& are group references, not literal text.
    bool groups_ = false;
    // Find field: case switches ([U] …) have no meaning there.
    bool noCase_ = false;
};

struct MaskProgramData;
class MaskProgram {
public:
    bool HasError() const;
    bool IsEmpty() const;
    // Uses EXIF (exif.* columns) or the capture date; the dialog reads EXIF only when needed.
    bool UsesExif() const;
    const QList<MaskDiagnostic>& Diagnostics() const;
    const QList<MaskSpan>& Spans() const;
    // Bodies after "@" in counter tokens, e.g. "date" for [C:3@date].
    QStringList CounterKeys() const;
    // Panel column ids referenced by [=…] tokens.
    QStringList Columns() const;
    std::shared_ptr<const MaskProgramData> data_;
};

// Per-row input. counter_ is the row's counter index after ordering, pairing and exclusion.
struct MaskRow {
    const Entry* entry_ = nullptr;
    QString stem_, extension_;
    int counter_ = 0;
    int row_ = 0;
};
struct MaskEnvironment {
    QString parentName_, grandName_;
    qint64 start_ = 1, step_ = 1;
    int digits_ = 3; // 0 = automatic width
    int counterCount_ = 1;
    int dateSource_ = 0; // 0 modified · 1 captured (EXIF) · 2 created
    bool dateFallback_ = true;
    qint64 offsetSeconds_ = 0;
    QString dateFormat_ = QStringLiteral("yyyy-MM-dd");
    // @key counters: index of the row inside its key group and the largest index in any group.
    std::function<std::pair<int, int>(const QString& Key, int Row)> keyIndex_;
    // [=column] values; missing means "no value" (a warning, never an error).
    std::function<columns::CellValue(const QString& FieldId, int Row)> column_;
};
struct MaskResult {
    QList<MaskPart> parts_;
    QStringList warnings_, errors_;
    QString Text() const;
};

// Inverse of a literal-separated sequence of tag columns. Ambiguous or
// missing captures must never be interpreted as a request to clear a tag.
std::optional<QMap<QString,QString>> ParseTagMask(const QString& Mask,const QString& Stem);
QList<QPair<int,int>> NumberTracks(const QStringList& Discs,int First);
MaskProgram CompileMask(const QString& Mask, const MaskOptions& Options = {});
MaskResult EvaluateMask(const MaskProgram& Program, const MaskRow& Row, const MaskEnvironment& Environment, const QStringList* Groups = nullptr);
// Plain value of a single token body (key groups, palette samples). Empty when the body is invalid.
QString EvaluateTokenText(const QString& Body, const MaskRow& Row, const MaskEnvironment& Environment);

// Token catalogue for completion and the token palette.
struct MaskCatalogItem { QString body_, label_, group_; bool raw_ = false; };
QList<MaskCatalogItem> MaskCatalog();
// Built-in functions for completion and the signature line under a mask field.
struct MaskFunctionInfo { QString name_, signature_, label_; };
QList<MaskFunctionInfo> MaskFunctions();
// Signature of the function whose argument list holds Cursor ("Left(값, 글자 수) — 앞 n글자 · 2번째 인수"), or empty.
QString MaskFunctionHint(const QString& Text, int Cursor);
// Token body for a character range of a sample name (0-based First..Last of Count): [N3-5], [N3-], [N-4--2], [N-4-].
QString MaskRangeToken(int First, int Last, int Count, bool FromEnd);
QString MaskGroupName(MaskGroup Group);

// Counter order. Selection: the order the panel handed over (panel selection order).
enum class CounterOrder : quint8 { Selection, Display, Name, Date, Size, Manual };
enum class RenameConflict : quint8 { Block, Number, Skip };

struct RenamePlanInput {
    QList<Entry> sources_;
    QList<int> displayOrder_;   // permutation of sources_ in panel display order; empty = sources_ order
    QList<int> manualOrder_;    // used by CounterOrder::Manual
    QSet<int> excluded_;        // indices into sources_
    QHash<int, QString> manual_;
    QHash<int, QPair<QString, QString>> affix_;
    QString parentName_;        // archive root: the archive file's name
    QSet<QString> existing_;    // case-folded names that already exist in the folder
    std::function<columns::CellValue(const QString& FieldId, const Entry& Source)> column_;
};

QList<RenameRow> PlanRename(const RenamePlanInput& Input, const Rules& Rule, const std::function<bool()>& Stop = {});
// Compatibility entry point: selection order, no exclusions, no folder conflict check.
inline QList<RenameRow> Plan(const QList<Entry>& Sources, const Rules& Rule, const std::function<bool()>& Stop = {}, const QString& ParentName = {}) {
    RenamePlanInput Input; Input.sources_ = Sources; Input.parentName_ = ParentName;
    return PlanRename(Input, Rule, Stop);
}

// Example edit (§5): turn one edited row into a rule for all rows.
struct ExampleRule {
    bool ok_ = false;
    bool mask_ = false;          // true: name mask; false: regex find/replace on the mask output
    QString name_, find_, replace_, message_;
};
ExampleRule DeriveExampleRule(const Rules& Rule, const RenameRow& Row, const QString& EditedLeaf, bool AnchorRight);

// Presets saved before the grammar change keep their meaning (§3.7): brackets and $ in
// find/replace become literal escapes and unsigned [C:n] offsets become [C:+n].
QJsonObject MigrateRenamePreset(QJsonObject Preset);
}
