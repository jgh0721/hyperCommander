#pragma once
#include "UniqueLibs/koreanSearchPattern.hpp"
#include "UniqueLibs/indexSearchWire.hpp"
#include <QDate>
#include <functional>
#include <vector>
#include <iterator>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtCore/qt_windows.h>

namespace hc::index
{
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
            struct Token { QChar kind_; QString word_; };
            QList<Token> Tokens;
            QString Word;
            bool Quoted = false;
            const auto Flush = [&] { if (!Word.isEmpty()) Tokens.append({{}, std::exchange(Word, {})}); };
            for (const auto C : Text) {
                if (C == '"') { Quoted = !Quoted; continue; }
                if (Quoted) { Word.append(C); continue; }
                if (C.isSpace()) { Flush(); continue; }
                const bool Operator = C == '|' || ((C == '!' || C == '<') && Word.isEmpty())
                    || (C == '>' && !Word.endsWith(':'));
                if (Operator) { Flush(); Tokens.append({C, {}}); }
                else Word.append(C);
            }
            Flush();
            if (Quoted || Tokens.size() > 512) return false;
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
            bool Sensitive = flags_ & 1, Whole = flags_ & 2, Raw = false, Literal = false;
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
                if (Key == "case") Sensitive = true;
                else if (Key == "nocase") Sensitive = false;
                else if (Key == "ww" || Key == "wholeword") Whole = true;
                else if (Key == "startwith" || Key == "startswith") Mode = "starts";
                else if (Key == "endwith" || Key == "endswith") Mode = "ends";
                else if (Key == "wfn" || Key == "wholefilename") Mode = "exact";
                else if (Key == "regex") { Raw = true; break; }
                else if (Key == "literal") { Literal = true; break; }
                else if (Key == "path") { T.field_ = Field::Path; paths_ = true; }
                else if (Key == "parent" || Key == "infolder") { T.field_ = Field::Parent; paths_ = true; break; }
                else if (Key == "ext") { T.field_ = Field::Extension; break; }
                else if (Key == "size") { T.field_ = Field::Size; break; }
                else if (Key == "dm" || Key == "datemodified") { T.field_ = Field::Date; break; }
                else if (Key == "attrib" || Key == "attributes") { T.field_ = Field::Attributes; break; }
                else if (Key == "file" || Key == "folder") { T.field_ = Key == "file" ? Field::File : Field::Folder; break; }
                else if (Key != "name") return false;
            }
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
                if (Word.startsWith(">=")) { T.compare_ = Compare::GreaterEqual; Word.remove(0, 2); }
                else if (Word.startsWith("<=")) { T.compare_ = Compare::LessEqual; Word.remove(0, 2); }
                else if (Word.startsWith('>')) { T.compare_ = Compare::Greater; Word.remove(0, 1); }
                else if (Word.startsWith('<')) { T.compare_ = Compare::Less; Word.remove(0, 1); }
                else if (Word.startsWith('=')) Word.remove(0, 1);
                if (T.field_ == Field::Date) {
                    const auto Day = QDate::fromString(Word, Qt::ISODate);
                    if (!Day.isValid() || Day < QDate(1601, 1, 1)) return false;
                    T.number_ = quint64(QDate(1601, 1, 1).daysTo(Day));
                    return true;
                }
                static const QRegularExpression Units("^([0-9]+(?:[.][0-9]+)?)(b|kb|mb|gb|tb)?$", QRegularExpression::CaseInsensitiveOption);
                const auto M = Units.match(Word);
                if (!M.hasMatch()) return false;
                const auto Unit = M.captured(2).toLower();
                const auto Exponent = QStringList{"kb", "mb", "gb", "tb"}.indexOf(Unit) + 1;
                const auto Number = M.captured(1).toDouble() * double(quint64(1) << (10 * Exponent));
                if (Number >= double(UINT64_MAX)) return false;
                T.number_ = quint64(Number);
                return true;
            }
            if ((flags_ & 4) && T.field_ == Field::Name) { T.field_ = Field::Path; paths_ = true; }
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
            auto Pattern = Raw ? Word : Literal ? QRegularExpression::escape(Word) : quickfind::KoreanSearchPattern(Word, "contains");
            if (!Raw && !Literal && (Word.contains('*') || Word.contains('?')))
                Pattern = QRegularExpression::wildcardToRegularExpression(Word, QRegularExpression::NonPathWildcardConversion);
            if (Whole) Pattern = "(?<![A-Za-z0-9])(?:" + Pattern + ")(?![A-Za-z0-9])";
            if (Mode == "starts" || Mode == "exact") Pattern.prepend('^');
            if (Mode == "ends" || Mode == "exact") Pattern.append('$');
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
            case Field::Size: case Field::Date: {
                const auto Value = T.field_ == Field::Size ? Row.size_ : Row.modified_ / (86400ULL * 10000000ULL);
                switch (T.compare_) {
                case Compare::Equal: return Value == T.number_;
                case Compare::Less: return Value < T.number_;
                case Compare::LessEqual: return Value <= T.number_;
                case Compare::Greater: return Value > T.number_;
                case Compare::GreaterEqual: return Value >= T.number_;
                }
            }
            }
            return false;
        }
    public:
        explicit SearchExpression(const QString& Text, bool Everything = false, QString Root = {}, quint32 Flags = 0) : root_(std::move(Root)), flags_(Flags)
        {
            if (Text.size() > 4096) { valid_ = false; return; }
            if (Everything && (Flags & 8)) {
                Term T;
                paths_ = Flags & 4;
                names_ = !paths_;
                T.field_ = paths_ ? Field::Path : Field::Name;
                T.pattern_ = QRegularExpression(Text, (Flags & 1) ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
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
                case Compare::Equal: return Range{T.number_, T.number_};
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
                if (nodes_[I].kind_ == Node::Leaf && nodes_[I].term_.field_ == Field::Path && nodes_[Other].kind_ == Node::Leaf
                    && nodes_[Other].term_.field_ == Field::Extension) return I;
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
    };
}
