#include "renameMask.hpp"
#include "errorPresentation.hpp"
#include "commonLibs/columns/builtInColumns.hpp"
#include <QCollator>
#include <optional>
#include <vector>

namespace hc::filetools {

std::optional<QMap<QString,QString>> ParseTagMask(const QString& Mask,const QString& Stem)
{
    static const QRegularExpression Token(QStringLiteral(R"(\[=(tag\.[a-zA-Z0-9.]+)\])"));
    if (Stem.isEmpty() || Mask.isEmpty() || Mask.size()>1024) return {};
    QMap<QString,QString> Values;
    QString Field;
    qsizetype Start=0,At=0;
    auto Matches=Token.globalMatch(Mask);
    while (Matches.hasNext()) {
        const auto Match=Matches.next();
        const auto Literal=Mask.mid(Start,Match.capturedStart()-Start);
        if (Literal.contains('[') || Literal.contains(']')) return {};
        if (Field.isEmpty()) {
            if (!Stem.startsWith(Literal)) return {};
            At=Literal.size();
        } else {
            if (Literal.isEmpty()) return {};
            const auto End=Stem.indexOf(Literal,At);
            if (End<=At) return {};
            Values.insert(Field,Stem.mid(At,End-At));
            At=End+Literal.size();
        }
        Field=Match.captured(1);
        if (Values.contains(Field)) return {};
        Start=Match.capturedEnd();
    }
    const auto Suffix=Mask.mid(Start);
    if (Field.isEmpty() || Suffix.contains('[') || Suffix.contains(']') ||
        !Stem.endsWith(Suffix) || Stem.size()-Suffix.size()<=At) return {};
    Values.insert(Field,Stem.mid(At,Stem.size()-Suffix.size()-At));
    return Values;
}

QList<QPair<int,int>> NumberTracks(const QStringList& Discs,int First)
{
    if (First<1 || Discs.size()>INT_MAX-First) return {};
    QHash<QString,int> Counts,Next;
    for (const auto& Disc : Discs) ++Counts[Disc];
    QList<QPair<int,int>> Numbers;
    for (const auto& Disc : Discs) Numbers.append(qMakePair(First+Next[Disc]++,First+Counts[Disc]-1));
    return Numbers;
}
namespace {
using columns::CellValue;
using columns::FieldType;
using columns::ValueState;

bool Forbidden(QChar C) { return C.unicode() < 32 || QStringLiteral("\\/:*?\"<>|").contains(C); }
int FirstForbidden(const QString& Text) { for (int I = 0; I < Text.size(); ++I) if (Forbidden(Text[I])) return I; return -1; }
// Values that contain characters a file name cannot hold are repaired, never rejected (§3.10).
QString SafeReplacement(QChar C) {
    switch (C.unicode()) {
    case '\\': case '/': case ':': case '|': return QStringLiteral("-");
    case '*': return QStringLiteral("_");
    case '"': return QStringLiteral("'");
    case '<': return QStringLiteral("(");
    case '>': return QStringLiteral(")");
    default: return {};
    }
}
QString Pad(qint64 Value, int Width) {
    const auto Text = QString::number(Value < 0 ? -Value : Value).rightJustified(Width, '0');
    return Value < 0 ? '-' + Text : Text;
}
QString TitleCase(const QString& Text) {
    QString Out = Text.toLower(); bool Start = true;
    for (int I = 0; I < Out.size(); ++I) {
        const auto C = Out[I];
        if (Start && C.isLetter()) Out[I] = C.toUpper();
        Start = C.isSpace() || QStringLiteral("_-.([").contains(C);
    }
    return Out;
}
// Positions count code points ([N2-3] of "가😀나다" is "😀나"). Names without surrogates index the QString directly.
bool Bmp(const QString& Text) { for (const QChar C : Text) if (C.isSurrogate()) return false; return true; }
QString Points(const QString& Text, qsizetype From, qsizetype Count) {
    if (From < 0) From = 0;
    if (Count <= 0) return {};
    if (Bmp(Text)) return From >= Text.size() ? QString() : Text.mid(From, Count);
    const auto All = Text.toUcs4();
    if (From >= All.size()) return {};
    const auto Part = All.mid(From, Count);
    return QString::fromUcs4(Part.constData(), Part.size());
}
qsizetype PointCount(const QString& Text) { return Bmp(Text) ? Text.size() : Text.toUcs4().size(); }

struct FunctionDef {
    QString name_, signature_, label_;
    int min_ = 1, max_ = 1;
    QList<int> numeric_;
    std::function<QString(const QStringList&)> apply_;
};
const QList<FunctionDef>& Functions() {
    static const QList<FunctionDef> List = {
        {"ToUpper", QObject::tr("ToUpper(값)"), QObject::tr("대문자로"), 1, 1, {}, [](const QStringList& A) { return A[0].toUpper(); }},
        {"ToLower", QObject::tr("ToLower(값)"), QObject::tr("소문자로"), 1, 1, {}, [](const QStringList& A) { return A[0].toLower(); }},
        {"Title", QObject::tr("Title(값)"), QObject::tr("단어 첫 글자 대문자"), 1, 1, {}, [](const QStringList& A) { return TitleCase(A[0]); }},
        {"Capitalize", QObject::tr("Capitalize(값)"), QObject::tr("첫 글자만 대문자"), 1, 1, {}, [](const QStringList& A) {
            return A[0].isEmpty() ? QString() : Points(A[0], 0, 1).toUpper() + Points(A[0], 1, PointCount(A[0])); }},
        {"Left", QObject::tr("Left(값, 글자 수)"), QObject::tr("앞 n글자"), 2, 2, {1}, [](const QStringList& A) { return Points(A[0], 0, A[1].toLongLong()); }},
        {"Right", QObject::tr("Right(값, 글자 수)"), QObject::tr("뒤 n글자"), 2, 2, {1}, [](const QStringList& A) {
            const auto N = qMax<qint64>(0, A[1].toLongLong()), L = PointCount(A[0]); return Points(A[0], qMax<qint64>(0, L - N), N); }},
        {"Mid", QObject::tr("Mid(값, 시작[, 길이])"), QObject::tr("시작(1부터, 음수는 뒤)부터 길이"), 2, 3, {1, 2}, [](const QStringList& A) {
            const auto L = PointCount(A[0]); auto S = A[1].toLongLong(); S = S > 0 ? S - 1 : L + S;
            return Points(A[0], qMax<qint64>(0, S), A.size() > 2 ? A[2].toLongLong() : L); }},
        {"Trim", QObject::tr("Trim(값[, \"지울 글자\"])"), QObject::tr("앞뒤 공백 또는 지정 글자 지우기"), 1, 2, {}, [](const QStringList& A) {
            if (A.size() < 2) return A[0].trimmed();
            auto Value = A[0]; while (!Value.isEmpty() && A[1].contains(Value.front())) Value.remove(0, 1);
            while (!Value.isEmpty() && A[1].contains(Value.back())) Value.chop(1); return Value; }},
        {"Replace", QObject::tr("Replace(값, \"찾기\", \"바꾸기\")"), QObject::tr("글자 바꾸기 (대소문자 구분)"), 3, 3, {}, [](const QStringList& A) {
            auto Value = A[0]; if (!A[1].isEmpty()) Value.replace(A[1], A[2], Qt::CaseSensitive); return Value; }},
        {"RegexReplace", QObject::tr("RegexReplace(값, \"정규식\", \"바꾸기\")"), QObject::tr("정규식 바꾸기 ($1 그룹)"), 3, 3, {}, [](const QStringList& A) {
            QRegularExpression Pattern(A[1]); if (!Pattern.isValid()) return A[0];
            static const QRegularExpression Group(QStringLiteral("\\$(\\d)")); auto After = A[2]; After.replace(Group, QStringLiteral("\\\\1"));
            auto Value = A[0]; return Value.replace(Pattern, After); }},
        {"Pad", QObject::tr("Pad(값, 너비[, \"채울 글자\"])"), QObject::tr("왼쪽을 채워 너비 맞추기"), 2, 3, {1}, [](const QStringList& A) {
            const auto Width = A[1].toLongLong(); const QString Fill = A.size() > 2 && !A[2].isEmpty() ? Points(A[2], 0, 1) : QStringLiteral("0");
            const auto Length = PointCount(A[0]); return Length >= Width ? A[0] : Fill.repeated(Width - Length) + A[0]; }},
        {"IfEmpty", QObject::tr("IfEmpty(값, 대신)"), QObject::tr("비어 있으면 대신 쓸 값"), 2, 2, {}, [](const QStringList& A) { return A[0].isEmpty() ? A[1] : A[0]; }},
        {"Nfc", QObject::tr("Nfc(값)"), QObject::tr("자모 합치기 (macOS 이름)"), 1, 1, {}, [](const QStringList& A) { return A[0].normalized(QString::NormalizationForm_C); }},
    };
    return List;
}
const FunctionDef* FindFunction(const QString& Name) {
    for (const auto& Def : Functions()) if (Def.name_.compare(Name, Qt::CaseInsensitive) == 0) return &Def;
    return nullptr;
}
const FunctionDef* NearFunction(const QString& Name) {
    const auto Head = Name.left(3);
    for (const auto& Def : Functions()) if (Def.name_.startsWith(Head, Qt::CaseInsensitive)) return &Def;
    return nullptr;
}

struct ColumnInfo { FieldType type_ = FieldType::Text; QString title_; };
std::optional<ColumnInfo> FindColumn(const QString& Id) {
    if (Id == "exif.datetaken") return ColumnInfo{FieldType::Timestamp, QObject::tr("촬영 날짜")};
    if (Id == "exif.model") return ColumnInfo{FieldType::Text, QObject::tr("카메라 모델")};
    if (Id == "exif.lens") return ColumnInfo{FieldType::Text, QObject::tr("렌즈")};
    if (columns::IsTagField(Id)) {
        if (const auto Raw = tag::ParseRawId(Id)) return ColumnInfo{FieldType::Text,Raw->name_};
        for (const auto& Field : columns::TagFields()) if (Field.id_ == Id) return ColumnInfo{Field.type_, Field.title_};
    }
    for (const auto& Field : columns::BuiltInFields()) if (Field.id_ == Id) return ColumnInfo{Field.type_, Field.title_};
    return std::nullopt;
}
bool DateLike(FieldType Type) { return Type == FieldType::Date || Type == FieldType::Time || Type == FieldType::Timestamp; }
bool Numeric(FieldType Type) { return Type == FieldType::Integer || Type == FieldType::UnsignedInteger || Type == FieldType::Real; }

enum class TokenKind { Source, Range, Count, Counter, Date, Case, Meta };
struct TokenSpec {
    TokenKind kind_ = TokenKind::Source;
    MaskGroup group_ = MaskGroup::Name;
    QChar source_;
    int a_ = 0, count_ = 0;
    std::optional<int> b_;
    std::optional<qint64> start_, step_;
    int every_ = 1, cycle_ = 0, digits_ = -1; // digits: -1 inherit, 0 automatic
    qint64 offset_ = 0;
    QString key_, format_;
    QChar case_;
    QString column_, columnFormat_;
    FieldType columnType_ = FieldType::Text;
    QString columnTitle_;
};
struct ParsedToken {
    TokenSpec spec_;
    QString error_, hint_;
    std::optional<std::pair<QString, QString>> fix_, hintFix_;
    bool literal_ = false;
};
const QHash<QChar, MaskGroup>& Sources() {
    static const QHash<QChar, MaskGroup> Map{{'N', MaskGroup::Name}, {'E', MaskGroup::Name}, {'P', MaskGroup::Folder}, {'G', MaskGroup::Folder}};
    return Map;
}
const QHash<QString, QString>& DateTokens() {
    static const QHash<QString, QString> Map{{"Y", "yyyy"}, {"y", "yy"}, {"M", "MM"}, {"D", "dd"}, {"h", "HH"}, {"m", "mm"}, {"s", "ss"}, {"t", "HHmmss"}};
    return Map;
}
ParsedToken ParseToken(const QString& B) {
    // Built once: ParseToken also runs for @key counters and the token panel values.
    static const QRegularExpression RSingle("^([NEPG])(-?\\d+)$"), RRange("^([NEPG])(-?\\d+)-(-?\\d+)?$"), RComma("^([NEPG])(-?\\d+),(\\d+)$"),
        RLegacy("^([NE]):(-?\\d+):(\\d+)$"), RCounter("^C(\\d+)?(?:\\+(\\d+))?(?:/(\\d+))?(?:%(\\d+))?(?::(\\d+|a))?(?:@(.+))?$"), RWidth("^C:\\d+$"),
        ROffset("^C:([+-]\\d+)$"), RDate("^date:(.+)$"), RColumn("^=([^|]+)(?:\\|(.*))?$"), RNumberFormat("^#\\d{1,2}$");    ParsedToken P; auto& S = P.spec_;
    const auto Positions = QObject::tr("글자 위치는 1부터 셉니다(뒤에서는 -1부터).");
    if (B.isEmpty()) { P.error_ = QObject::tr("빈 토큰 []입니다."); P.fix_ = std::pair(QStringLiteral("[[]]"), QObject::tr("글자 []로 넣기")); return P; }
    if (B.contains('[')) { P.error_ = QObject::tr("토큰 안에 [를 쓸 수 없습니다."); return P; }
    QRegularExpressionMatch M;
    if (B.size() == 1 && Sources().contains(B[0])) { S.kind_ = TokenKind::Source; S.source_ = B[0]; S.group_ = Sources()[B[0]]; return P; }
    if ((M = RSingle.match(B)).hasMatch()) {
        S.kind_ = TokenKind::Range; S.source_ = M.captured(1)[0]; S.group_ = Sources()[S.source_];
        S.a_ = M.captured(2).toInt(); S.b_ = S.a_; if (!S.a_) P.error_ = Positions; return P;
    }
    if ((M = RRange.match(B)).hasMatch()) {
        S.kind_ = TokenKind::Range; S.source_ = M.captured(1)[0]; S.group_ = Sources()[S.source_];
        S.a_ = M.captured(2).toInt(); if (M.hasCaptured(3)) S.b_ = M.captured(3).toInt();
        if (!S.a_ || (S.b_ && !*S.b_)) { P.error_ = Positions; return P; }
        if (S.a_ < 0 && S.b_ && *S.b_ > 0) {
            P.hint_ = QObject::tr("끝 값 %1는 앞에서 셉니다(TC의 [%2]와 다름). 뒤에서 세려면 -%1로 쓰세요.").arg(*S.b_).arg(B);
            const auto Fixed = QStringLiteral("[%1%2--%3]").arg(S.source_).arg(S.a_).arg(*S.b_);
            P.hintFix_ = std::pair(Fixed, QObject::tr("%1로 바꾸기").arg(Fixed));
        }
        return P;
    }
    const auto Count = [&](QChar Source, int A, int N) {
        S.kind_ = TokenKind::Count; S.source_ = Source; S.group_ = Sources()[Source]; S.a_ = A; S.count_ = N;
        if (!A) P.error_ = Positions; else if (N < 1) P.error_ = QObject::tr("글자 수는 1 이상이어야 합니다.");
    };
    if ((M = RComma.match(B)).hasMatch()) { Count(M.captured(1)[0], M.captured(2).toInt(), M.captured(3).toInt()); return P; }
    if ((M = RLegacy.match(B)).hasMatch()) {
        Count(M.captured(1)[0], M.captured(2).toInt(), M.captured(3).toInt());
        if (P.error_.isEmpty()) {
            const auto Fixed = QStringLiteral("[%1%2,%3]").arg(M.captured(1), M.captured(2), M.captured(3));
            P.hint_ = QObject::tr("[%1]는 이전 형식입니다. 새 형식 %2과 같습니다.").arg(B, Fixed);
            P.hintFix_ = std::pair(Fixed, QObject::tr("새 형식으로 바꾸기"));
        }
        return P;
    }
    if ((M = RCounter.match(B)).hasMatch()) {
        S.kind_ = TokenKind::Counter; S.group_ = MaskGroup::Counter;
        bool Valid = true;
        if (M.hasCaptured(1)) S.start_ = M.captured(1).toLongLong(&Valid);
        if (Valid && M.hasCaptured(2)) S.step_ = M.captured(2).toLongLong(&Valid);
        if (!Valid) { P.error_ = QObject::tr("카운터 값이 너무 큽니다."); return P; }
        if (M.hasCaptured(3)) { S.every_ = M.captured(3).toInt(); if (S.every_ < 1) { P.error_ = QObject::tr("n개마다 증가의 n은 1 이상이어야 합니다."); return P; } }
        if (M.hasCaptured(4)) { S.cycle_ = M.captured(4).toInt(); if (S.cycle_ < 1) { P.error_ = QObject::tr("%n의 n은 1 이상이어야 합니다."); return P; } }
        if (M.hasCaptured(5)) {
            if (M.captured(5) == "a") S.digits_ = 0;
            else { S.digits_ = M.captured(5).length() > 2 ? 99 : M.captured(5).toInt(); if (S.digits_ < 1 || S.digits_ > 12) { P.error_ = QObject::tr("자릿수는 1~12입니다."); return P; } }
        }
        if (M.hasCaptured(6)) {
            const auto Key = ParseToken(M.captured(6));
            if (!Key.error_.isEmpty()) { P.error_ = QObject::tr("@ 뒤 토큰 — %1").arg(Key.error_); return P; }
            if (Key.spec_.kind_ == TokenKind::Counter || Key.spec_.kind_ == TokenKind::Case) { P.error_ = QObject::tr("@ 뒤에는 이름·날짜·메타데이터 같은 값 토큰을 씁니다."); return P; }
            S.key_ = M.captured(6);
        }
        if (RWidth.match(B).hasMatch()) {
            P.hint_ = QObject::tr("[%1]은 TC 형식(자릿수 %2)입니다. 이전 뜻(번호 + %2)은 [C:+%2]입니다.").arg(B, M.captured(5));
            P.hintFix_ = std::pair(QStringLiteral("[C:+%1]").arg(M.captured(5)), QObject::tr("[C:+%1]로 바꾸기").arg(M.captured(5)));
        }
        return P;
    }
    if ((M = ROffset.match(B)).hasMatch()) {
        bool Valid = false; S.kind_ = TokenKind::Counter; S.group_ = MaskGroup::Counter; S.offset_ = M.captured(1).toLongLong(&Valid);
        if (!Valid || qAbs(S.offset_) > 1000000000LL) { P.error_ = QObject::tr("카운터 오프셋 범위를 확인하세요."); return P; }
        P.hint_ = QObject::tr("[%1]는 이전 형식(번호 %2)입니다. 그대로 쓸 수 있습니다.").arg(B, M.captured(1));
        return P;
    }
    if (DateTokens().contains(B)) { S.kind_ = TokenKind::Date; S.group_ = MaskGroup::Date; S.format_ = DateTokens()[B]; return P; }
    if (B == "date") { S.kind_ = TokenKind::Date; S.group_ = MaskGroup::Date; return P; }
    if ((M = RDate.match(B)).hasMatch()) {
        S.kind_ = TokenKind::Date; S.group_ = MaskGroup::Date; S.format_ = M.captured(1);
        if (const auto At = FirstForbidden(S.format_); At >= 0) {
            auto Fixed = S.format_; for (auto& C : Fixed) if (Forbidden(C)) C = '-';
            P.error_ = QObject::tr("날짜 형식의 %1는 파일 이름에 쓸 수 없습니다.").arg(S.format_[At]);
            P.fix_ = std::pair(QStringLiteral("[date:%1]").arg(Fixed), QObject::tr("%1를 -로 바꾸기").arg(S.format_[At]));
        }
        return P;
    }
    if (B.size() == 1 && QStringLiteral("ULFn").contains(B[0])) { S.kind_ = TokenKind::Case; S.group_ = MaskGroup::Case; S.case_ = B[0]; return P; }
    if ((M = RColumn.match(B)).hasMatch()) {
        S.kind_ = TokenKind::Meta; S.group_ = MaskGroup::Meta; S.column_ = M.captured(1); S.columnFormat_ = M.captured(2);
        const auto Column = FindColumn(S.column_);
        if (!Column) {
            P.error_ = QObject::tr("패널 열 “%1”을 찾을 수 없습니다.").arg(S.column_);
            const auto Tail = S.column_.section('.', -1).left(3);
            for (const auto& Field : columns::BuiltInFields())
                if (!Tail.isEmpty() && Field.id_.section('.', -1).startsWith(Tail, Qt::CaseInsensitive)) {
                    P.fix_ = std::pair(QStringLiteral("[=%1]").arg(Field.id_), QObject::tr("[=%1]로 바꾸기").arg(Field.id_)); break;
                }
            return P;
        }
        S.columnType_ = Column->type_; S.columnTitle_ = Column->title_;
        if (M.hasCaptured(2)) {
            if (DateLike(S.columnType_)) {
                if (const auto At = FirstForbidden(S.columnFormat_); At >= 0) {
                    auto Fixed = S.columnFormat_; for (auto& C : Fixed) if (Forbidden(C)) C = '-';
                    P.error_ = QObject::tr("날짜 형식의 %1는 파일 이름에 쓸 수 없습니다.").arg(S.columnFormat_[At]);
                    P.fix_ = std::pair(QStringLiteral("[=%1|%2]").arg(S.column_, Fixed), QObject::tr("%1를 -로 바꾸기").arg(S.columnFormat_[At]));
                }
            } else if (Numeric(S.columnType_)) {
                if (!RNumberFormat.match(S.columnFormat_).hasMatch()) P.error_ = QObject::tr("숫자 열의 형식은 #자릿수입니다 (예: |#8).");
            } else P.error_ = QObject::tr("%1 열은 글자라 형식을 쓸 수 없습니다.").arg(S.columnTitle_);
        }
        return P;
    }
    static const QStringList Known{"N", "E", "P", "G", "C", "Y", "y", "M", "D", "h", "m", "s", "t", "date", "U", "L", "F", "n"};
    for (const auto& K : Known)
        if (K.compare(B, Qt::CaseInsensitive) == 0 && K != B) {
            P.error_ = QObject::tr("[%1]는 알 수 없는 토큰입니다. 토큰은 대소문자를 구분합니다.").arg(B);
            P.fix_ = std::pair(QStringLiteral("[%1]").arg(K), QObject::tr("[%1]로 바꾸기").arg(K)); P.literal_ = true; return P;
        }
    P.error_ = QObject::tr("[%1]는 알 수 없는 토큰입니다.").arg(B); P.literal_ = true;
    return P;
}

struct ExprNode {
    enum class Kind { String, Number, Group, Token, Call } kind_ = Kind::String;
    QString text_, body_;
    qint64 number_ = 0;
    int group_ = 0;
    TokenSpec token_;
    const FunctionDef* function_ = nullptr;
    std::vector<ExprNode> args_;
};
struct Segment {
    enum class Kind { Literal, Token, Expr } kind_ = Kind::Literal;
    QString text_, body_;
    TokenSpec token_;
    ExprNode expr_;
};
const QRegularExpression& FunctionStart() { static const QRegularExpression R("^([A-Za-z_][A-Za-z0-9_]*)\\s*\\("); return R; }
} // namespace

struct MaskProgramData {
    QList<Segment> segments_;
    QList<MaskDiagnostic> diagnostics_;
    QList<MaskSpan> spans_;
    QStringList keys_, columns_;
    bool error_ = false, exif_ = false;
};

namespace {
struct ExprContext { QList<MaskSpan>* spans_; bool groups_ = false; MaskProgramData* data_; };
struct ExprResult { bool ok_ = false; ExprNode node_; int pos_ = 0; int errorBegin_ = 0, errorEnd_ = 0; QString message_; QList<MaskFix> fixes_; };
void NoteToken(const TokenSpec& Spec, MaskProgramData* Data) {
    if (Spec.kind_ == TokenKind::Meta) { if (!Data->columns_.contains(Spec.column_)) Data->columns_.append(Spec.column_); if (Spec.column_.startsWith("exif.")) Data->exif_ = true; }
    if (Spec.kind_ == TokenKind::Counter && !Spec.key_.isEmpty() && !Data->keys_.contains(Spec.key_)) Data->keys_.append(Spec.key_);
}
ExprResult ParseExpression(const QString& S, int P, ExprContext& C) {
    static const QRegularExpression RNumber("^-?\\d+"), RLetter("^[A-Za-z]"), RGroup("^\\$(\\d)"), RBare("^[^,\\s()\\[\\]\"$]+");
    const auto Span = [&](int A, int B, MaskGroup G) { if (B > A) C.spans_->append({A, B - A, G}); };
    const auto Skip = [&] { while (P < S.size() && S[P] == ' ') ++P; };
    const auto Fail = [&](int A, int B, const QString& Message, QList<MaskFix> Fixes = {}) { ExprResult R; R.pos_ = B; R.errorBegin_ = A; R.errorEnd_ = B; R.message_ = Message; R.fixes_ = Fixes; return R; };
    Skip(); const int A = P;
    if (P >= S.size()) return Fail(A, P, QObject::tr("인수가 필요합니다."));
    const auto Rest = S.mid(P);
    if (S[P] == '"') {
        const auto End = S.indexOf('"', P + 1);
        if (End < 0) return Fail(A, S.size(), QObject::tr("문자열을 \"로 닫으세요."));
        Span(A, End + 1, MaskGroup::String);
        ExprResult R; R.ok_ = true; R.node_.kind_ = ExprNode::Kind::String; R.node_.text_ = S.mid(P + 1, End - P - 1); R.pos_ = End + 1; return R;
    }
    if (const auto M = RNumber.match(Rest); M.hasMatch() && !RLetter.match(Rest.mid(M.capturedLength())).hasMatch()) {
        Span(A, A + M.capturedLength(), MaskGroup::String);
        ExprResult R; R.ok_ = true; R.node_.kind_ = ExprNode::Kind::Number; R.node_.number_ = M.captured().toLongLong(); R.node_.text_ = M.captured(); R.pos_ = A + M.capturedLength(); return R;
    }
    if (const auto M = RGroup.match(Rest); M.hasMatch()) {
        if (!C.groups_) return Fail(A, A + 2, QObject::tr("$%1 그룹은 정규식 바꾸기에서만 씁니다.").arg(M.captured(1)));
        Span(A, A + 2, MaskGroup::Function);
        ExprResult R; R.ok_ = true; R.node_.kind_ = ExprNode::Kind::Group; R.node_.group_ = M.captured(1).toInt(); R.pos_ = A + 2; return R;
    }
    if (const auto M = FunctionStart().match(Rest); M.hasMatch()) {
        const auto Name = M.captured(1); const auto* Def = FindFunction(Name);
        if (!Def) {
            QList<MaskFix> Fixes; if (const auto* Near = NearFunction(Name)) Fixes.append({A, A + int(Name.size()), Near->name_, QObject::tr("%1로 바꾸기").arg(Near->name_)});
            return Fail(A, A + int(Name.size()), QObject::tr("알 수 없는 함수 %1입니다.").arg(Name), Fixes);
        }
        Span(A, A + M.capturedLength(), MaskGroup::Function); P = A + M.capturedLength();
        ExprNode Node; Node.kind_ = ExprNode::Kind::Call; Node.function_ = Def; Skip();
        if (P < S.size() && S[P] == ')') { Span(P, P + 1, MaskGroup::Function); ++P; }
        else for (;;) {
            auto R = ParseExpression(S, P, C); if (!R.ok_) return R;
            Node.args_.push_back(std::move(R.node_)); P = R.pos_; Skip();
            if (P < S.size() && S[P] == ',') { Span(P, P + 1, MaskGroup::Function); ++P; continue; }
            if (P < S.size() && S[P] == ')') { Span(P, P + 1, MaskGroup::Function); ++P; break; }
            if (P >= S.size()) return Fail(P, P, QObject::tr("%1(를 )로 닫으세요.").arg(Def->name_), {{P, P, QStringLiteral(")"), QObject::tr(") 넣기")}});
            return Fail(P, P + 1, QObject::tr("쉼표 또는 )가 필요합니다."));
        }
        const int Args = int(Node.args_.size());
        if (Args < Def->min_ || Args > Def->max_)
            return Fail(A, P, QObject::tr("%1에는 인수 %2개가 필요합니다: %3").arg(Def->name_, Def->min_ == Def->max_ ? QString::number(Def->min_) : QStringLiteral("%1~%2").arg(Def->min_).arg(Def->max_), Def->signature_));
        for (const auto Index : Def->numeric_)
            if (Index < Args && Node.args_[size_t(Index)].kind_ == ExprNode::Kind::String)
                return Fail(A, P, QObject::tr("%1의 %2번째 인수는 정수입니다: %3").arg(Def->name_).arg(Index + 1).arg(Def->signature_));
        if (Def->name_ == "RegexReplace" && Node.args_[1].kind_ == ExprNode::Kind::String) {
            const QRegularExpression Pattern(Node.args_[1].text_);
            if (!Pattern.isValid()) return Fail(A, P, QObject::tr("RegexReplace 정규식 오류: %1").arg(Pattern.errorString()));
        }
        ExprResult R; R.ok_ = true; R.node_ = std::move(Node); R.pos_ = P; return R;
    }
    if (S[P] == '[') {
        if (FunctionStart().match(S.mid(P + 1)).hasMatch()) {
            Span(P, P + 1, MaskGroup::Function);
            auto R = ParseExpression(S, P + 1, C); if (!R.ok_) return R;
            if (R.pos_ >= S.size() || S[R.pos_] != ']') return Fail(A, R.pos_, QObject::tr("[를 ]로 닫으세요."));
            Span(R.pos_, R.pos_ + 1, MaskGroup::Function); R.pos_ += 1; return R;
        }
        const auto End = S.indexOf(']', P + 1);
        if (End < 0) return Fail(A, S.size(), QObject::tr("[를 ]로 닫으세요."));
        const auto Body = S.mid(P + 1, End - P - 1); const auto Token = ParseToken(Body);
        if (!Token.error_.isEmpty()) return Fail(A, End + 1, Token.error_);
        if (Token.spec_.kind_ == TokenKind::Case) return Fail(A, End + 1, QObject::tr("대소문자 전환 [%1]는 함수 인수로 쓸 수 없습니다. ToUpper()를 쓰세요.").arg(Body));
        Span(A, End + 1, Token.spec_.group_); NoteToken(Token.spec_, C.data_);
        ExprResult R; R.ok_ = true; R.node_.kind_ = ExprNode::Kind::Token; R.node_.token_ = Token.spec_; R.node_.body_ = Body; R.pos_ = End + 1; return R;
    }
    if (const auto M = RBare.match(Rest); M.hasMatch()) {
        const auto Body = M.captured(); const auto Token = ParseToken(Body); const int End = A + int(Body.size());
        if (!Token.error_.isEmpty()) return Fail(A, End, Token.error_);
        if (Token.spec_.kind_ == TokenKind::Case) return Fail(A, End, QObject::tr("대소문자 전환은 함수 인수로 쓸 수 없습니다."));
        Span(A, End, Token.spec_.group_); NoteToken(Token.spec_, C.data_);
        ExprResult R; R.ok_ = true; R.node_.kind_ = ExprNode::Kind::Token; R.node_.token_ = Token.spec_; R.node_.body_ = Body; R.pos_ = End; return R;
    }
    return Fail(A, P + 1, QObject::tr("인수를 읽을 수 없습니다."));
}
} // namespace

bool MaskProgram::HasError() const { return data_ && data_->error_; }
bool MaskProgram::IsEmpty() const { return !data_ || data_->segments_.isEmpty(); }
bool MaskProgram::UsesExif() const { return data_ && data_->exif_; }
const QList<MaskDiagnostic>& MaskProgram::Diagnostics() const { static const QList<MaskDiagnostic> None; return data_ ? data_->diagnostics_ : None; }
const QList<MaskSpan>& MaskProgram::Spans() const { static const QList<MaskSpan> None; return data_ ? data_->spans_ : None; }
QStringList MaskProgram::CounterKeys() const { return data_ ? data_->keys_ : QStringList{}; }
QStringList MaskProgram::Columns() const { return data_ ? data_->columns_ : QStringList{}; }
QString MaskResult::Text() const { QString Out; for (const auto& Part : parts_) Out += Part.text_; return Out; }

MaskProgram CompileMask(const QString& Mask, const MaskOptions& Options) {
    auto Data = std::make_shared<MaskProgramData>();
    auto& Segments = Data->segments_; auto& Diags = Data->diagnostics_; auto& Spans = Data->spans_;
    QString Literal; int I = 0; bool CaseUsed = false;
    const auto Flush = [&] { if (!Literal.isEmpty()) { Segment S; S.kind_ = Segment::Kind::Literal; S.text_ = Literal; Segments.append(S); Literal.clear(); } };
    const auto Error = [&](int At, const QString& Message, QList<MaskFix> Fixes = {}, bool Open = false) { Diags.append({At, true, Open, Message, Fixes}); };
    while (I < Mask.size()) {
        const auto C = Mask[I];
        if ((C == '[' || C == ']') && I + 1 < Mask.size() && Mask[I + 1] == C) { Literal += C; Spans.append({I, 2, MaskGroup::Escape}); I += 2; continue; }
        if (C == ']') { Error(I, QObject::tr("짝이 없는 ]입니다."), {{I, I + 1, QStringLiteral("]]"), QObject::tr("글자 ]로 넣기")}}); Spans.append({I, 1, MaskGroup::Error}); ++I; continue; }
        if (C == '[' && FunctionStart().match(Mask.mid(I + 1)).hasMatch()) {
            QList<MaskSpan> Inner; ExprContext Context{&Inner, Options.groups_, Data.get()};
            auto R = ParseExpression(Mask, I + 1, Context);
            if (R.ok_ && (R.pos_ >= Mask.size() || Mask[R.pos_] != ']')) {
                R.ok_ = false; R.errorBegin_ = I; R.errorEnd_ = R.pos_; R.message_ = QObject::tr("함수 토큰을 ]로 닫으세요.");
                R.fixes_ = {{R.pos_, R.pos_, QStringLiteral("]"), QObject::tr("] 넣기")}};
            }
            if (!R.ok_) {
                const int End = qMin(std::max({R.errorEnd_, R.errorBegin_ + 1, I + 1}), int(Mask.size()));
                Error(R.errorBegin_, R.message_, R.fixes_); Spans.append({I, End - I, MaskGroup::Error}); I = End; continue;
            }
            Flush(); Spans.append({I, 1, MaskGroup::Function}); Spans.append(Inner); Spans.append({R.pos_, 1, MaskGroup::Function});
            Segment S; S.kind_ = Segment::Kind::Expr; S.expr_ = std::move(R.node_); S.body_ = Mask.mid(I + 1, R.pos_ - I - 1); Segments.append(S);
            I = R.pos_ + 1; continue;
        }
        if (C == '[') {
            const auto End = Mask.indexOf(']', I + 1), Open = Mask.indexOf('[', I + 1);
            if (End < 0 || (Open >= 0 && Open < End)) {
                Error(I, QObject::tr("[를 닫지 않았습니다."), {{I, I + 1, QStringLiteral("[["), QObject::tr("글자 [로 넣기")}}, true);
                Spans.append({I, 1, MaskGroup::Error}); ++I; continue;
            }
            Flush();
            const auto Body = Mask.mid(I + 1, End - I - 1); auto Token = ParseToken(Body);
            if (Token.error_.isEmpty() && Token.spec_.kind_ == TokenKind::Case && Options.noCase_) Token.error_ = QObject::tr("찾기에는 대소문자 전환 토큰을 쓸 수 없습니다.");
            if (!Token.error_.isEmpty()) {
                QList<MaskFix> Fixes;
                if (Token.fix_) Fixes.append({I, int(End) + 1, Token.fix_->first, Token.fix_->second});
                if (Token.literal_) Fixes.append({I, int(End) + 1, QStringLiteral("[[%1]]").arg(Body), QObject::tr("글자로 넣기 → [[%1]]").arg(Body)});
                Error(I, Token.error_, Fixes); Spans.append({I, int(End) - I + 1, MaskGroup::Error});
            } else {
                Segment S; S.kind_ = Segment::Kind::Token; S.token_ = Token.spec_; S.body_ = Body; Segments.append(S);
                Spans.append({I, int(End) - I + 1, Token.spec_.group_}); NoteToken(Token.spec_, Data.get());
                if (Token.spec_.kind_ == TokenKind::Date && Options.groups_ == false && Token.spec_.format_.isEmpty()) {}
                if (Token.spec_.kind_ == TokenKind::Case && Token.spec_.case_ != 'n') CaseUsed = true;
                if (Token.spec_.kind_ == TokenKind::Case && Token.spec_.case_ == 'n' && !CaseUsed)
                    Diags.append({I, false, false, QObject::tr("[n]은 대소문자를 원래대로 되돌리는 토큰입니다. 이름은 [N]입니다."), {{I, int(End) + 1, QStringLiteral("[N]"), QObject::tr("[N]으로 바꾸기")}}});
                if (!Token.hint_.isEmpty()) {
                    QList<MaskFix> Fixes; if (Token.hintFix_) Fixes.append({I, int(End) + 1, Token.hintFix_->first, Token.hintFix_->second});
                    Diags.append({I, false, false, Token.hint_, Fixes});
                }
            }
            I = int(End) + 1; continue;
        }
        if (Forbidden(C) && !(Options.groups_ && C == '\\' && I + 1 < Mask.size() && Mask[I + 1].isDigit())) {
            Error(I, QObject::tr("%1는 파일 이름에 쓸 수 없습니다.").arg(C), {{I, I + 1, QString(), QObject::tr("지우기")}});
            Spans.append({I, 1, MaskGroup::Error}); ++I; continue;
        }
        if (C.isLetter() && C.unicode() < 128 && (I == 0 || !(Mask[I - 1].isLetterOrNumber() || Mask[I - 1] == '_'))) {
            if (const auto M = FunctionStart().match(Mask.mid(I)); M.hasMatch() && FindFunction(M.captured(1))) {
                int Depth = 0, J = I + int(M.captured(1).size()); bool Quote = false;
                for (; J < Mask.size(); ++J) {
                    if (Mask[J] == '"') Quote = !Quote;
                    else if (!Quote && Mask[J] == '(') ++Depth;
                    else if (!Quote && Mask[J] == ')' && --Depth == 0) break;
                }
                if (J < Mask.size())
                    Diags.append({I, false, false, QObject::tr("함수는 [ ] 안에 씁니다. 지금은 글자 “%1(”로 들어갑니다.").arg(M.captured(1)),
                        {{I, J + 1, '[' + Mask.mid(I, J - I + 1) + ']', QObject::tr("[ ]로 감싸기")}}});
            }
        }
        Literal += C; ++I;
    }
    Flush();
    std::stable_sort(Diags.begin(), Diags.end(), [](const auto& A, const auto& B) { return A.error_ > B.error_; });
    Data->error_ = std::any_of(Diags.begin(), Diags.end(), [](const auto& D) { return D.error_; });
    MaskProgram Program; Program.data_ = std::move(Data); return Program;
}

namespace {
struct EvalState {
    const MaskRow& row_;
    const MaskEnvironment& env_;
    const QStringList* groups_;
    QStringList& warnings_;
    QStringList& errors_;
};
void Note(QStringList& List, const QString& Text) { if (!List.contains(Text)) List.append(Text); }
QString SourceValue(QChar Source, const EvalState& St) {
    if (Source == 'N') return St.row_.stem_;
    if (Source == 'E') return St.row_.extension_;
    if (Source == 'P') return St.env_.parentName_;
    return St.env_.grandName_;
}
QDateTime RowDate(const EvalState& St) {
    const auto* E = St.row_.entry_; if (!E) return {};
    QDateTime Date = St.env_.dateSource_ == 1 ? E->captured_ : St.env_.dateSource_ == 2 ? E->created_ : E->modified_;
    if (!Date.isValid() && St.env_.dateSource_ == 1) {
        if (St.env_.dateFallback_) { Date = E->modified_; Note(St.warnings_, QObject::tr("촬영 날짜 없음 → 수정한 날짜")); }
        else { Note(St.errors_, QObject::tr("선택한 날짜 메타데이터가 없습니다.")); return {}; }
    }
    if (!Date.isValid()) { Note(St.errors_, QObject::tr("선택한 날짜 메타데이터가 없습니다.")); return {}; }
    return Date.addSecs(St.env_.offsetSeconds_);
}
CellValue ColumnValue(const QString& Id, const EvalState& St) {
    const auto* E = St.row_.entry_; if (!E) return CellValue::Missing(ValueState::Empty);
    if (Id == "exif.datetaken") return E->captured_.isValid() ? CellValue::Ready(E->captured_) : CellValue::Missing(ValueState::Empty);
    if (Id == "exif.model") return E->cameraModel_.isEmpty() ? CellValue::Missing(ValueState::Empty) : CellValue::Ready(E->cameraModel_);
    if (Id == "exif.lens") return E->lensModel_.isEmpty() ? CellValue::Missing(ValueState::Empty) : CellValue::Ready(E->lensModel_);
    if (columns::IsTagField(Id))
        return St.env_.column_ ? St.env_.column_(Id, St.row_.row_) : CellValue::Missing(ValueState::Unsupported,"tag-disabled");
    const QFileInfo Info(E->path_);
    columns::FileSnapshot File;
    File.name_ = Info.fileName(); File.directory_ = E->directory_; if (!E->directory_) File.size_ = E->size_;
    File.attributes_ = E->attributes_; File.created_ = E->created_; File.modified_ = E->modified_; File.accessed_ = E->accessed_;
    File.parentPath_ = QDir::toNativeSeparators(Info.absolutePath());
    auto Value = columns::Resolve(Id, File);
    if (Value.State() == ValueState::Unsupported && St.env_.column_) Value = St.env_.column_(Id, St.row_.row_);
    return Value;
}
QString FormatColumn(const CellValue& Value, const TokenSpec& Spec) {
    const auto& Raw = *Value.Value();
    if (const auto* Text = std::get_if<QString>(&Raw)) return *Text;
    const int Width = Spec.columnFormat_.startsWith('#') ? Spec.columnFormat_.mid(1).toInt() : 0;
    if (const auto* Number = std::get_if<qint64>(&Raw)) return Width ? Pad(*Number, Width) : QString::number(*Number);
    if (const auto* Number = std::get_if<quint64>(&Raw)) return Width ? QString::number(*Number).rightJustified(Width, '0') : QString::number(*Number);
    if (const auto* Number = std::get_if<double>(&Raw)) return QString::number(*Number);
    if (const auto* Flag = std::get_if<bool>(&Raw)) return *Flag ? QStringLiteral("1") : QStringLiteral("0");
    if (const auto* Date = std::get_if<QDate>(&Raw)) return Date->toString(Spec.columnFormat_.isEmpty() ? QStringLiteral("yyyy-MM-dd") : Spec.columnFormat_);
    if (const auto* Time = std::get_if<QTime>(&Raw)) return Time->toString(Spec.columnFormat_.isEmpty() ? QStringLiteral("HHmmss") : Spec.columnFormat_);
    if (const auto* Stamp = std::get_if<QDateTime>(&Raw)) return Stamp->toString(Spec.columnFormat_.isEmpty() ? QStringLiteral("yyyy-MM-dd") : Spec.columnFormat_);
    return {};
}
QString TokenValue(const TokenSpec& Spec, const QString& Body, EvalState& St) {
    switch (Spec.kind_) {
    case TokenKind::Source: return SourceValue(Spec.source_, St);
    case TokenKind::Range:
    case TokenKind::Count: {
        const auto Value = SourceValue(Spec.source_, St); const auto L = PointCount(Value);
        const auto Resolve = [&](qint64 V) { return V > 0 ? V - 1 : L + V; };
        qint64 A = Resolve(Spec.a_), B = Spec.kind_ == TokenKind::Count ? A + Spec.count_ - 1 : (Spec.b_ ? Resolve(*Spec.b_) : L - 1);
        A = qMax<qint64>(A, 0); B = qMin<qint64>(B, L - 1);
        if (A > B) { Note(St.warnings_, QObject::tr("[%1] 범위가 비어 있음").arg(Body)); return {}; }
        return Points(Value, A, B - A + 1);
    }
    case TokenKind::Counter: {
        const qint64 Start = Spec.start_.value_or(St.env_.start_), Step = Spec.step_.value_or(St.env_.step_);
        qint64 Index = qMax(St.row_.counter_, 0), Max = qMax(St.env_.counterCount_ - 1, 0);
        if (!Spec.key_.isEmpty() && St.env_.keyIndex_) { const auto [I, M] = St.env_.keyIndex_(Spec.key_, St.row_.row_); Index = I; Max = M; }
        qint64 K = Index / Spec.every_, KMax = Max / Spec.every_;
        if (Spec.cycle_) { K %= Spec.cycle_; KMax = qMin<qint64>(KMax, Spec.cycle_ - 1); }
        const qint64 Value = Start + K * Step + Spec.offset_;
        int Width = Spec.digits_ >= 0 ? Spec.digits_ : St.env_.digits_;
        if (Width == 0) Width = int(QString::number(qAbs(Start + KMax * Step + Spec.offset_)).size());
        return Pad(Value, qBound(1, Width, 12));
    }
    case TokenKind::Date: {
        const auto Date = RowDate(St); if (!Date.isValid()) return {};
        return Date.toString(Spec.format_.isEmpty() ? St.env_.dateFormat_ : Spec.format_);
    }
    case TokenKind::Meta: {
        const auto Value = ColumnValue(Spec.column_, St);
        if (columns::IsTagField(Spec.column_) && Value.State() != ValueState::Ready && Value.State() != ValueState::Empty) {
            const auto Reason = Value.Error().startsWith("tag-") ? ui::DescribeError(Value.Error()).Summary() : QString{};
            Note(St.errors_, QObject::tr("%1 값을 확인할 수 없습니다.").arg(Spec.columnTitle_)
                + (Reason.isEmpty() ? QString{} : " " + Reason.simplified()));
            return {};
        }
        if (Value.State() != ValueState::Ready || !Value.Value()) { Note(St.warnings_, QObject::tr("%1 없음").arg(Spec.columnTitle_)); return {}; }
        return FormatColumn(Value, Spec);
    }
    case TokenKind::Case: return {};
    }
    return {};
}
struct Valued { QString text_; MaskGroup group_ = MaskGroup::Function; };
Valued EvaluateExpression(const ExprNode& Node, EvalState& St) {
    switch (Node.kind_) {
    case ExprNode::Kind::String: return {Node.text_, MaskGroup::Literal};
    case ExprNode::Kind::Number: return {Node.text_, MaskGroup::Literal};
    case ExprNode::Kind::Group: return {St.groups_ && Node.group_ < St.groups_->size() ? St.groups_->at(Node.group_) : QString(), MaskGroup::Replace};
    case ExprNode::Kind::Token: return {TokenValue(Node.token_, Node.body_, St), Node.token_.group_};
    case ExprNode::Kind::Call: break;
    }
    if (Node.function_->name_ == "IfEmpty") {
        QStringList Quiet; EvalState Inner{St.row_, St.env_, St.groups_, Quiet, St.errors_};
        const auto First = EvaluateExpression(Node.args_[0], Inner);
        return First.text_.isEmpty() ? EvaluateExpression(Node.args_[1], St) : First;
    }
    QStringList Args; MaskGroup Group = MaskGroup::Function; bool GroupSet = false;
    for (const auto& Arg : Node.args_) {
        const auto V = EvaluateExpression(Arg, St); Args.append(V.text_);
        if (!GroupSet && V.group_ != MaskGroup::Literal && V.group_ != MaskGroup::Replace) { Group = V.group_; GroupSet = true; }
    }
    for (const auto Index : Node.function_->numeric_) {
        bool Valid = true; if (Index < Args.size()) Args[Index].toLongLong(&Valid);
        if (!Valid) { Note(St.errors_, QObject::tr("%1 인수가 정수가 아님").arg(Node.function_->name_)); return {{}, MaskGroup::Function}; }
    }
    if (Node.function_->name_ == "RegexReplace" && !QRegularExpression(Args[1]).isValid()) { Note(St.errors_, QObject::tr("RegexReplace 정규식 오류")); return {Args[0], Group}; }
    return {Node.function_->apply_(Args), Group};
}
QString ExpandGroups(const QString& Text, const QStringList& Groups) {
    QString Out;
    for (int I = 0; I < Text.size(); ++I) {
        const auto C = Text[I];
        if (C == '$' && I + 1 < Text.size()) {
            const auto N = Text[I + 1];
            if (N == '$') { Out += '$'; ++I; continue; }
            if (N == '&') { Out += Groups.value(0); ++I; continue; }
            if (N.isDigit()) { Out += Groups.value(N.digitValue()); ++I; continue; }
        }
        if (C == '\\' && I + 1 < Text.size() && Text[I + 1].isDigit()) { Out += Groups.value(Text[I + 1].digitValue()); ++I; continue; }
        Out += C;
    }
    return Out;
}
} // namespace

MaskResult EvaluateMask(const MaskProgram& Program, const MaskRow& Row, const MaskEnvironment& Environment, const QStringList* Groups) {
    MaskResult Result; if (!Program.data_) return Result;
    EvalState St{Row, Environment, Groups, Result.warnings_, Result.errors_};
    QChar Mode = 'n';
    const auto Put = [&](QString Text, MaskGroup Group) {
        if (Text.isEmpty()) return;
        if (Group != MaskGroup::Literal && Group != MaskGroup::Escape && FirstForbidden(Text) >= 0) {
            QStringList Changes; QString Clean;
            for (const auto C : Text) {
                if (!Forbidden(C)) { Clean += C; continue; }
                const auto With = SafeReplacement(C); Clean += With;
                const auto Change = QStringLiteral("%1 → %2").arg(C, With.isEmpty() ? QObject::tr("없앰") : With);
                if (C.unicode() >= 32 && !Changes.contains(Change)) Changes.append(Change);
            }
            Note(Result.warnings_, QObject::tr("금지 문자 바꿈 (%1)").arg(Changes.join(QStringLiteral(", "))));
            Text = Clean; if (Text.isEmpty()) return;
        }
        if (Mode == 'U') Text = Text.toUpper(); else if (Mode == 'L') Text = Text.toLower(); else if (Mode == 'F') Text = TitleCase(Text);
        Result.parts_.append({Text, Group});
    };
    for (const auto& S : Program.data_->segments_) {
        switch (S.kind_) {
        case Segment::Kind::Literal: {
            if (Groups) { const auto Expanded = ExpandGroups(S.text_, *Groups); Put(Expanded, Expanded == S.text_ ? MaskGroup::Literal : MaskGroup::Replace); }
            else Put(S.text_, MaskGroup::Literal);
            break;
        }
        case Segment::Kind::Expr: { const auto V = EvaluateExpression(S.expr_, St); Put(V.text_, V.group_); break; }
        case Segment::Kind::Token:
            if (S.token_.kind_ == TokenKind::Case) { Mode = S.token_.case_; break; }
            Put(TokenValue(S.token_, S.body_, St), S.token_.group_);
            break;
        }
    }
    return Result;
}

QString EvaluateTokenText(const QString& Body, const MaskRow& Row, const MaskEnvironment& Environment) {
    if (Body == "[[") return QStringLiteral("[");
    if (Body == "]]") return QStringLiteral("]");
    const auto Program = CompileMask('[' + Body + ']');
    if (Program.HasError()) return {};
    return EvaluateMask(Program, Row, Environment).Text();
}

QString MaskGroupName(MaskGroup Group) {
    switch (Group) {
    case MaskGroup::Name: return QObject::tr("이름·확장자");
    case MaskGroup::Folder: return QObject::tr("폴더");
    case MaskGroup::Counter: return QObject::tr("번호");
    case MaskGroup::Date: return QObject::tr("날짜");
    case MaskGroup::Case: return QObject::tr("대소문자 전환");
    case MaskGroup::Meta: return QObject::tr("메타데이터(패널 열)");
    case MaskGroup::Function: return QObject::tr("함수");
    case MaskGroup::String: return QObject::tr("문자열");
    case MaskGroup::Escape: return QObject::tr("괄호 글자");
    case MaskGroup::Replace: return QObject::tr("찾기·바꾸기·붙임");
    case MaskGroup::Manual: return QObject::tr("직접 입력");
    case MaskGroup::Error: return QObject::tr("오류");
    case MaskGroup::Literal: break;
    }
    return QObject::tr("글자");
}

QList<MaskFunctionInfo> MaskFunctions() {
    QList<MaskFunctionInfo> List;
    for (const auto& Def : Functions()) List.append({Def.name_, Def.signature_, Def.label_});
    return List;
}

QString MaskFunctionHint(const QString& Text, int Cursor) {
    struct Frame { QString name_; int commas_ = 0; };
    QList<Frame> Stack; bool Quote = false;
    for (int I = 0; I < Cursor && I < Text.size(); ++I) {
        const auto C = Text[I];
        if (C == '"') { Quote = !Quote; continue; }
        if (Quote) continue;
        if (C == '(') { int J = I; while (J > 0 && (Text[J - 1].isLetterOrNumber() || Text[J - 1] == '_')) --J; Stack.append({Text.mid(J, I - J), 0}); }
        else if (C == ')') { if (!Stack.isEmpty()) Stack.removeLast(); }
        else if (C == ',' && !Stack.isEmpty()) ++Stack.last().commas_;
    }
    if (Stack.isEmpty()) return {};
    if (const auto* Def = FindFunction(Stack.last().name_))
        return QObject::tr("%1 — %2 · %3번째 인수").arg(Def->signature_, Def->label_).arg(Stack.last().commas_ + 1);
    return {};
}

QString MaskRangeToken(int First, int Last, int Count, bool FromEnd) {
    if (First < 0 || Last < First || Last >= Count) return {};
    if (!FromEnd) {
        if (First == Last) return QStringLiteral("N%1").arg(First + 1);
        if (Last == Count - 1) return QStringLiteral("N%1-").arg(First + 1);
        return QStringLiteral("N%1-%2").arg(First + 1).arg(Last + 1);
    }
    const int Start = -(Count - First), End = -(Count - Last);
    if (First == Last) return QStringLiteral("N%1").arg(Start);
    if (End == -1) return QStringLiteral("N%1-").arg(Start);
    return QStringLiteral("N%1-%2").arg(Start).arg(End);
}

QList<MaskCatalogItem> MaskCatalog() {    const auto Name = QObject::tr("이름 · 폴더"), Counter = QObject::tr("번호"), Date = QObject::tr("날짜 · 시간"), Function = QObject::tr("함수"),
        Case = QObject::tr("대소문자 전환"), Meta = QObject::tr("메타데이터 (패널 열)"), Escape = QObject::tr("괄호 글자");
    return {
        {"N", QObject::tr("이름 (확장자 제외)"), Name}, {"E", QObject::tr("확장자"), Name}, {"N1-8", QObject::tr("이름 1~8번째 글자"), Name},
        {"N-4-", QObject::tr("이름 끝 4글자"), Name}, {"N3,5", QObject::tr("3번째부터 5글자"), Name}, {"P", QObject::tr("폴더"), Name}, {"G", QObject::tr("상위 폴더"), Name},
        {"C", QObject::tr("번호 (왼쪽 설정)"), Counter}, {"C10+5:3", QObject::tr("10부터 5씩 · 3자리"), Counter}, {"C:a", QObject::tr("자릿수 자동"), Counter},
        {"C+1/5", QObject::tr("5개마다 1 증가"), Counter}, {"C1+1%5:2", QObject::tr("1~5를 되풀이 (하위 번호)"), Counter}, {"C:3@date", QObject::tr("같은 날짜끼리 번호"), Counter},
        {"Y", QObject::tr("연도"), Date}, {"M", QObject::tr("월"), Date}, {"D", QObject::tr("일"), Date}, {"h", QObject::tr("시"), Date}, {"m", QObject::tr("분"), Date},
        {"s", QObject::tr("초"), Date}, {"t", QObject::tr("시각 HHmmss"), Date}, {"date", QObject::tr("날짜 (왼쪽 형식)"), Date}, {"date:yyyyMMdd", QObject::tr("형식 직접 지정"), Date},
        {"ToUpper([E])", QObject::tr("대문자로"), Function}, {"ToLower([N])", QObject::tr("소문자로"), Function}, {"Title([N])", QObject::tr("단어 첫 글자 대문자"), Function},
        {"Left([N], 8)", QObject::tr("앞 8글자"), Function}, {"Mid([N], 5, 8)", QObject::tr("5번째부터 8글자"), Function},
        {"Replace([N], \"_\", \" \")", QObject::tr("글자 바꾸기"), Function}, {"Trim([N])", QObject::tr("앞뒤 공백 지우기"), Function},
        {"Pad([C], 5)", QObject::tr("너비 5로 채우기"), Function}, {"IfEmpty([=exif.model], \"phone\")", QObject::tr("비면 대신 쓸 값"), Function},
        {"Nfc([N])", QObject::tr("자모 합치기 (macOS 이름)"), Function},
        {"U", QObject::tr("여기부터 대문자"), Case}, {"L", QObject::tr("여기부터 소문자"), Case}, {"F", QObject::tr("여기부터 단어 첫 글자"), Case}, {"n", QObject::tr("여기부터 원래대로"), Case},
        {"=exif.model", QObject::tr("카메라 모델"), Meta}, {"=exif.datetaken|yyyyMMdd", QObject::tr("촬영 날짜 · 형식"), Meta},
        {"=file.modified|yyyy-MM-dd", QObject::tr("수정한 날짜 · 형식"), Meta}, {"=file.size|#9", QObject::tr("크기(바이트) · 9자리"), Meta},
        {"[[", QObject::tr("글자 ["), Escape, true}, {"]]", QObject::tr("글자 ]"), Escape, true},
    };
}

namespace {
QString CaseText(const QString& Text, int Mode) { return Mode == 1 ? Text.toLower() : Mode == 2 ? Text.toUpper() : Mode == 3 ? TitleCase(Text) : Text; }
QList<MaskPart> Resplit(const QList<MaskPart>& Parts, const QString& Text) {
    qsizetype Total = 0; for (const auto& P : Parts) Total += P.text_.size();
    if (Total != Text.size()) return {{Text, MaskGroup::Replace}};
    QList<MaskPart> Out; qsizetype At = 0;
    for (const auto& P : Parts) { Out.append({Text.mid(At, P.text_.size()), P.group_}); At += P.text_.size(); }
    return Out;
}
QString JoinParts(const QList<MaskPart>& Parts) { QString Out; for (const auto& P : Parts) Out += P.text_; return Out; }
QPair<QString, QString> SplitLeaf(const QString& Leaf, bool Directory) {
    if (Directory) return {Leaf, {}};
    const auto Dot = Leaf.lastIndexOf('.'); return Dot > 0 ? qMakePair(Leaf.left(Dot), Leaf.mid(Dot + 1)) : qMakePair(Leaf, QString());
}
QString FirstError(const MaskProgram& Program) {
    for (const auto& D : Program.Diagnostics()) if (D.error_) return D.message_;
    return {};
}
} // namespace

QList<RenameRow> PlanRename(const RenamePlanInput& Input, const Rules& Rule, const std::function<bool()>& Stop) {
    const auto& Sources = Input.sources_; const int Count = int(Sources.size());
    const auto NameProgram = CompileMask(Rule.name_), ExtProgram = CompileMask(Rule.extension_);
    const auto FindProgram = CompileMask(Rule.regex_ ? QString() : Rule.find_, {false, true});
    const auto ReplaceProgram = CompileMask(Rule.replace_, {Rule.regex_, false});
    QString RuleError;
    if (NameProgram.HasError() || ExtProgram.HasError()) RuleError = QObject::tr("마스크 오류: %1").arg(NameProgram.HasError() ? FirstError(NameProgram) : FirstError(ExtProgram));
    QRegularExpression Pattern;
    if (!Rule.find_.isEmpty() && RuleError.isEmpty()) {
        if (Rule.regex_) {
            Pattern = QRegularExpression(Rule.find_, Rule.caseSensitive_ ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
            if (!Pattern.isValid()) RuleError = QObject::tr("정규식 오류: %1").arg(Pattern.errorString());
        } else if (FindProgram.HasError()) RuleError = QObject::tr("찾기 오류: %1").arg(FirstError(FindProgram));
        if (RuleError.isEmpty() && ReplaceProgram.HasError()) RuleError = QObject::tr("바꾸기 오류: %1").arg(FirstError(ReplaceProgram));
    }
    if (RuleError.isEmpty() && FirstForbidden(Rule.dateFormat_) >= 0) RuleError = QObject::tr("[date] 형식에 파일 이름에 쓸 수 없는 문자가 있습니다.");
    const auto Stopped = [&](int I) { return Stop && (I & 255) == 0 && Stop(); };

    // Names once per source and folder names once per folder. A QFileInfo per row and QDir::cdUp (a disk
    // query) for [G] used to dominate 100,000-row plans. Stem and extension follow QFileInfo's rules.
    struct SourceName { QString leaf_, stem_, ext_, key_, pair_; int folder_ = 0; };
    struct Folder { QString prefix_, parent_, grand_; };
    std::vector<SourceName> Names(static_cast<std::size_t>(Count)); QList<Folder> Folders; QHash<QString, int> FolderOf;
    for (int I = 0; I < Count; ++I) {
        const auto& E = Sources[I]; auto& N = Names[std::size_t(I)];
        const auto Slash = qMax(E.path_.lastIndexOf('/'), E.path_.lastIndexOf('\\'));
        N.leaf_ = E.path_.mid(Slash + 1);
        const auto Dot = E.directory_ ? -1 : N.leaf_.lastIndexOf('.');
        N.stem_ = Dot >= 0 ? N.leaf_.left(Dot) : N.leaf_; N.ext_ = Dot >= 0 ? N.leaf_.mid(Dot + 1) : QString();
        N.key_ = N.leaf_.toCaseFolded(); N.pair_ = N.stem_.toCaseFolded();
        const auto Directory = E.path_.left(Slash + 1);
        auto Found = FolderOf.constFind(Directory);
        if (Found == FolderOf.cend()) {
            const auto Dir = QFileInfo(E.path_).dir(); Folder F;
            F.prefix_ = Dir.path(); if (!F.prefix_.isEmpty() && !F.prefix_.endsWith('/')) F.prefix_ += '/';
            F.parent_ = Dir.dirName(); if (!Dir.isRoot()) F.grand_ = QDir(QFileInfo(Dir.path()).path()).dirName();
            Found = FolderOf.insert(Directory, int(Folders.size())); Folders.append(F);
        }
        N.folder_ = *Found;
    }

    // Counter order: a permutation of source indices.
    QList<int> Order; Order.reserve(Count);
    const auto Identity = [&] { Order.clear(); for (int I = 0; I < Count; ++I) Order.append(I); };
    const auto Permutation = [&](const QList<int>& List) {
        if (List.size() != Count) return false; QList<bool> Seen(Count, false);
        for (const auto I : List) { if (I < 0 || I >= Count || Seen[I]) return false; Seen[I] = true; }
        Order = List; return true;
    };
    switch (CounterOrder(qBound(0, Rule.counterOrder_, 5))) {
    case CounterOrder::Display: if (!Permutation(Input.displayOrder_)) Identity(); break;
    case CounterOrder::Manual: if (!Permutation(Input.manualOrder_)) Identity(); break;
    case CounterOrder::Name: {
        Identity(); QCollator Collator; Collator.setNumericMode(true); Collator.setCaseSensitivity(Qt::CaseInsensitive);
        // Sort keys turn n log n locale comparisons into byte comparisons. Use them only where they keep numeric order.
        if (Collator.sortKey(QStringLiteral("2")).compare(Collator.sortKey(QStringLiteral("10"))) < 0) {
            std::vector<QCollatorSortKey> Keys; Keys.reserve(std::size_t(Count));
            for (const auto& N : Names) Keys.push_back(Collator.sortKey(N.leaf_));
            std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return Keys[std::size_t(A)].compare(Keys[std::size_t(B)]) < 0; });
        } else std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return Collator.compare(Names[std::size_t(A)].leaf_, Names[std::size_t(B)].leaf_) < 0; });
        break;
    }
    case CounterOrder::Date: {
        Identity(); std::vector<qint64> Times; Times.reserve(std::size_t(Count));
        for (const auto& E : Sources) {
            const auto& D = Rule.dateSource_ == 1 ? E.captured_ : Rule.dateSource_ == 2 ? E.created_ : E.modified_;
            Times.push_back((D.isValid() ? D : E.modified_).toMSecsSinceEpoch());
        }
        std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return Times[std::size_t(A)] < Times[std::size_t(B)]; });
        break;
    }
    case CounterOrder::Size: Identity(); std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return Sources[A].size_ < Sources[B].size_; }); break;
    case CounterOrder::Selection: Identity(); break;
    }

    // Counter index per ordered row: excluded rows take no number, pairs share one.
    QList<int> CounterIndex(Count, -1); QHash<QString, int> Pairs; int Next = 0;
    for (int Position = 0; Position < Count; ++Position) {
        const int Source = Order[Position]; if (Input.excluded_.contains(Source)) continue;
        if (!Rule.pairs_) { CounterIndex[Position] = Next++; continue; }
        auto Found = Pairs.constFind(Names[std::size_t(Source)].pair_);
        if (Found == Pairs.cend()) Found = Pairs.insert(Names[std::size_t(Source)].pair_, Next++);
        CounterIndex[Position] = *Found;
    }

    // One environment for every row; only the folder names change per row.
    MaskEnvironment Env;
    Env.start_ = Rule.start_; Env.step_ = Rule.step_; Env.digits_ = Rule.digits_; Env.counterCount_ = qMax(Next, 1);
    Env.dateSource_ = Rule.dateSource_; Env.dateFallback_ = Rule.dateFallback_; Env.offsetSeconds_ = Rule.dateOffsetSeconds_;
    Env.dateFormat_ = Rule.dateFormat_.isEmpty() ? QStringLiteral("yyyy-MM-dd") : Rule.dateFormat_;
    const auto RowFor = [&](int Position) {
        const int Source = Order[Position]; const auto& N = Names[std::size_t(Source)]; const auto& F = Folders[N.folder_];
        Env.parentName_ = Input.parentName_.isEmpty() ? F.parent_ : Input.parentName_; Env.grandName_ = F.grand_;
        MaskRow Row; Row.entry_ = &Sources[Source]; Row.stem_ = N.stem_; Row.extension_ = N.ext_; Row.counter_ = CounterIndex[Position]; Row.row_ = Position;
        return Row;
    };
    if (Input.column_) Env.column_ = [&](const QString& Id, int Position) { return Input.column_(Id, Sources[Order[Position]]); };
    // @key counters: index inside the key's value group, pairs counted once. The key is compiled once, not per row.
    QHash<QString, QPair<QList<int>, int>> Keys;
    QStringList KeyBodies = NameProgram.CounterKeys() + ExtProgram.CounterKeys() + ReplaceProgram.CounterKeys();
    KeyBodies.removeDuplicates();
    for (const auto& Key : KeyBodies) {
        const auto Program = CompileMask('[' + Key + ']');
        QHash<QString, QHash<QString, int>> Groups; QHash<QString, int> Plain; QList<int> Index(Count, 0); int Max = 0;
        for (int Position = 0; Position < Count; ++Position) {
            if (Stopped(Position)) return {};
            if (CounterIndex[Position] < 0) continue;
            const auto Row = RowFor(Position);
            const auto Value = Program.HasError() ? QString() : EvaluateMask(Program, Row, Env).Text();
            int At;
            if (Rule.pairs_) {
                auto& Group = Groups[Value]; const auto& Pair = Names[std::size_t(Order[Position])].pair_;
                auto Found = Group.constFind(Pair); if (Found == Group.cend()) Found = Group.insert(Pair, int(Group.size()));
                At = *Found;
            } else At = Plain[Value]++;
            Index[Position] = At; Max = qMax(Max, At);
        }
        Keys.insert(Key, {Index, Max});
    }
    Env.keyIndex_ = [&](const QString& Key, int Position) -> std::pair<int, int> { const auto Found = Keys.constFind(Key); return Found == Keys.cend() ? std::pair(0, 0) : std::pair(Found->first.value(Position), Found->second); };

    const auto EmptyName = QObject::tr("이름이 비어 있습니다."), NoIdentity = QObject::tr("원본 확인 실패 또는 링크 미지원");
    QList<RenameRow> Rows; Rows.reserve(Count);
    QStringList TargetKey; TargetKey.reserve(Count);
    for (int Position = 0; Position < Count; ++Position) {
        if (Stopped(Position)) return {};
        const int Source = Order[Position]; const auto& E = Sources[Source]; const auto& Info = Names[std::size_t(Source)];
        RenameRow Row; Row.source_ = E; Row.sourceIndex_ = Source;
        if (Input.excluded_.contains(Source)) {
            Row.target_ = E.path_; Row.status_ = RenameStatus::Excluded;
            const auto Split = SplitLeaf(Info.leaf_, E.directory_); Row.nameParts_ = {{Split.first, MaskGroup::Literal}};
            if (!Split.second.isEmpty()) Row.extParts_ = {{Split.second, MaskGroup::Literal}};
            Rows.append(Row); TargetKey.append(Info.key_); continue;
        }
        const auto MaskRowValue = RowFor(Position);
        auto NameResult = EvaluateMask(NameProgram, MaskRowValue, Env), ExtResult = EvaluateMask(ExtProgram, MaskRowValue, Env);
        QStringList Warnings = NameResult.warnings_ + ExtResult.warnings_, Errors = NameResult.errors_ + ExtResult.errors_;
        auto NameParts = NameResult.parts_, ExtParts = ExtResult.parts_;
        auto Name = JoinParts(NameParts), Ext = JoinParts(ExtParts);
        if (!Rule.find_.isEmpty() && RuleError.isEmpty()) {
            const auto Subject = Rule.includeExtension_ && !Ext.isEmpty() ? Name + '.' + Ext : Name;
            QString Out;
            if (Rule.regex_) {
                qsizetype Last = 0; auto Matches = Pattern.globalMatch(Subject);
                while (Matches.hasNext()) {
                    const auto M = Matches.next(); QStringList Captured; for (int G = 0; G <= M.lastCapturedIndex(); ++G) Captured.append(M.captured(G));
                    const auto R = EvaluateMask(ReplaceProgram, MaskRowValue, Env, &Captured);
                    Warnings += R.warnings_; Errors += R.errors_;
                    Out += Subject.mid(Last, M.capturedStart() - Last) + R.Text(); Last = M.capturedEnd();
                    if (Rule.firstOnly_ || M.capturedLength() == 0) { if (M.capturedLength() == 0) { if (Last < Subject.size()) Out += Subject[Last]; ++Last; } if (Rule.firstOnly_) break; }
                }
                if (Last <= Subject.size()) Out += Subject.mid(Last);
            } else {
                const auto Needle = EvaluateMask(FindProgram, MaskRowValue, Env).Text(); Out = Subject;
                if (!Needle.isEmpty()) {
                    const auto Sensitivity = Rule.caseSensitive_ ? Qt::CaseSensitive : Qt::CaseInsensitive;
                    std::optional<QString> Replacement; qsizetype At = 0; Out.clear();
                    for (;;) {
                        const auto Found = Subject.indexOf(Needle, At, Sensitivity);
                        if (Found < 0) { Out += Subject.mid(At); break; }
                        if (!Replacement) { const auto R = EvaluateMask(ReplaceProgram, MaskRowValue, Env); Warnings += R.warnings_; Errors += R.errors_; Replacement = R.Text(); }
                        Out += Subject.mid(At, Found - At) + *Replacement; At = Found + Needle.size();
                        if (Rule.firstOnly_) { Out += Subject.mid(At); break; }
                    }
                }
            }
            if (Out != Subject) {
                if (Rule.includeExtension_ && !E.directory_ && !Ext.isEmpty()) { const auto Dot = Out.lastIndexOf('.'); Name = Dot > 0 ? Out.left(Dot) : Out; Ext = Dot > 0 ? Out.mid(Dot + 1) : QString(); }
                else Name = Out;
                NameParts = {{Name, MaskGroup::Replace}}; ExtParts = Ext.isEmpty() ? QList<MaskPart>{} : QList<MaskPart>{{Ext, MaskGroup::Replace}};
            }
        }
        if (Rule.nameCase_ || Rule.extensionCase_) {
            const auto CasedName = CaseText(Name, Rule.nameCase_), CasedExt = CaseText(Ext, Rule.extensionCase_);
            NameParts = Resplit(NameParts, CasedName); ExtParts = CasedExt.isEmpty() ? QList<MaskPart>{} : Resplit(ExtParts, CasedExt);
            Name = CasedName; Ext = CasedExt;
        }
        if (const auto Affix = Input.affix_.constFind(Source); Affix != Input.affix_.cend()) {
            if (!Affix->first.isEmpty()) NameParts.prepend({Affix->first, MaskGroup::Replace});
            if (!Affix->second.isEmpty()) NameParts.append({Affix->second, MaskGroup::Replace});
            Name = Affix->first + Name + Affix->second; Row.affixed_ = true;
        }
        auto Leaf = Ext.isEmpty() ? Name : Name + '.' + Ext;
        if (const auto Manual = Input.manual_.constFind(Source); Manual != Input.manual_.cend()) {
            Leaf = *Manual; Row.manual_ = true;
            const auto Split = SplitLeaf(Leaf, E.directory_); Name = Split.first;
            NameParts = {{Split.first, MaskGroup::Manual}}; ExtParts = Split.second.isEmpty() ? QList<MaskPart>{} : QList<MaskPart>{{Split.second, MaskGroup::Manual}};
        }
        Row.nameParts_ = std::move(NameParts); Row.extParts_ = std::move(ExtParts); Row.target_ = Folders[Info.folder_].prefix_ + Leaf;
        if (!RuleError.isEmpty()) { Row.status_ = RenameStatus::MaskError; Row.error_ = RuleError; }
        else if (!Errors.isEmpty()) { Row.status_ = RenameStatus::Error; Row.error_ = Errors.first(); }
        // An empty range leaves only ".ext": legal on Windows, but never what a mask meant.
        else if (Name.isEmpty()) { Row.status_ = RenameStatus::Error; Row.error_ = EmptyName; }
        else if (const auto Problem = NameError(Leaf); !Problem.isEmpty()) { Row.status_ = RenameStatus::Error; Row.error_ = Problem; }
        else if (E.identity_.isEmpty()) { Row.status_ = RenameStatus::Error; Row.error_ = NoIdentity; }
        Row.warnings_ = std::move(Warnings);
        TargetKey.append(Leaf.toCaseFolded()); Rows.append(std::move(Row));
    }
    // Names that stay where they are: other folder entries and excluded rows.
    QSet<QString> Originals; Originals.reserve(Count); for (const auto& N : Names) Originals.insert(N.key_);
    QSet<QString> Occupied;
    for (const auto& Name : Input.existing_) if (!Originals.contains(Name)) Occupied.insert(Name);
    for (const auto& Row : Rows) if (Row.status_ == RenameStatus::Excluded) Occupied.insert(Names[std::size_t(Row.sourceIndex_)].key_);
    const auto SourceKey = [&](int RowIndex) -> const QString& { return Names[std::size_t(Rows[RowIndex].sourceIndex_)].key_; };
    const auto Exists = QObject::tr("충돌 · 이미 있음"), Duplicate = QObject::tr("충돌 · 중복 대상 이름"), NumberedNote = QObject::tr("충돌 → 번호 붙임");
    const auto Policy = RenameConflict(qBound(0, Rule.conflict_, 2));
    if (Policy == RenameConflict::Number && RuleError.isEmpty()) {
        // The next free number per base name: without it 100,000 equal names cost n²/2 probes.
        QSet<QString> Used = Occupied; QHash<QString, int> NextNumber;
        for (int I = 0; I < Rows.size(); ++I) {
            auto& Row = Rows[I]; if (Row.status_ != RenameStatus::Ok) continue;
            if (Used.contains(TargetKey[I])) {
                const auto Split = SplitLeaf(Row.target_.mid(qMax(Row.target_.lastIndexOf('/'), Row.target_.lastIndexOf('\\')) + 1), Row.source_.directory_);
                const auto Base = (Split.first + QChar('/') + Split.second).toCaseFolded();
                const auto Suffix = Split.second.isEmpty() ? QString() : '.' + Split.second;
                int N = NextNumber.value(Base, 2); QString Candidate;
                for (;; ++N) { Candidate = QStringLiteral("%1 (%2)").arg(Split.first).arg(N) + Suffix; if (!Used.contains(Candidate.toCaseFolded())) break; }
                NextNumber[Base] = N + 1;
                Row.target_ = Folders[Names[std::size_t(Row.sourceIndex_)].folder_].prefix_ + Candidate;
                Row.nameParts_.append({QStringLiteral(" (%1)").arg(N), MaskGroup::Replace});
                Row.numbered_ = true; Row.warnings_.append(NumberedNote); TargetKey[I] = Candidate.toCaseFolded();
            }
            Used.insert(TargetKey[I]);
        }
    } else {
        QHash<QString, int> Targets; for (int I = 0; I < Rows.size(); ++I) if (Rows[I].status_ == RenameStatus::Ok) ++Targets[TargetKey[I]];
        for (int I = 0; I < Rows.size(); ++I) {
            auto& Row = Rows[I]; if (Row.status_ != RenameStatus::Ok) continue;
            if (Occupied.contains(TargetKey[I]) && TargetKey[I] != SourceKey(I)) { Row.status_ = RenameStatus::Error; Row.error_ = Exists; }
            else if (Targets.value(TargetKey[I]) > 1) { Row.status_ = RenameStatus::Error; Row.error_ = Duplicate; }
        }
        if (Policy == RenameConflict::Skip) {
            // A skipped row keeps its name, so a row that wanted that name is skipped too, and so on down the chain.
            QHash<QString, QList<int>> Wanting; for (int I = 0; I < Rows.size(); ++I) if (Rows[I].status_ == RenameStatus::Ok) Wanting[TargetKey[I]].append(I);
            QList<int> Queue;
            for (int I = 0; I < Rows.size(); ++I) if (Rows[I].status_ == RenameStatus::Error) { Rows[I].status_ = RenameStatus::Skipped; Queue.append(I); }
            while (!Queue.isEmpty()) {
                const int Skipped = Queue.takeLast();
                for (const int I : Wanting.value(SourceKey(Skipped)))
                    if (Rows[I].status_ == RenameStatus::Ok && TargetKey[I] != SourceKey(I)) { Rows[I].status_ = RenameStatus::Skipped; Rows[I].error_ = Exists; Queue.append(I); }
            }
        }
    }
    for (auto& Row : Rows) {
        if (Row.status_ == RenameStatus::Skipped || Row.status_ == RenameStatus::Excluded) { Row.target_ = Row.source_.path_; continue; }
        if (Row.status_ == RenameStatus::Ok && Row.target_ == Row.source_.path_) Row.status_ = RenameStatus::Unchanged;
        if (Row.warnings_.size() > 1) Row.warnings_.removeDuplicates();
    }
    return Rows;
}

ExampleRule DeriveExampleRule(const Rules& Rule, const RenameRow& Row, const QString& EditedLeaf, bool AnchorRight) {
    ExampleRule Result;
    const auto Ext = JoinParts(Row.extParts_);
    if (!Ext.isEmpty() && !EditedLeaf.endsWith('.' + Ext, Qt::CaseInsensitive)) { Result.message_ = QObject::tr("확장자는 확장자 마스크에서 바꿉니다. 이 행만 고칠 수 있습니다."); return Result; }
    const auto O = JoinParts(Row.nameParts_).toUcs4(), E = (Ext.isEmpty() ? EditedLeaf : EditedLeaf.left(EditedLeaf.size() - Ext.size() - 1)).toUcs4();
    qsizetype Lp = 0; while (Lp < O.size() && Lp < E.size() && O[Lp] == E[Lp]) ++Lp;
    qsizetype Ls = 0; while (Ls < O.size() - Lp && Ls < E.size() - Lp && O[O.size() - 1 - Ls] == E[E.size() - 1 - Ls]) ++Ls;
    const auto Om = O.size() - Lp - Ls; const auto Middle = E.mid(Lp, E.size() - Lp - Ls); const auto Em = QString::fromUcs4(Middle.constData(), Middle.size());
    if (Om == 0 && Em.isEmpty()) { Result.message_ = QObject::tr("바뀐 곳이 없습니다."); return Result; }
    auto Literal = Em; Literal.replace('[', QStringLiteral("[[")).replace(']', QStringLiteral("]]"));
    const bool Append = Om == 0 && Ls == 0, Prepend = Om == 0 && Lp == 0;
    if (Rule.name_ == QStringLiteral("[N]") && Rule.find_.isEmpty() && Rule.nameCase_ == 0 && !Row.manual_ && !Row.affixed_) {
        QString Mask;
        if (Append) Mask = QStringLiteral("[N]") + Literal;
        else if (Prepend) Mask = Literal + QStringLiteral("[N]");
        else if (!AnchorRight) Mask = (Lp ? QStringLiteral("[N1-%1]").arg(Lp) : QString()) + Literal + (Ls ? QStringLiteral("[N%1-]").arg(Lp + Om + 1) : QString());
        else Mask = (Lp ? QStringLiteral("[N1--%1]").arg(Ls + Om + 1) : QString()) + Literal + (Ls ? QStringLiteral("[N-%1-]").arg(Ls) : QString());
        if (Mask.isEmpty()) { Result.message_ = QObject::tr("이름이 비게 됩니다."); return Result; }
        Result.ok_ = true; Result.mask_ = true; Result.name_ = Mask; Result.message_ = QObject::tr("모든 행: 이름 마스크를 %1 로 바꿉니다.").arg(Mask); return Result;
    }
    if (!Rule.find_.isEmpty()) { Result.message_ = QObject::tr("찾기·바꾸기를 이미 쓰고 있어 이 행만 고칠 수 있습니다."); return Result; }
    auto Replacement = Literal; Replacement.replace('$', QStringLiteral("$$"));
    if (Append) { Result.find_ = QStringLiteral("$"); Result.replace_ = Replacement; }
    else if (Prepend) { Result.find_ = QStringLiteral("^"); Result.replace_ = Replacement; }
    else if (!AnchorRight) { Result.find_ = (Lp ? QStringLiteral("^(.{%1})").arg(Lp) : QStringLiteral("^")) + (Om ? QStringLiteral(".{%1}").arg(Om) : QString()); Result.replace_ = (Lp ? QStringLiteral("$1") : QString()) + Replacement; }
    else { Result.find_ = (Om ? QStringLiteral(".{%1}").arg(Om) : QString()) + (Ls ? QStringLiteral("(.{%1})$").arg(Ls) : QStringLiteral("$")); Result.replace_ = Replacement + (Ls ? QStringLiteral("$1") : QString()); }
    Result.ok_ = true;
    Result.message_ = QObject::tr("모든 행: 찾기 %1 → 바꾸기 %2 (정규식, 마스크 결과에 적용)").arg(Result.find_, Result.replace_.isEmpty() ? QObject::tr("(비움)") : Result.replace_);
    return Result;
}

QJsonObject MigrateRenamePreset(QJsonObject Preset) {
    if (Preset.value("grammar").toInt() >= 2) return Preset;
    const auto Escape = [](QString Text) { return Text.replace('[', QStringLiteral("[[")).replace(']', QStringLiteral("]]")); };
    const bool Regex = Preset.value("regex").toBool();
    if (!Regex) Preset["find"] = Escape(Preset.value("find").toString());
    auto Replace = Escape(Preset.value("replace").toString()); if (Regex) Replace.replace('$', QStringLiteral("$$"));
    Preset["replace"] = Replace;
    static const QRegularExpression Offset(QStringLiteral("\\[C:(\\d+)\\]"));
    for (const auto* Key : {"name", "extension"}) { auto Mask = Preset.value(Key).toString(); Mask.replace(Offset, QStringLiteral("[C:+\\1]")); if (Preset.contains(Key)) Preset[Key] = Mask; }
    Preset["grammar"] = 2;
    return Preset;
}
} // namespace hc::filetools
