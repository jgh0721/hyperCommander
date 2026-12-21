#include "stdafx.h"
#include "searchHistory.hpp"

/// 모듈
#include "searchText.hpp"

/// 공통 라이브러리
#include "commonLibs/index/indexProtocol.hpp"

namespace hc::search
{
    void SearchHistory::SetLimit(int Limit)
    {
        limit_ = std::max(0, Limit);
        if (recent_.size() > limit_) recent_.resize(limit_);
    }

    void SearchHistory::Record(const QString& Query, Event Reason)
    {
        const auto Value = Query.trimmed();
        if (!limit_ || Reason == Event::Typed || Value.isEmpty()) return;
        recent_.removeAll(Value);
        recent_.prepend(Value);
        if (recent_.size() > limit_) recent_.removeLast();
    }

    QString SearchHistory::Save(SavedSearch Item, qsizetype Replace)
    {
        if (Replace < -1 || Replace >= saved_.size() || Item.name_.contains('\n') || Item.name_.contains('\r')
            || Item.name_.contains(QChar::LineSeparator) || Item.name_.contains(QChar::ParagraphSeparator))
            return text::BadName;
        Item.name_ = Item.name_.trimmed();
        if (Item.name_.isEmpty()) return text::BadName;
        for (qsizetype I = 0; I < saved_.size(); ++I)
            if (I != Replace && !Item.name_.compare(saved_[I].name_, Qt::CaseInsensitive)) return text::BadName;
        if (Item.options_ & ~index::QueryOptions) return text::Invalid;
        if (Replace < 0) saved_.append(std::move(Item));
        else saved_[Replace] = std::move(Item);
        return {};
    }

    bool SearchHistory::Move(qsizetype From, qsizetype To)
    {
        if (From < 0 || To < 0 || From >= saved_.size() || To >= saved_.size()) return false;
        saved_.move(From, To);
        return true;
    }

    bool SearchHistory::Remove(qsizetype Index)
    {
        if (Index < 0 || Index >= saved_.size()) return false;
        saved_.removeAt(Index);
        return true;
    }

    QJsonObject SearchHistory::ToJson() const
    {
        QJsonArray Saved;
        for (const auto& S : saved_)
            Saved.append(QJsonObject{{"name", S.name_}, {"query", S.query_}, {"scope", S.scope_},
                {"options", int(S.options_)}, {"content", S.content_}});
        return {{"recent", QJsonArray::fromStringList(recent_)}, {"saved", Saved}};
    }

    bool SearchHistory::Load(const QJsonObject& Object)
    {
        if (!Object["recent"].isArray() || !Object["saved"].isArray()) return false;
        SearchHistory Next(limit_);
        for (const auto& Value : Object["recent"].toArray()) {
            if (!Value.isString()) return false;
            if (Next.recent_.size() < limit_) Next.recent_.append(Value.toString());
        }
        Next.recent_.removeDuplicates();
        for (const auto& Value : Object["saved"].toArray()) {
            const auto S = Value.toObject();
            const auto Flags = S["options"].toInt(-1);
            if (!S["name"].isString() || !S["query"].isString() || !S["scope"].isString() || Flags < 0
                || !S["content"].isBool() || !Next.Save({S["name"].toString(), S["query"].toString(),
                    S["scope"].toString(), quint32(Flags), S["content"].toBool()}).isEmpty()) return false;
        }
        *this = std::move(Next);
        return true;
    }
}
