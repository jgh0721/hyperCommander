#pragma once

/// 모듈
#include "HyperIndexer/query/searchExpression.hpp"

namespace hc::search
{
    struct Range {
        qsizetype start_ = 0, length_ = 0;
        qsizetype End() const { return start_ + length_; }
        bool operator==(const Range&) const = default;
    };
    enum class Role { Value, Key, Negation, Operator };
    struct Span { Range range_; Role role_; bool error_ = false; };
    struct Diagnostic { Range range_; QString message_, alternative_; };
    struct Token {
        Range range_;
        QString key_, value_;
        bool negative_ = false;
    };

    struct Query {
        QString source_, expression_;
        quint32 options_ = 0;
        bool content_ = false, pending_ = false;
        QList<Token> tokens_;
        QList<Span> spans_;
        Diagnostic error_;
        index::TagExpression tags_;
        bool Valid() const { return error_.message_.isEmpty(); }
        bool Media() const { return !tags_.terms_.isEmpty(); }
        QString Match() const { return content_ ? "content" : Media() ? "props" : "everything"; }
    };

    // 파서와 완성이 같은 UTF-16 좌표를 쓴다. 커서 오른쪽의 다음 조건은 덮어쓰지 않는다.
    Query ParseQuery(const QString& Source, quint32 Options = 0, bool Content = false);
    Range Replacement(const QString& Source, qsizetype Cursor);
    QString FieldId(QStringView Key);
    QString FileName(QStringView Path);

    class QuerySyntax
    {
    public:
        Query Update(const QString& Source, quint32 Options, bool Content, std::optional<Range> Selectable = {});
        const std::optional<Query>& LastGood() const { return lastGood_; }

    private:
        std::optional<Query> lastGood_;
    };
}
