#include "stdafx.h"
#include "querySyntax.hpp"

/// 모듈
#include "searchText.hpp"
#include "HyperIndexer/content/textNormalize.hpp"

namespace hc::search
{
    QString FileName(QStringView Path)
    {
        return Path.sliced(1 + std::max(Path.lastIndexOf('/'), Path.lastIndexOf('\\'))).toString();
    }

    QString FieldId(QStringView Key)
    {
        const auto* Entry = index::FindQueryKey(Key);
        if (!Entry || Entry->key_ != index::QueryKey::Tag) return {};
        const auto Full = Key.contains('.') ? Key.toString() : "tag." + Key.toString();
        for (const auto& Field : tag::Schema) {
            const auto Id = QString::fromLatin1(Field.id_.data(), Field.id_.size());
            if (!Id.compare(Full, Qt::CaseInsensitive)) return Id;
        }
        return tag::ParseRawId(Full) ? Full : QString{};
    }

    namespace
    {
        // EverythingTokens와 같은 따옴표·비교 연산자 경계를 보존하되, 표시에는 따옴표도 남긴다.
        QList<Token> scan(QStringView Input)
        {
            QList<Token> Result;
            qsizetype Start = 0;
            bool Quoted = false;
            const auto Flush = [&](qsizetype End) {
                if (Start == End) return;
                auto Word = Input.sliced(Start, End - Start);
                Token T{{Start, Word.size()}};
                T.negative_ = Word.startsWith('!');
                if (T.negative_) Word = Word.sliced(1);
                const auto Colon = Word.indexOf(':');
                if (Colon > 1 && !Word.first(Colon).contains('"')) {
                    T.key_ = Word.first(Colon).toString().toLower();
                    Word = Word.sliced(Colon + 1);
                }
                T.value_ = Word.toString().remove('"');
                Result.append(std::move(T));
            };
            for (qsizetype I = 0; I < Input.size(); ++I) {
                const auto C = Input[I];
                if (C == '"') Quoted = !Quoted;
                if (Quoted) continue;
                const bool AtWord = I == Start || (I == Start + 1 && Input[Start] == '!');
                if (C.isSpace() || C == '|' || (C == '<' && AtWord)
                    || (C == '>' && (!I || Input[I - 1] != ':'))) {
                    Flush(I);
                    Start = I + 1;
                }
            }
            Flush(Input.size());
            return Result;
        }

        void paint(Query& Q)
        {
            const auto Add = [&](qsizetype At, qsizetype End, Role Kind) {
                if (At == End) return;
                const auto& Error = Q.error_.range_;
                Q.spans_.append({{At, End - At}, Kind, At < Error.End() && End > Error.start_});
            };
            if (Q.content_ || (Q.options_ & index::MatchRegex)) {
                Add(0, Q.source_.size(), Role::Value);
                return;
            }
            qsizetype Pos = 0;
            const auto PaintTo = [&](qsizetype End) {
                auto First = Pos;
                while (Pos < End) {
                    if (QStringView(u"|;,<>").contains(Q.source_[Pos])) {
                        Add(First, Pos, Role::Value);
                        Add(Pos, Pos + 1, Role::Operator);
                        First = Pos + 1;
                    }
                    ++Pos;
                }
                Add(First, End, Role::Value);
            };
            for (const auto& T : Q.tokens_) {
                PaintTo(T.range_.start_);
                if (T.negative_) { Add(Pos, Pos + 1, Role::Negation); ++Pos; }
                if (!T.key_.isEmpty()) {
                    const auto End = Q.source_.indexOf(':', Pos) + 1;
                    Add(Pos, End, Role::Key);
                    Pos = End;
                }
                PaintTo(T.range_.End());
            }
            PaintTo(Q.source_.size());
        }

        Diagnostic explain(const Token& T)
        {
            const auto& K = T.key_;
            const auto& V = T.value_;
            const auto* Key = index::FindQueryKey(K);
            if (K == "content") return {T.range_, text::ContentPosition, "Alt+2"};
            if (!K.isEmpty() && (!Key || (Key->key_ == index::QueryKey::Tag && FieldId(K).isEmpty()))) {
                const bool Date = K == "dc" || K == "da";
                const auto Hint = Date ? text::DateHint : K == "tag" ? text::TagHint : text::KeyHint;
                return {T.range_, text::Unknown.arg(K, Hint), Date ? "dm:" : K == "tag" ? "artist:" : "ext:"};
            }
            if (Key) switch (Key->argument_) {
            case index::QueryArgument::Size: {
                static const QRegularExpression Unit(R"(\d([a-zA-Z]+)$)");
                const auto Suffix = Unit.match(V).captured(1).toLower();
                if (!Suffix.isEmpty() && !QStringList{"b","kb","mb","gb","tb"}.contains(Suffix))
                    return {T.range_, text::SizeUnit.arg(Suffix), "mb"};
                return {T.range_, text::SizeNumber, "size:>10mb"};
            }
            case index::QueryArgument::Date: return {T.range_, text::BadDate.arg(V), "dm:today"};
            case index::QueryArgument::Attributes: return {T.range_, text::BadAttributes, "attrib:h"};
            case index::QueryArgument::Pattern: return {T.range_, text::BadRegex.arg(V)};
            default: break;
            }
            return {T.range_, text::Invalid};
        }

        void parseNames(Query& Q)
        {
            if (Q.options_ & index::MatchRegex) {
                Q.expression_ = Q.source_;
                if (!index::SearchExpression(Q.expression_, true, {}, Q.options_).Valid())
                    Q.error_ = {{0, Q.source_.size()}, text::BadRegex.arg(Q.source_)};
                return;
            }

            Q.tokens_ = scan(Q.source_);
            Q.tags_ = index::TagExpression::Parse(Q.source_);
            Q.expression_ = Q.Media() ? Q.tags_.names_ : Q.source_.trimmed();
            const auto Or = Q.source_.indexOf('|');
            for (const auto& T : Q.tokens_) {
                const auto* Key = index::FindQueryKey(T.key_);
                if (Key && Key->key_ == index::QueryKey::Tag) {
                    const auto Part = index::TagExpression::Parse(Q.source_.mid(T.range_.start_, T.range_.length_));
                    if (Or >= 0) { Q.error_ = {T.range_, text::TagOr}; return; }
                    if (!Part.valid_ || Part.terms_.isEmpty() || FieldId(T.key_).isEmpty()) {
                        Q.error_ = explain(T);
                        return;
                    }
                } else if (!T.key_.isEmpty() && !Key) {
                    // TagExpression은 HC 호환용 짧은 별칭도 받지만 검색창은 공용 표의 별칭만 받는다.
                    Q.error_ = explain(T);
                    return;
                }
            }
            if (Q.tags_.valid_ && index::SearchExpression(Q.expression_, true, {}, Q.options_).Valid()) return;
            for (const auto& T : Q.tokens_) {
                if (!FieldId(T.key_).isEmpty()) continue;
                const auto Part = Q.source_.mid(T.range_.start_, T.range_.length_);
                if (!index::SearchExpression(Part, true, {}, Q.options_).Valid()) {
                    Q.error_ = explain(T);
                    return;
                }
            }
            Q.error_ = {{0, Q.source_.size()}, text::Invalid};
        }

        void parseContent(Query& Q, QString Phrase)
        {
            Q.options_ = 0;
            if (Phrase.startsWith("content:", Qt::CaseInsensitive)) Phrase = Phrase.mid(8).trimmed();
            for (const auto& T : scan(Phrase)) {
                const auto* Key = index::FindQueryKey(T.key_);
                if (Key && Key->key_ == index::QueryKey::Tag) {
                    Q.error_ = {{0, Q.source_.size()}, text::TagContent};
                    return;
                }
            }
            if (Phrase.startsWith('"') && Phrase.endsWith('"') && Phrase.size() >= 2)
                Phrase = Phrase.mid(1, Phrase.size() - 2).trimmed();
            else {
                for (const auto& T : scan(Phrase)) {
                    if (T.key_ == "content" || index::FindQueryKey(T.key_)) {
                        if (T.range_.start_ == 0 && (T.key_ == "startwith" || T.key_ == "endwith")) continue;
                        Q.error_ = {{0, Q.source_.size()}, text::ContentPosition, "Alt+2"};
                        return;
                    }
                }
            }
            Q.expression_ = Phrase;
            if (Phrase.startsWith("startwith:", Qt::CaseInsensitive)) Phrase.remove(0, 10);
            else if (Phrase.startsWith("endwith:", Qt::CaseInsensitive)) Phrase.remove(0, 8);
            Q.pending_ = index::content::NormalizeText(Phrase).size() < 2;
        }
    }

    Range Replacement(const QString& Source, qsizetype Cursor)
    {
        Cursor = std::clamp<qsizetype>(Cursor, 0, Source.size());
        if (Cursor && Cursor < Source.size() && Source[Cursor].isLowSurrogate()) --Cursor;
        for (const auto& T : scan(Source))
            if (T.range_.start_ <= Cursor && Cursor <= T.range_.End()) return T.range_;
        return {Cursor, 0};
    }

    Query ParseQuery(const QString& Source, quint32 Options, bool Content)
    {
        Query Q;
        Q.source_ = Source;
        Q.options_ = Options;
        Q.content_ = Content || Source.trimmed().startsWith("content:", Qt::CaseInsensitive);
        if (Source.size() > 4096 || Source.contains(QChar::Null) || (Options & ~index::QueryOptions))
            Q.error_ = {{0, Source.size()}, text::Invalid};
        else if (Q.content_) parseContent(Q, Source.trimmed());
        else parseNames(Q);
        paint(Q);
        return Q;
    }

    Query QuerySyntax::Update(const QString& Source, quint32 Options, bool Content, std::optional<Range> Selectable)
    {
        auto Q = ParseQuery(Source, Options, Content);
        if (!Q.Valid() && Selectable && !Q.content_ && Source.size() <= 4096
            && *Selectable == Q.error_.range_ && Selectable->End() == Source.size()
            && !Q.tokens_.empty() && Q.tokens_.last().range_ == *Selectable) {
            auto Prefix = ParseQuery(Source.left(Selectable->start_), Options);
            if (Prefix.Valid()) {
                Q.error_ = {};
                Q.tags_ = Prefix.tags_;
                Q.expression_ = Prefix.expression_;
                for (auto& S : Q.spans_) S.error_ = false;
            }
        }
        if (Q.Valid() && !Q.pending_) lastGood_ = Q;
        return Q;
    }
}
