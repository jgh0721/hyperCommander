#pragma once
#include "commonLibs/index/queryKeys.hpp"
#include "UniqueLibs/koreanSearchPattern.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
#include <cmath>
#include "UniqueLibs/indexSearchWire.hpp"
#include <QDate>
#include <QDateTime>
#include <QLocale>
#include <functional>
#include <limits>
#include <optional>
#include <vector>
#include <iterator>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QVarLengthArray>
#include <QtCore/qt_windows.h>
#include <array>
#include <bit>

namespace hc::index
{
    // AND terms only. Quoting the entire term preserves a literal name;
    // quoting the operand allows whitespace in a tag value. No tag value goes
    // to the name index or to the Everything compatibility bridge.
    struct TagExpression
    {
        struct Term { QString key_, op_; meta::TagValue value_; };
        QList<Term> terms_;
        QString names_;
        bool valid_ = true;

        static TagExpression Parse(const QString& Text)
        {
            TagExpression Result;
            bool Quoted = false, Or = false;
            QString Word;
            const auto Flush = [&] {
                auto Token = std::exchange(Word, {});
                if (Token.isEmpty()) return;
                const auto Colon = Token.indexOf(':');
                const auto Label = Token.left(Colon);
                QString Key;
                auto Type = meta::Type::Text;
                if (Colon > 0) {
                    for (const auto& Field : tag::Schema) {
                        const auto Id = QString::fromLatin1(Field.id_.data(), Field.id_.size());
                        if (!Label.compare(Id, Qt::CaseInsensitive) ||
                            (!Label.contains('.') && !Label.compare(Id.mid(4), Qt::CaseInsensitive))) {
                            Key = Id;
                            Type = Field.type_;
                            break;
                        }
                    }
                    if (Label.startsWith("tag.raw.") && Label.size() > 8) Key = Label;
                }
                if (Key.isEmpty()) {
                    if (Label.startsWith("tag.", Qt::CaseInsensitive)) Result.valid_ = false;
                    if (!Result.names_.isEmpty()) Result.names_ += ' ';
                    Result.names_ += Token;
                    return;
                }
                auto Operand = Token.mid(Colon + 1);
                QString Op;
                for (const auto& Test : QStringList{"<=", ">=", "=", "<", ">"})
                    if (Operand.startsWith(Test)) { Op = Test; Operand.remove(0, Test.size()); break; }
                if (Operand.size() >= 2 && Operand.front() == '"' && Operand.back() == '"')
                    Operand = Operand.mid(1, Operand.size() - 2);
                Term T{Key, Op};
                bool Ok = true;
                if (Type == meta::Type::Integer) T.value_.value_ = Operand.toLongLong(&Ok);
                else if (Type == meta::Type::Real) {
                    const auto Number = Operand.toDouble(&Ok);
                    Ok &= std::isfinite(Number);
                    T.value_.value_ = Number;
                } else if (Type == meta::Type::DateTime) {
                    const auto Date = QDateTime::fromString(Operand, Qt::ISODateWithMs);
                    Ok = Date.isValid();
                    T.value_.value_ = Date;
                } else {
                    Ok = Op.isEmpty() || Op == "=";
                    T.value_.value_ = Operand.normalized(QString::NormalizationForm_C).toCaseFolded();
                }
                if (!Ok || Operand.isEmpty() || Operand.contains('"')) Result.valid_ = false;
                Result.terms_.append(std::move(T));
            };
            for (const auto C : Text) {
                if (C == '"') Quoted = !Quoted;
                if (!Quoted && C == '|') Or = true;
                if (!Quoted && C.isSpace()) Flush();
                else Word += C;
            }
            Flush();
            if (!Result.terms_.empty() && (Or || Quoted || Text.size() > 4096 || Result.terms_.size() > 32)) Result.valid_ = false;
            return Result;
        }

        QStringList Fields() const
        {
            QStringList Keys;
            for (const auto& T : terms_) if (!Keys.contains(T.key_)) Keys.append(T.key_);
            return Keys;
        }

        bool Matches(const meta::ReadResult& Row) const
        {
            if (!valid_ || Row.state_ != meta::ReadState::Hit) return false;
            for (const auto& T : terms_) {
                const auto It = Row.fields_.constFind(T.key_);
                if (It == Row.fields_.cend() || !std::any_of(It->cbegin(), It->cend(), [&](const meta::TagValue& Item) {
                    return std::visit([&](const auto& Value) {
                        using V = std::decay_t<decltype(Value)>;
                        const auto* Target = std::get_if<V>(&T.value_.value_);
                        if (!Target || Item.truncated_) return false;
                        if constexpr (std::is_same_v<V, QString>) {
                            const auto Fold = Value.normalized(QString::NormalizationForm_C).toCaseFolded();
                            return T.op_.isEmpty() ? Fold.contains(*Target) : Fold == *Target;
                        } else if constexpr (std::is_same_v<V, meta::BinaryRef>) return false;
                        else return T.op_ == ">" ? Value > *Target : T.op_ == "<" ? Value < *Target
                            : T.op_ == ">=" ? Value >= *Target : T.op_ == "<=" ? Value <= *Target : Value == *Target;
                    }, Item.value_);
                })) return false;
            }
            return true;
        }
    };

    class SearchExpression
    {
        enum class Field { Constant, Name, Path, Parent, Extension, Folder, File, Size, Date, Attributes };
        enum class Compare { Equal, Less, LessEqual, Greater, GreaterEqual };
        struct Term {
            Field field_ = Field::Name;
            Compare compare_ = Compare::Equal;
            QRegularExpression pattern_;
            QStringList values_;
            QString gram_;
            QByteArray ascii_, globSuffix_;
            QString directoryLeaf_;
            Qt::CaseSensitivity sensitivity_ = Qt::CaseInsensitive;
            enum Anchor { Contains, Starts, Ends, Exact } anchor_ = Contains;
            bool koreanGram_ = false;
            quint64 number_ = 0;
            quint64 upper_ = 0;     // 날짜는 우측 제외(FILETIME, UTC), 크기는 양끝 포함(바이트)
            // 경로 항이 글자 그대로의 포함·시작 비교면 그 글자(구분자는 /). 부모 폴더 단위 판정(Prepare·MatchesUnder)에 쓴다.
            enum class PathKind : quint8 { None, Contains, Starts } pathKind_ = PathKind::None;
            QString pathLiteral_;
            bool negate_ = false;
        };
        QList<QList<Term>> branches_;
        bool valid_ = true;
        bool paths_ = false;
        bool names_ = false;
        QString root_;
        quint32 flags_ = 0;

        struct Node {
            enum Kind { Leaf, And, Or, Not } kind_;
            int left_ = -1, right_ = -1;
            Term term_;
        };
        QList<Node> nodes_;
        int top_ = -1;
        // 노드 → 경로 항 칸(Prepare·MatchesUnder). LiteralPaths()가 채운다. 식은 질의 하나에서만 쓰므로 mutable로 둔다.
        mutable std::vector<qint8> pathSlots_;
        bool evaluate(int I, const QString& Name, const SearchRow& Row) const
        {
            const auto& N = nodes_[I];
            switch (N.kind_) {
            case Node::And: return evaluate(N.left_, Name, Row) && evaluate(N.right_, Name, Row);
            case Node::Or: return evaluate(N.left_, Name, Row) || evaluate(N.right_, Name, Row);
            case Node::Not: return !evaluate(N.left_, Name, Row);
            default: return matches(N.term_, Name, Row) != N.term_.negate_;
            }
        }

        bool parseEverything(QStringView Text)
        {
            const auto Parsed = EverythingTokens(Text);
            if (!Parsed) return false;
            const auto& Tokens = *Parsed;
            if (Tokens.empty()) return true;
            qsizetype At = 0;
            int Branches = 1;
            const auto Parse = [&](auto&& Self, int Minimum, int Depth) -> int {
                if (At == Tokens.size() || Depth > 32) return -1;
                const auto& T = Tokens[At++];
                int Left;
                if (T.kind_ == '<' || T.kind_ == '!') {
                    Left = Self(Self, T.kind_ == '<' ? 0 : 3, Depth + 1);
                    if (Left < 0) return -1;
                    if (T.kind_ == '<') {
                        if (At == Tokens.size() || Tokens[At++].kind_ != '>') return -1;
                    } else { nodes_.append({Node::Not, Left}); Left = int(nodes_.size() - 1); }
                } else {
                    Node N{Node::Leaf};
                    if (!T.kind_.isNull() || !compile(T.word_, N.term_)) return -1;
                    nodes_.append(std::move(N)); Left = int(nodes_.size() - 1);
                }
                while (At < Tokens.size() && Tokens[At].kind_ != '>') {
                    const bool Or = Tokens[At].kind_ == '|';
                    const int Precedence = Or ? 2 : 1;
                    if (Precedence < Minimum) break;
                    if (Or) { ++At; if (++Branches > 64) return -1; }
                    const auto Right = Self(Self, Precedence + 1, Depth + 1);
                    if (Right < 0) return -1;
                    const auto Constant = [&](int Id) {
                        const auto& N = nodes_[Id];
                        return N.kind_ == Node::Leaf && N.term_.field_ == Field::Constant;
                    };
                    if (Constant(Left) || Constant(Right)) {
                        const auto K = Constant(Left) ? Left : Right;
                        const auto Other = K == Left ? Right : Left;
                        const bool Value = bool(nodes_[K].term_.number_) != nodes_[K].term_.negate_;
                        Left = Value == Or ? K : Other;
                        continue;
                    }
                    nodes_.append({Or ? Node::Or : Node::And, Left, Right});
                    Left = int(nodes_.size() - 1);
                }
                return Left;
            };
            top_ = Parse(Parse, 0, 0);
            return top_ >= 0 && At == Tokens.size();
        }

        static void regexCandidate(QStringView Pattern, Term& T)
        {
            if (T.field_ != Field::Name) return;
            if (Pattern.startsWith(u'^')) Pattern = Pattern.sliced(1);
            if (Pattern.endsWith(u'$')) Pattern = Pattern.chopped(1);
            QString Text;
            if (Pattern.startsWith(u"(?:[")) {
                while (!Pattern.isEmpty()) {
                    if (Pattern.size() < 5 || !Pattern.startsWith(u"(?:[")) return;
                    const auto Initial = Pattern[4];
                    const auto Atom = quickfind::ChoseongAtom(quickfind::ChoseongIndex(Initial));
                    if (Atom.isEmpty() || !Pattern.startsWith(Atom)) return;
                    Text += Initial;
                    Pattern = Pattern.sliced(Atom.size());
                }
                T.koreanGram_ = true;
            } else {
                // Only a wholly literal regular expression can be reduced this way.
                for (qsizetype I = 0; I < Pattern.size(); ++I) {
                    auto C = Pattern[I];
                    if (C == u'\\') {
                        if (++I == Pattern.size()) return;
                        C = Pattern[I];
                        if (C != u'.' && !(C.unicode() >= 0xac00 && C.unicode() <= 0xd7a3)) return;
                    } else if (!((C.unicode() < 128 && C.isLetterOrNumber()) || C == u'_' || C == u'-'
                        || (C.unicode() >= 0xac00 && C.unicode() <= 0xd7a3))) return;
                    Text += C;
                }
            }
            T.gram_ = std::move(Text);
        }

        bool compile(QString Word, Term& T)
        {
            if (Word.startsWith('!')) { T.negate_ = true; Word.remove(0, 1); }
            bool Sensitive = flags_ & MatchCase, Whole = flags_ & MatchWord, Raw = false, Literal = false;
            QString Mode = "contains";
            while (Word.contains(':')) {
                const auto Key = Word.section(':', 0, 0).toLower();
                if (Key.size() == 1 && Key.front().isLetter()) {
                    Word = QDir::fromNativeSeparators(Word);
                    if (!root_.isEmpty() && (Word.size() <= 3 || root_.front().toCaseFolded() != Word.front().toCaseFolded())) {
                        T.field_ = Field::Constant;
                        T.number_ = root_.startsWith(Word, Qt::CaseInsensitive);
                        return true;
                    }
                    T.field_ = Field::Path; paths_ = true; Mode = "starts"; break;
                }
                Word = Word.sliced(Key.size() + 1);
                const auto* Entry = FindQueryKey(Key);
                if (!Entry) return false;
                switch (Entry->key_) {
                case QueryKey::Case: Sensitive = true; continue;
                case QueryKey::NoCase: Sensitive = false; continue;
                case QueryKey::Word: Whole = true; continue;
                case QueryKey::Starts: Mode = "starts"; continue;
                case QueryKey::Ends: Mode = "ends"; continue;
                case QueryKey::Exact: Mode = "exact"; continue;
                case QueryKey::Regex: Raw = true; break;
                case QueryKey::Literal: Literal = true; break;
                case QueryKey::Path: T.field_ = Field::Path; paths_ = true; continue;
                case QueryKey::Parent: T.field_ = Field::Parent; paths_ = true; break;
                case QueryKey::Extension: T.field_ = Field::Extension; break;
                case QueryKey::Size: T.field_ = Field::Size; break;
                case QueryKey::Date: T.field_ = Field::Date; break;
                case QueryKey::Attributes: T.field_ = Field::Attributes; break;
                case QueryKey::File: T.field_ = Field::File; break;
                case QueryKey::Folder: T.field_ = Field::Folder; break;
                case QueryKey::Name: continue;
                case QueryKey::Tag: return false;
                }
                break;
            }
            // 경로 구분자(\ 또는 /)가 든 단어는 이름이 아니라 전체 경로에서 찾는다(Everything과 같다). 파일 이름에는 두 문자가
            // 들어갈 수 없으므로 이름 필드로 두면 항상 0건이었다. 아래 경로 처리에서 \를 /로 바꿔 두 표기를 같게 본다.
            if (!Raw && T.field_ == Field::Name && (Word.contains(QChar(92)) || Word.contains('/'))) { T.field_ = Field::Path; paths_ = true; }
            if (T.field_ == Field::File || T.field_ == Field::Folder) {
                if (Word.isEmpty()) return true;
            } else if (Word.isEmpty()) return false;
            if (T.field_ == Field::Extension) {
                names_ = true;
                T.values_ = Word.toCaseFolded().split(QRegularExpression("[;,]"), Qt::SkipEmptyParts);
                if (T.values_.size() == 1) {
                    T.gram_ = "." + T.values_.front();
                    if (std::all_of(T.values_.front().cbegin(), T.values_.front().cend(), [](QChar C) { return C.unicode() < 128; }))
                        T.ascii_ = T.values_.front().toUtf8();
                }
                return !T.values_.empty();
            }
            if (T.field_ == Field::Parent) { T.values_ = {QDir::cleanPath(QDir::fromNativeSeparators(Word))}; return true; }
            if (T.field_ == Field::Attributes) {
                for (auto C : Word.toLower()) {
                    if (C == 'h') T.number_ |= FILE_ATTRIBUTE_HIDDEN;
                    else if (C == 's') T.number_ |= FILE_ATTRIBUTE_SYSTEM;
                    else if (C == 'r') T.number_ |= FILE_ATTRIBUTE_READONLY;
                    else if (C == 'd') T.number_ |= FILE_ATTRIBUTE_DIRECTORY;
                    else if (C == 'a') T.number_ |= FILE_ATTRIBUTE_ARCHIVE;
                    else return false;
                }
                return T.number_ != 0;
            }
            if (T.field_ == Field::Size || T.field_ == Field::Date) {
                const bool HasComparison = Word.startsWith('=') || Word.startsWith('>') || Word.startsWith('<');
                if (Word.startsWith(">=")) { T.compare_ = Compare::GreaterEqual; Word.remove(0, 2); }
                else if (Word.startsWith("<=")) { T.compare_ = Compare::LessEqual; Word.remove(0, 2); }
                else if (Word.startsWith('>')) { T.compare_ = Compare::Greater; Word.remove(0, 1); }
                else if (Word.startsWith('<')) { T.compare_ = Compare::Less; Word.remove(0, 1); }
                else if (Word.startsWith('=')) Word.remove(0, 1);
                if (T.field_ == Field::Date) {
                    // 날짜는 현지 시각의 [시작, 끝) 구간으로 푼다. "시작..끝"은 두 날짜를 잇는 구간이다.
                    std::optional<std::pair<quint64, quint64>> Range;
                    if (const auto Dots = Word.indexOf(".."); Dots >= 0) {
                        if (T.compare_ != Compare::Equal) return false;
                        const auto From = DateRange(Word.left(Dots)), To = DateRange(Word.mid(Dots + 2));
                        if (From && To && From->first < To->second) Range = std::pair{From->first, To->second};
                    } else Range = DateRange(Word);
                    if (!Range) return false;
                    T.number_ = Range->first;
                    T.upper_ = Range->second;
                    return true;
                }
                static const QRegularExpression Units("^([0-9]+(?:[.][0-9]+)?)(b|kb|mb|gb|tb)?$", QRegularExpression::CaseInsensitiveOption);
                const auto Bytes = [](QStringView Value, quint64& Result) {
                    const auto M = Units.matchView(Value);
                    if (!M.hasMatch()) return false;
                    const auto Unit = M.captured(2).toLower();
                    const auto Exponent = QStringList{"kb", "mb", "gb", "tb"}.indexOf(Unit) + 1;
                    const auto Number = M.captured(1).toDouble() * double(quint64(1) << (10 * Exponent));
                    if (!std::isfinite(Number) || Number >= double(UINT64_MAX)) return false;
                    Result = quint64(Number);
                    return true;
                };
                if (const auto Dots = Word.indexOf(".."); Dots >= 0) {
                    return !HasComparison && Bytes(QStringView(Word).first(Dots), T.number_)
                        && Bytes(QStringView(Word).sliced(Dots + 2), T.upper_) && T.number_ <= T.upper_;
                }
                if (!Bytes(Word, T.number_)) return false;
                T.upper_ = T.number_;
                return true;
            }
            if ((flags_ & MatchPath) && T.field_ == Field::Name) { T.field_ = Field::Path; paths_ = true; }
            if (T.field_ == Field::Path && !Raw) {
                Word = QDir::fromNativeSeparators(Word);
                if (Mode == "starts" && !Whole && !T.negate_ && Word.endsWith('/') && Word.size() > 3
                    && std::all_of(Word.cbegin(), Word.cend(), [](QChar C) { return C.unicode() < 128 && C != '*' && C != '?'; }))
                    T.directoryLeaf_ = Word.chopped(1).section('/', -1);
            }
            if (T.field_ != Field::Path) {
                names_ = true;
                if (Raw) regexCandidate(Word, T);
                if (!Raw && !Word.contains('[') && !Word.contains(']') && !Word.contains(QChar(92))) {
                    const auto Parts = Literal ? QStringList{Word} : Word.split(QRegularExpression("[*?]"), Qt::SkipEmptyParts);
                    for (const auto& Part : Parts) {
                        if (Part.size() <= T.gram_.size()) continue;
                        const bool Korean = std::all_of(Part.cbegin(), Part.cend(), [](QChar C) {
                            return (C.unicode() >= 0xac00 && C.unicode() <= 0xd7a3) || quickfind::ChoseongIndex(C) >= 0;
                        });
                        if (Korean || std::all_of(Part.cbegin(), Part.cend(), [](QChar C) { return C.unicode() < 128; })) {
                            T.gram_ = Part; T.koreanGram_ = Korean;
                        }
                    }
                }
            }
            if (!Raw && !Whole && (T.field_ == Field::Name || T.field_ == Field::Folder || T.field_ == Field::File)
                && (Literal || (!Word.contains('*') && !Word.contains('?')))
                && std::all_of(Word.cbegin(), Word.cend(), [](QChar Ch) { return Ch.unicode() < 128; })) {
                T.ascii_ = Word.toLatin1();
                T.sensitivity_ = Sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
                T.anchor_ = Mode == "exact" ? Term::Exact : Mode == "starts" ? Term::Starts : Mode == "ends" ? Term::Ends : Term::Contains;
            }
            if (!Raw && !Literal && !Whole && T.field_ == Field::Name && Word.count('*') == 1
                && !Word.startsWith('*') && !Word.endsWith('*') && !Word.contains('?') && !Word.contains('[') && !Word.contains(']')
                && !Word.contains(QChar(92)) && std::all_of(Word.cbegin(), Word.cend(), [](QChar Ch) { return Ch.unicode() < 128; })) {
                T.ascii_ = Word.section('*', 0, 0).toLatin1();
                T.globSuffix_ = Word.section('*', 1).toLatin1();
                T.sensitivity_ = Sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            }
            auto Pattern = Raw ? Word : Literal ? QRegularExpression::escape(Word) : quickfind::KoreanSearchPattern(Word, "contains", -1, !(flags_ & DisableInitials));
            if (!Raw && !Literal && (Word.contains('*') || Word.contains('?')))
                Pattern = QRegularExpression::wildcardToRegularExpression(Word, QRegularExpression::NonPathWildcardConversion);
            if (Whole) Pattern = "(?<![A-Za-z0-9])(?:" + Pattern + ")(?![A-Za-z0-9])";
            if (Mode == "starts" || Mode == "exact") Pattern.prepend('^');
            if (Mode == "ends" || Mode == "exact") Pattern.append('$');
            // 와일드카드·정규식·단어 경계·한글(음절은 NFC/NFD 둘 다, 자모는 초성 패턴으로 찾는다) 없이 글자 그대로인 경로 항은
            // 부모 폴더 단위로 판정할 수 있다(Prepare·MatchesUnder). 그 밖의 경로 항은 항목마다 전체 경로에 정규식을 돌린다.
            if (T.field_ == Field::Path && !Raw && !Whole && (Mode == "contains" || Mode == "starts")
                && (Literal || (!Word.contains('*') && !Word.contains('?')))
                && std::none_of(Word.cbegin(), Word.cend(), [](QChar C) { return C.unicode() >= 0x1100 && C.unicode() <= 0xd7ff; })) {
                T.pathKind_ = Mode == "starts" ? Term::PathKind::Starts : Term::PathKind::Contains;
                T.pathLiteral_ = Word;
                T.sensitivity_ = Sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            }
            T.pattern_ = QRegularExpression(Pattern, Sensitive ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
            T.pattern_.optimize();
            return T.pattern_.isValid();
        }
        static bool matches(const Term& T, const QString& Name, const SearchRow& Row)
        {
            const bool Folder = Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
            switch (T.field_) {
            case Field::Constant: return T.number_ != 0;
            case Field::Folder: case Field::File:
                if (Folder != (T.field_ == Field::Folder)) return false;
                [[fallthrough]];
            case Field::Name: return T.pattern_.pattern().isEmpty() || T.pattern_.match(Name).hasMatch();
            case Field::Path: return T.pattern_.match(Row.path_).hasMatch();
            case Field::Parent: return !QFileInfo(Row.path_).path().compare(T.values_.front(), Qt::CaseInsensitive);
            case Field::Extension: {
                const auto Dot = Name.lastIndexOf('.');
                return !Folder && Dot >= 0 && T.values_.contains(Name.sliced(Dot + 1).toCaseFolded());
            }
            case Field::Attributes: return (Row.attributes_ & T.number_) == T.number_;
            case Field::Size: {
                const auto Value = Row.size_;
                switch (T.compare_) {
                case Compare::Equal: return Value >= T.number_ && Value <= T.upper_;
                case Compare::Less: return Value < T.number_;
                case Compare::LessEqual: return Value <= T.number_;
                case Compare::Greater: return Value > T.number_;
                case Compare::GreaterEqual: return Value >= T.number_;
                }
                return false;
            }
            case Field::Date: {
                // 날짜 항은 [number_, upper_) 구간이다. ">날짜"는 그날이 끝난 뒤, "<=날짜"는 그날이 끝나기 전까지다(Everything과 같다).
                const auto Value = Row.modified_;
                switch (T.compare_) {
                case Compare::Equal: return Value >= T.number_ && Value < T.upper_;
                case Compare::Less: return Value < T.number_;
                case Compare::LessEqual: return Value < T.upper_;
                case Compare::Greater: return Value >= T.upper_;
                case Compare::GreaterEqual: return Value >= T.number_;
                }
                return false;
            }
            }
            return false;
        }

        // 날짜 말을 현지 시각 [시작, 끝) 구간(FILETIME, UTC)으로 푼다. 지원: today · yesterday · this/last week·month·year,
        // last<N>|past<N> days·weeks·months·years(지금부터 거슬러 올라간 기간), yyyy · yyyy-mm · yyyy-mm-dd(구분자 - / .).
        static std::optional<std::pair<quint64, quint64>> DateRange(QString Text)
        {
            using Range = std::pair<quint64, quint64>;
            Text = Text.trimmed().toLower();
            const auto FileTime = [](const QDateTime& Time) { return quint64(Time.toMSecsSinceEpoch()) * 10000ULL + 116444736000000000ULL; };
            const auto Days = [&](QDate First, QDate End) -> std::optional<Range> {
                if (!First.isValid() || !End.isValid() || First < QDate(1601, 1, 2) || First >= End) return {};
                return Range{FileTime(QDateTime(First, QTime(0, 0))), FileTime(QDateTime(End, QTime(0, 0)))};
            };
            const auto Today = QDate::currentDate();
            const auto WeekStart = [](QDate Day) {
                const int First = int(QLocale::system().firstDayOfWeek());
                return Day.addDays(-((Day.dayOfWeek() - First + 7) % 7));
            };
            if (Text == "today") return Days(Today, Today.addDays(1));
            if (Text == "yesterday") return Days(Today.addDays(-1), Today);
            if (Text == "thisweek" || Text == "lastweek") {
                const auto Start = WeekStart(Today).addDays(Text == "lastweek" ? -7 : 0);
                return Days(Start, Start.addDays(7));
            }
            if (Text == "thismonth" || Text == "lastmonth") {
                const auto Start = QDate(Today.year(), Today.month(), 1).addMonths(Text == "lastmonth" ? -1 : 0);
                return Days(Start, Start.addMonths(1));
            }
            if (Text == "thisyear" || Text == "lastyear") {
                const QDate Start(Today.year() - (Text == "lastyear" ? 1 : 0), 1, 1);
                return Days(Start, Start.addYears(1));
            }
            static const QRegularExpression Rolling(QStringLiteral("^(?:last|past)([0-9]{1,4})(days?|weeks?|months?|years?)$"));
            if (const auto M = Rolling.match(Text); M.hasMatch()) {
                const int Count = M.captured(1).toInt();
                const auto Unit = M.captured(2);
                const auto Now = QDateTime::currentDateTime();
                const auto Start = Unit.startsWith(u"day") ? Now.addDays(-Count) : Unit.startsWith(u"week") ? Now.addDays(-7LL * Count)
                    : Unit.startsWith(u"month") ? Now.addMonths(-Count) : Now.addYears(-Count);
                if (!Start.isValid() || Start.date() < QDate(1601, 1, 2)) return {};
                return Range{FileTime(Start), std::numeric_limits<quint64>::max()};
            }
            static const QRegularExpression Absolute(QStringLiteral("^([0-9]{4})(?:[-/.]([0-9]{1,2})(?:[-/.]([0-9]{1,2}))?)?$"));
            if (const auto M = Absolute.match(Text); M.hasMatch()) {
                const int Year = M.captured(1).toInt();
                if (M.captured(2).isEmpty()) return Days(QDate(Year, 1, 1), QDate(Year + 1, 1, 1));
                const QDate Month(Year, M.captured(2).toInt(), 1);
                if (M.captured(3).isEmpty()) return Month.isValid() ? Days(Month, Month.addMonths(1)) : std::nullopt;
                const QDate Day(Year, M.captured(2).toInt(), M.captured(3).toInt());
                return Day.isValid() ? Days(Day, Day.addDays(1)) : std::nullopt;
            }
            return {};
        }

        // 단순 문법(branches_: AND 묶음의 OR)도 식 트리로 만든다. 색인 가속(후보 블록·이름 그룹·한 글자·크기 범위·부모 고정)은
        // 트리(nodes_)만 보므로, 트리가 없으면 Select가 모든 항목을 문자열로 바꿔 정규식을 돌렸다(호스트 625만 항목 2~3.5초).
        void buildTree()
        {
            int Top = -1;
            for (const auto& Branch : std::as_const(branches_)) {
                int Left = -1;
                for (const auto& T : Branch) {
                    nodes_.append({Node::Leaf, -1, -1, T});
                    const int Leaf = int(nodes_.size() - 1);
                    if (Left < 0) Left = Leaf;
                    else { nodes_.append({Node::And, Left, Leaf}); Left = int(nodes_.size() - 1); }
                }
                if (Left < 0) continue;
                if (Top < 0) Top = Left;
                else { nodes_.append({Node::Or, Top, Left}); Top = int(nodes_.size() - 1); }
            }
            top_ = Top;
        }
    public:
        explicit SearchExpression(const QString& Text, bool Everything = false, QString Root = {}, quint32 Flags = 0) : root_(std::move(Root)), flags_(Flags)
        {
            if (Text.size() > 4096) { valid_ = false; return; }
            if (Flags & MatchRegex) {
                Term T;
                paths_ = Flags & MatchPath;
                names_ = !paths_;
                T.field_ = paths_ ? Field::Path : Field::Name;
                T.pattern_ = QRegularExpression(Text, (Flags & MatchCase) ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
                valid_ = T.pattern_.isValid();
                regexCandidate(Text, T);
                nodes_.append({Node::Leaf, -1, -1, std::move(T)});
                top_ = 0;
                return;
            }
            if (Everything && !Text.trimmed().isEmpty()) { valid_ = parseEverything(Text); return; }
            branches_.append(QList<Term>{});
            QString Word;
            bool Quoted = false;
            const auto Flush = [&] {
                if (Word.isEmpty()) return;
                Term T;
                valid_ = compile(std::exchange(Word, {}), T);
                if (valid_) branches_.back().append(std::move(T));
            };
            for (const auto C : Text) {
                if (!valid_) break;
                if (C == '"') Quoted = !Quoted;
                else if (!Quoted && (C.isSpace() || C == '|')) {
                    Flush();
                    if (C == '|') {
                        if (!valid_ || branches_.back().empty() || branches_.size() >= 64) { valid_ = false; break; }
                        branches_.append(QList<Term>{});
                    }
                } else Word.append(C);
            }
            if (valid_) Flush();
            valid_ = valid_ && !Quoted && !(branches_.size() > 1 && branches_.back().empty());
            if (valid_) buildTree();
        }
        std::optional<std::pair<quint64,quint64>> SizeRange() const
        {
            using Range = std::pair<quint64,quint64>;
            const auto Walk = [&](auto&& Self, int I) -> std::optional<Range> {
                const auto& N = nodes_[I];
                if (N.kind_ == Node::And) {
                    const auto A = Self(Self, N.left_), B = Self(Self, N.right_);
                    if (!A) return B;
                    if (!B) return A;
                    return Range{std::max(A->first, B->first), std::min(A->second, B->second)};
                }
                const auto& T = N.term_;
                if (N.kind_ != Node::Leaf || T.negate_ || T.field_ != Field::Size) return {};
                switch (T.compare_) {
                case Compare::Equal: return Range{T.number_, T.upper_};
                case Compare::Less: return T.number_ ? Range{0, T.number_ - 1} : Range{1, 0};
                case Compare::LessEqual: return Range{0, T.number_};
                case Compare::Greater: return T.number_ < UINT64_MAX ? Range{T.number_ + 1, UINT64_MAX} : Range{1, 0};
                case Compare::GreaterEqual: return Range{T.number_, UINT64_MAX};
                }
                return {};
            };
            return top_ < 0 ? std::nullopt : Walk(Walk, top_);
        }

        std::optional<QString> ExactParent() const
        {
            if (top_ < 0 || nodes_[top_].kind_ != Node::Leaf) return {};
            const auto& T = nodes_[top_].term_;
            return T.field_ == Field::Parent && !T.negate_ ? std::optional(T.values_.front()) : std::nullopt;
        }
        // A missing block set represents all blocks. Only positive terms can narrow a search.
        using Blocks = std::optional<std::vector<quint32>>;
        Blocks CandidateSet(const std::function<Blocks(const QString&, bool)>& Lookup) const
        {
            if (top_ < 0) return {};
            const auto Walk = [&](auto&& Self, int I) -> Blocks {
                const auto& N = nodes_[I];
                if (N.kind_ == Node::Not) return {};
                if (N.kind_ == Node::Leaf) {
                    const auto& T = N.term_;
                    if (T.negate_) return {};
                    if (T.field_ == Field::Constant && !T.number_) return std::vector<quint32>{};
                    auto Result = T.gram_.isEmpty() ? Blocks{} : Lookup(T.gram_, T.koreanGram_);
                    if (!T.globSuffix_.isEmpty()) {
                        const auto Prefix = QString::fromLatin1(T.ascii_);
                        const auto Other = Lookup(T.gram_ == Prefix ? QString::fromLatin1(T.globSuffix_) : Prefix, false);
                        if (!Result) return Other;
                        if (Other) {
                            std::vector<quint32> Both;
                            std::set_intersection(Result->begin(), Result->end(), Other->begin(), Other->end(), std::back_inserter(Both));
                            return Both;
                        }
                    }
                    return Result;
                }
                auto Left = Self(Self, N.left_);
                if (!Left && N.kind_ == Node::Or) return {};
                auto Right = Self(Self, N.right_);
                if (!Left) return Right;
                if (!Right) return N.kind_ == Node::And ? Left : Blocks{};
                std::vector<quint32> Result;
                if (N.kind_ == Node::Or) std::set_union(Left->begin(), Left->end(), Right->begin(), Right->end(), std::back_inserter(Result));
                else std::set_intersection(Left->begin(), Left->end(), Right->begin(), Right->end(), std::back_inserter(Result));
                return Result;
            };
            return Walk(Walk, top_);
        }
        int GroupPath() const
        {
            if (top_ < 0 || nodes_[top_].kind_ != Node::And) return -1;
            const auto& Top = nodes_[top_];
            for (const auto I : {Top.left_, Top.right_}) {
                const auto Other = I == Top.left_ ? Top.right_ : Top.left_;
                // 부정한 확장자(!ext:)는 후보를 좁히지 못한다. 그때는 묶음 경로 대신 부모 폴더 단위 경로 판정(LiteralPaths)이 빠르다.
                if (nodes_[I].kind_ == Node::Leaf && nodes_[I].term_.field_ == Field::Path && nodes_[Other].kind_ == Node::Leaf
                    && nodes_[Other].term_.field_ == Field::Extension && !nodes_[Other].term_.negate_) return I;
            }
            return -1;
        }
        QString DirectoryLeaf(int I) const { return nodes_[I].term_.directoryLeaf_; }
        bool MatchesGroupPath(int I, const QString& Path) const
        {
            const auto& T = nodes_[I].term_;
            return T.pattern_.match(Path).hasMatch() != T.negate_;
        }
        bool NameGroups() const
        {
            if (!valid_ || top_ < 0 || (paths_ && GroupPath() < 0)) return false;
            return std::none_of(nodes_.begin(), nodes_.end(), [](const Node& N) {
                const auto F = N.term_.field_;
                return F == Field::Size || F == Field::Date || F == Field::Attributes;
            });
        }
        int SingleLetter() const
        {
            if (!valid_ || top_ < 0 || nodes_[top_].kind_ != Node::Leaf) return -1;
            const auto& T = nodes_[top_].term_;
            if (T.field_ != Field::Name || T.negate_ || T.sensitivity_ != Qt::CaseInsensitive || T.anchor_ != Term::Contains
                || !T.globSuffix_.isEmpty() || T.ascii_.size() != 1) return -1;
            const auto C = T.ascii_[0] | 0x20;
            return C >= 'a' && C <= 'z' ? C - 'a' : -1;
        }
        std::optional<bool> DirectoryFilter() const
        {
            if (!valid_ || top_ < 0 || nodes_[top_].kind_ != Node::Leaf) return {};
            const auto& T = nodes_[top_].term_;
            if ((T.field_ != Field::File && T.field_ != Field::Folder) || !T.pattern_.pattern().isEmpty()) return {};
            return (T.field_ == Field::Folder) != T.negate_;
        }
        bool MatchesGroup(QByteArrayView Bytes, bool Folder) const
        {
            QString Name;
            const auto Leaf = [&](const Term& T) {
                if (T.field_ == Field::Constant) return T.number_ != 0;
                if ((T.field_ == Field::Folder && !Folder) || (T.field_ == Field::File && Folder)) return false;
                if (T.field_ == Field::Path) return !T.negate_; // Verified per matching row.
                if (T.field_ == Field::Extension && Folder) return false;
                if (!T.ascii_.isEmpty()) {
                    auto Value = Bytes;
                    if (T.field_ == Field::Extension) {
                        const auto Dot = Value.lastIndexOf('.');
                        if (Dot < 0) return false;
                        Value = Value.sliced(Dot + 1);
                    }
                    // Unicode normalization and PCRE case folding require the full matcher for non-ASCII.
                    if (std::all_of(Value.begin(), Value.end(), [](char C) { return quint8(C) < 128; }) && !Value.contains('\n')) {
                        const auto N = T.ascii_.size();
                        if (!T.globSuffix_.isEmpty())
                            return Value.size() >= N + T.globSuffix_.size() && Value.first(N).compare(T.ascii_, T.sensitivity_) == 0
                                && Value.last(T.globSuffix_.size()).compare(T.globSuffix_, T.sensitivity_) == 0;
                        if (T.field_ == Field::Extension || T.anchor_ == Term::Exact) return Value.compare(T.ascii_, T.sensitivity_) == 0;
                        if (Value.size() < N) return false;
                        if (T.anchor_ == Term::Starts) return Value.first(N).compare(T.ascii_, T.sensitivity_) == 0;
                        if (T.anchor_ == Term::Ends) return Value.last(N).compare(T.ascii_, T.sensitivity_) == 0;
                        if (T.sensitivity_ == Qt::CaseSensitive) return Value.contains(T.ascii_);
                        if (N == 1) {
                            const char C = T.ascii_[0];
                            return Value.contains(C) || (C >= 'a' && C <= 'z' && Value.contains(char(C - 32)))
                                || (C >= 'A' && C <= 'Z' && Value.contains(char(C + 32)));
                        }
                        for (qsizetype I = 0; I <= Value.size() - N; ++I)
                            if (Value.sliced(I, N).compare(T.ascii_, Qt::CaseInsensitive) == 0) return true;
                        return false;
                    }
                }
                if (Name.isNull()) Name = QString::fromUtf8(Bytes).normalized(QString::NormalizationForm_C);
                return matches(T, Name, {{}, 0, 0, Folder ? DWORD(FILE_ATTRIBUTE_DIRECTORY) : 0});
            };
            const auto Visit = [&](auto&& Self, int I) -> bool {
                const auto& N = nodes_[I];
                switch (N.kind_) {
                case Node::And: return Self(Self, N.left_) && Self(Self, N.right_);
                case Node::Or: return Self(Self, N.left_) || Self(Self, N.right_);
                case Node::Not: return !Self(Self, N.left_);
                default: return Leaf(N.term_) != N.term_.negate_;
                }
            };
            return Visit(Visit, top_);
        }
        bool NeedsName() const { return names_; }
        bool NeedsPath() const { return paths_; }
        bool Valid() const { return valid_; }
        bool Matches(const QString& Name, const SearchRow& Row) const
        {
            if (top_ >= 0) return valid_ && evaluate(top_, Name, Row);
            return valid_ && std::any_of(branches_.begin(), branches_.end(), [&](const QList<Term>& Branch) {
                return std::all_of(Branch.begin(), Branch.end(), [&](const Term& T) { return matches(T, Name, Row) != T.negate_; });
            });
        }
        // 부모 폴더 단위 경로 판정. 모든 경로 항이 글자 그대로의 포함·시작 비교이거나 parent:이면 참이다. 그러면 항목 경로를
        // 만들지 않고, 부모 폴더마다 한 번 Prepare한 결과와 이름만으로 판정한다(MatchesUnder). 항목마다 전체 경로를 만들면
        // 25만 항목에 0.4초가 걸렸다(호스트 625만 항목이면 약 10초).
        // 포함 비교는 경계에 걸친 위치를 64비트 마스크에 담으므로 64자까지, 시작 비교는 경계 위치 하나라 길이 제한이 없다.
        static constexpr qsizetype MaxPathLeaves = 4, MaxContainsLiteral = 64;
        bool LiteralPaths() const
        {
            if (!valid_ || top_ < 0 || !paths_) return false;
            pathSlots_.assign(nodes_.size(), qint8(-1));
            qsizetype Leaves = 0;
            for (qsizetype I = 0; I < nodes_.size(); ++I) {
                const auto& N = nodes_[I];
                if (N.kind_ != Node::Leaf) continue;
                const auto& T = N.term_;
                if (T.field_ == Field::Path) {
                    if (T.pathKind_ == Term::PathKind::None) return false;
                    if (T.pathKind_ == Term::PathKind::Contains && T.pathLiteral_.size() > MaxContainsLiteral) return false;
                } else if (T.field_ != Field::Parent) continue;
                if (Leaves == MaxPathLeaves) return false;
                pathSlots_[size_t(I)] = qint8(Leaves++);
            }
            return true;
        }
        // 부모 폴더 하나에 대한 경로 항 판정(경로 항 순서대로, 폴더당 36바이트). state_: 1 = 부모 경로만으로 참, 0 = 거짓,
        // -1 = 이름에 달림. spans_: 포함 비교는 비트 K가 켜져 있으면 이름이 글자.mid(K)로 시작할 때 참, 시작 비교는 그 K 값 자체다.
        struct ParentFacts
        {
            std::array<qint8, MaxPathLeaves> state_{};
            std::array<quint64, MaxPathLeaves> spans_{};
        };
        ParentFacts Prepare(const QString& ParentPath) const
        {
            ParentFacts Facts;
            // 항목 경로 = 부모 경로 + '/' + 이름(드라이브 루트 "C:/"는 이미 /로 끝난다).
            const auto Joined = ParentPath.endsWith('/') ? ParentPath : ParentPath + '/';
            for (qsizetype I = 0; I < nodes_.size(); ++I) {
                if (size_t(I) >= pathSlots_.size() || pathSlots_[size_t(I)] < 0) continue;
                const auto& T = nodes_[I].term_;
                auto& State = Facts.state_[size_t(pathSlots_[size_t(I)])];
                auto& Spans = Facts.spans_[size_t(pathSlots_[size_t(I)])];
                if (T.field_ == Field::Parent) { State = !ParentPath.compare(T.values_.front(), Qt::CaseInsensitive); continue; }
                const QStringView Literal(T.pathLiteral_);
                if (T.pathKind_ == Term::PathKind::Contains) {
                    if (Joined.contains(Literal, T.sensitivity_)) { State = 1; continue; }
                    for (qsizetype K = 1; K < Literal.size(); ++K)
                        if (QStringView(Joined).endsWith(Literal.left(K), T.sensitivity_)) Spans |= quint64(1) << K;
                    // 이름에는 /가 없으므로, /가 든 글자가 이름 안에만 있을 수는 없다. 경계에 걸칠 자리도 없으면 이 폴더 아래는 모두 거짓이다.
                    State = !Spans && Literal.contains(u'/') ? 0 : -1;
                } else if (Joined.size() >= Literal.size()) State = Joined.startsWith(Literal, T.sensitivity_) ? 1 : 0;
                else if (Literal.startsWith(Joined, T.sensitivity_)) { State = -1; Spans = quint64(Joined.size()); }
                else State = 0;
            }
            return Facts;
        }
        // Prepare한 부모 아래 항목의 판정. Name은 이름 항용(NFC), Raw는 경로를 이루는 이름 그대로(UTF-8)다. Row.path_는 보지 않는다.
        // 대부분의 항목은 부모 판정만으로 끝나므로 이름 문자열은 필요할 때만 만든다.
        bool MatchesUnder(const ParentFacts& Facts, const QString& Name, QByteArrayView RawUtf8, const SearchRow& Row) const
        {
            QString Raw;
            bool RawReady = false;
            const auto Leaf = [&](qsizetype I) {
                const auto& T = nodes_[I].term_;
                if (T.field_ != Field::Path && T.field_ != Field::Parent) return matches(T, Name, Row);
                const auto Slot = size_t(pathSlots_[size_t(I)]);
                if (Facts.state_[Slot] >= 0) return Facts.state_[Slot] == 1;
                if (!RawReady) { Raw = QString::fromUtf8(RawUtf8); RawReady = true; }
                const QStringView Literal(T.pathLiteral_);
                if (T.pathKind_ == Term::PathKind::Starts) return Raw.startsWith(Literal.mid(qsizetype(Facts.spans_[Slot])), T.sensitivity_);
                if (Raw.contains(Literal, T.sensitivity_)) return true;
                for (auto Spans = Facts.spans_[Slot]; Spans; Spans &= Spans - 1)
                    if (Raw.startsWith(Literal.mid(std::countr_zero(Spans)), T.sensitivity_)) return true;
                return false;
            };
            const auto Visit = [&](auto&& Self, int I) -> bool {
                const auto& N = nodes_[I];
                switch (N.kind_) {
                case Node::And: return Self(Self, N.left_) && Self(Self, N.right_);
                case Node::Or: return Self(Self, N.left_) || Self(Self, N.right_);
                case Node::Not: return !Self(Self, N.left_);
                default: return Leaf(I) != N.term_.negate_;
                }
            };
            return valid_ && top_ >= 0 && Visit(Visit, top_);
        }
        // 경로가 필요한 항(Path·Parent)은 "모름"으로 두고 나머지 항만으로 이 행을 확실히 거부할 수 있으면 참이다.
        // Row의 경로는 보지 않는다. 경로 문자열을 만들기 전에 거르는 데 쓴다(병합 전 변경 항목을 질의마다 훑는 비용).
        bool RejectsWithoutPath(const QString& Name, const SearchRow& Row) const
        {
            if (!valid_) return true;
            if (top_ < 0) return !Matches(Name, Row);
            enum class Truth { No, Yes, Unknown };
            const auto Visit = [&](auto&& Self, int I) -> Truth {
                const auto& N = nodes_[I];
                switch (N.kind_) {
                case Node::And: {
                    const auto Left = Self(Self, N.left_);
                    if (Left == Truth::No) return Truth::No;
                    const auto Right = Self(Self, N.right_);
                    if (Right == Truth::No) return Truth::No;
                    return Left == Truth::Yes && Right == Truth::Yes ? Truth::Yes : Truth::Unknown;
                }
                case Node::Or: {
                    const auto Left = Self(Self, N.left_);
                    if (Left == Truth::Yes) return Truth::Yes;
                    const auto Right = Self(Self, N.right_);
                    if (Right == Truth::Yes) return Truth::Yes;
                    return Left == Truth::No && Right == Truth::No ? Truth::No : Truth::Unknown;
                }
                case Node::Not: {
                    const auto Inner = Self(Self, N.left_);
                    return Inner == Truth::Unknown ? Truth::Unknown : Inner == Truth::Yes ? Truth::No : Truth::Yes;
                }
                default:
                    if (N.term_.field_ == Field::Path || N.term_.field_ == Field::Parent) return Truth::Unknown;
                    return matches(N.term_, Name, Row) != N.term_.negate_ ? Truth::Yes : Truth::No;
                }
            };
            return Visit(Visit, top_) == Truth::No;
        }
    };
}
