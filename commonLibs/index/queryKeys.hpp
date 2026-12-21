#pragma once

/// 공통 라이브러리
#include "indexProtocol.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QString>
#include <QList>
#include <algorithm>
#include <optional>
#include <utility>

namespace hc::index
{
    enum class QueryKey {
        Case, NoCase, Word, Starts, Ends, Exact, Regex, Literal, Path, Parent, Extension,
        Size, Date, Attributes, File, Folder, Name, Tag
    };
    enum class QueryArgument { None, Word, Pattern, Path, Extension, Size, Date, Attributes, Tag };
    struct QueryKeyInfo {
        QueryKey key_;
        QLatin1StringView name_, alias_;
        QueryArgument argument_;
        QStringView label_;
    };
    // TagExpression이 먼저 분리한다. tag.<id>의 실제 필드와 값 타입은 tag::Schema가 결정한다.
    inline constexpr QueryKeyInfo QueryKeys[] = {
        {QueryKey::Case, "case", {}, QueryArgument::Word, u"대소문자 구분"},
        {QueryKey::NoCase, "nocase", {}, QueryArgument::Word, u"대소문자 무시"},
        {QueryKey::Word, "ww", "wholeword", QueryArgument::Word, u"단어"},
        {QueryKey::Starts, "startwith", "startswith", QueryArgument::Word, u"시작"},
        {QueryKey::Ends, "endwith", "endswith", QueryArgument::Word, u"끝"},
        {QueryKey::Exact, "wfn", "wholefilename", QueryArgument::Word, u"파일 이름 전체"},
        {QueryKey::Regex, "regex", {}, QueryArgument::Pattern, u"정규식"},
        {QueryKey::Literal, "literal", {}, QueryArgument::Word, u"글자 그대로"},
        {QueryKey::Path, "path", {}, QueryArgument::Path, u"경로"},
        {QueryKey::Parent, "parent", "infolder", QueryArgument::Path, u"상위 폴더"},
        {QueryKey::Extension, "ext", {}, QueryArgument::Extension, u"확장자"},
        {QueryKey::Size, "size", {}, QueryArgument::Size, u"크기"},
        {QueryKey::Date, "dm", "datemodified", QueryArgument::Date, u"수정한 날짜"},
        {QueryKey::Attributes, "attrib", "attributes", QueryArgument::Attributes, u"속성"},
        {QueryKey::File, "file", {}, QueryArgument::None, u"파일"},
        {QueryKey::Folder, "folder", {}, QueryArgument::None, u"폴더"},
        {QueryKey::Name, "name", {}, QueryArgument::Word, u"이름"},
        {QueryKey::Tag, "artist", {}, QueryArgument::Tag, u"아티스트"},
        {QueryKey::Tag, "album", {}, QueryArgument::Tag, u"앨범"},
        {QueryKey::Tag, "year", {}, QueryArgument::Tag, u"연도"},
        {QueryKey::Tag, "rating", {}, QueryArgument::Tag, u"평점"},
        {QueryKey::Tag, "title", {}, QueryArgument::Tag, u"제목"},
        {QueryKey::Tag, "tag.", {}, QueryArgument::Tag, u"미디어 태그"}
    };

    inline const QueryKeyInfo* FindQueryKey(QStringView Name)
    {
        if (Name.isEmpty()) return nullptr;
        for (const auto& Entry : QueryKeys) {
            if (Entry.name_.endsWith('.')) {
                if (Name.size() > Entry.name_.size() && Name.startsWith(Entry.name_, Qt::CaseInsensitive)) return &Entry;
            } else if (!Name.compare(Entry.name_, Qt::CaseInsensitive)
                || (!Entry.alias_.isEmpty() && !Name.compare(Entry.alias_, Qt::CaseInsensitive))) return &Entry;
        }
        return nullptr;
    }

    struct QueryToken { QChar kind_; QString word_; };

    inline std::optional<QList<QueryToken>> EverythingTokens(QStringView Text)
    {
        QList<QueryToken> Tokens;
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
        if (Quoted || Tokens.size() > 512) return {};
        return Tokens;
    }

    // 유효한 everything 이름 식 두 개를 옵션 없는 식으로 합친다. 태그는 먼저 분리한다.
    // 표현할 수 없으면 결과 행 필터를 쓴다. 전역 정규식은 SDK와 같이 식 전체가 한 패턴이다.
    inline std::optional<QString> RefineQuery(QStringView Base, quint32 Options, QStringView Step)
    {
        if (Options & ~QueryOptions || Base.size() > 4096 || Step.size() > 4096) return {};
        QString Prefix;
        if (Options & MatchCase) Prefix += "case:";
        if (Options & MatchPath) Prefix += "path:";
        QString Left;
        if (Options & MatchRegex) {
            if (Base.isEmpty() || Base.contains('"')) return {};
            Left = Prefix + "regex:\"" + Base.toString() + '"';
        } else if (!Options) {
            Left = Base.toString();
        } else {
            if (Options & MatchWord) Prefix += "ww:";
            const auto Tokens = EverythingTokens(Base);
            if (!Tokens) return {};
            for (const auto& Token : *Tokens) {
                if (!Token.kind_.isNull()) { Left += Token.kind_; continue; }
                auto Word = QStringView(Token.word_);
                if (Word.startsWith('!')) { Left += '!'; Word = Word.sliced(1); }
                Left += Prefix;
                if ((Options & DisableInitials) && std::any_of(Word.begin(), Word.end(), [](QChar C) { return C >= u'ㄱ' && C <= u'ㅎ'; })
                    && !Word.startsWith(u"literal:", Qt::CaseInsensitive) && !Word.startsWith(u"regex:", Qt::CaseInsensitive)
                    && !Word.contains('*') && !Word.contains('?')) {
                    // literal은 완성형의 NFC/NFD 일치까지 끄므로 자모와 음절이 섞인 경우에는 대신 쓰지 않는다.
                    if (Word.contains(':') || std::any_of(Word.begin(), Word.end(), [](QChar C) { return C >= u'가' && C <= u'힣'; })) return {};
                    Left += "literal:";
                }
                Left += '"' + Word.toString() + '"';
                Left += ' ';
            }
        }
        Left = Left.trimmed();
        const auto Right = Step.trimmed();
        // 공백 AND의 우선순위가 OR보다 낮아 기존 각 식의 결합이 유지된다.
        if (!Left.isEmpty() && !Right.isEmpty()) Left += ' ';
        Left += Right;
        if (Left.size() > 4096) return {};
        const auto Combined = EverythingTokens(Left);
        if (!Combined) return {};
        int Branches = 1;
        for (const auto& Token : *Combined)
            if (Token.kind_ == '|' && ++Branches > 64) return {};
        return Left;
    }
}
