#pragma once
#include "../wire/protocol.hpp"
#include <QCborStreamWriter>
#include <QCborStreamReader>

namespace hc::remote
{
    enum class Choice
    {
        Reject,
        Once,
        Save
    };
    enum class Remember
    {
        Ask,
        Session,
        Windows
    };
    // Answers use a fixed map (id, choice, retention, opaque bytes). Avoid
    // QCborValue for secret material. The secret is borrowed until the frame dies.
    struct Answer
    {
        qint64 id_ = 0;
        Choice choice_ = Choice::Reject;
        Remember remember_ = Remember::Ask;
        QByteArrayView secret_;
    };
    inline Frame Respond(quint64 Request, Answer A)
    {
        Frame F{Kind::Answer, Request};
        if (A.id_ <= 0 || A.secret_.size() > MaxSecret || A.secret_.contains('\0'))
            return F;
        F.body_.reserve(MaxSecret + 64);
        QCborStreamWriter W(&F.body_);
        W.startMap(4);
        W.append(1);
        W.append(A.id_);
        W.append(2);
        W.append(int(A.choice_));
        W.append(3);
        W.append(int(A.remember_));
        W.append(4);
        W.appendByteString(A.secret_.data(), A.secret_.size());
        W.endMap();
        return F;
    }
    inline std::optional<Answer> ReadAnswer(const QByteArray &Body)
    {
        if (Body.isEmpty() || Body.size() > MaxSecret + 64)
            return {};
        QCborStreamReader R(Body);
        if (!R.isMap() || !R.isLengthKnown() || R.length() != 4 || !R.enterContainer())
            return {};
        qint64 Values[3]{};
        for (int I = 1; I <= 4; ++I)
        {
            if (!R.isUnsignedInteger() || R.toInteger() != I || !R.next())
                return {};
            if (I == 4)
                break;
            if (!R.isUnsignedInteger() || R.toInteger() < 0)
                return {};
            Values[I - 1] = R.toInteger();
            if (!R.next())
                return {};
        }
        if (!R.isByteArray() || !R.isLengthKnown() || R.length() > MaxSecret || R.length() > quint64(Body.size()) ||
            Values[1] > 2 || Values[2] > 2)
            return {};
        Answer A{Values[0], Choice(Values[1]), Remember(Values[2]), QByteArrayView(Body).last(qsizetype(R.length()))};
        if (!R.next() || !R.leaveContainer() || R.currentOffset() != Body.size() || Respond(1, A).body_ != Body)
            return {};
        return A;
    }
} // namespace hc::remote
