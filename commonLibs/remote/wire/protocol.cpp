#include "stdafx.h"
#include "protocol.hpp"
#include "../interaction/answer.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCborStreamReader>
#include <QCborStreamWriter>
#include <QtEndian>

namespace hc::remote
{
    namespace
    {
        bool scan(QCborStreamReader &R, int Depth, int &Budget)
        {
            if (--Budget < 0 || !R.isValid())
                return false;
            if (R.isContainer())
            {
                if (Depth >= 8 || !R.isLengthKnown())
                    return false;
                bool Map = R.isMap();
                auto Count = R.length();
                if (Count > (Map ? 64 : 1024) || !R.enterContainer())
                    return false;
                qint64 Last = -1;
                for (quint64 I = 0; I < Count; ++I)
                {
                    if (Map)
                    {
                        if (!R.isUnsignedInteger() || R.toInteger() <= Last)
                            return false;
                        Last = R.toInteger();
                        if (!R.next())
                            return false;
                    }
                    if (!scan(R, Depth + 1, Budget))
                        return false;
                }
                return R.leaveContainer();
            }
            if (R.isString() || R.isByteArray())
            {
                if (!R.isLengthKnown() || R.length() > MaxBody)
                    return false;
                if (R.isString())
                {
                    QByteArray Text;
                    return R.length() <= MaxPath && R.readAndAppendToUtf8String(Text) && Text.isValidUtf8();
                }
                return R.next();
            }
            if (R.isInteger() && (R.isUnsignedInteger() ? R.toInteger() < 0 : R.toInteger() >= 0))
                return false;
            return (R.isInteger() || R.isBool() || R.isNull()) && R.next();
        }
        bool header(const char *P, Frame &F, quint32 &Length)
        {
            if (memcmp(P, "HCR1", 4) || qFromBigEndian<quint16>(P + 4) != 1 || qFromBigEndian<quint16>(P + 6) != 0)
                return false;
            F.kind_ = Kind(qFromBigEndian<quint16>(P + 8));
            if (F.kind_ < Kind::Hello || F.kind_ > Kind::Draining || qFromBigEndian<quint16>(P + 10) != quint16(F.Final()))
                return false;
            Length = qFromBigEndian<quint32>(P + 12);
            F.request_ = qFromBigEndian<quint64>(P + 16);
            F.stream_ = qFromBigEndian<quint64>(P + 24);
            F.seq_ = qFromBigEndian<quint64>(P + 32);
            if (!Length || Length > MaxBody || (F.kind_ == Kind::Data && Length > MaxData))
                return false;
            if (F.kind_ <= Kind::Welcome || F.kind_ >= Kind::Ping)
                return !F.request_ && !F.stream_ && !F.seq_;
            if (F.kind_ >= Kind::Open && F.kind_ <= Kind::End)
                return F.request_ && F.stream_ && (F.kind_ != Kind::Data || F.seq_ <= UINT64_MAX - Length);
            return !F.stream_ && (F.kind_ == Kind::Event ? F.seq_ != 0 : !F.seq_) && (F.request_ || F.kind_ == Kind::Error);
        }
        bool token(QStringView S)
        {
            if (S.isEmpty() || S.size() > 96)
                return false;
            for (auto C : S)
                if (!C.isLetterOrNumber() && !QStringView(u".-_").contains(C))
                    return false;
            return true;
        }
    } // namespace
    QByteArray Encode(const QCborMap &Fields)
    {
        QByteArray Result;
        QCborStreamWriter Writer(&Result);
        // The Qt kit leaves QCborMap in insertion order even with SortKeysInMaps.
        // V1 only has non-negative integer keys so numeric order is bytewise order.
        auto Write = [&](auto&& Self, const QCborValue& V, int Depth) -> bool {
            if (V.isMap()) {
                auto M = V.toMap();
                if (Depth >= 8 || M.size() > 64) return false;
                auto Keys = M.keys();
                for (auto K : Keys) if (K.toInteger(-1) < 0) return false;
                std::sort(Keys.begin(), Keys.end(), [](const auto& A,const auto& B){return A.toInteger()<B.toInteger();});
                Writer.startMap(M.size());
                for (const auto& K : Keys) {
                    Writer.append(K.toInteger());
                    if (!Self(Self,M.value(K),Depth+1)) return false;
                }
                return Writer.endMap();
            }
            if (V.isArray()) {
                auto A=V.toArray();
                if (Depth >= 8 || A.size() > 1024) return false;
                Writer.startArray(A.size());
                for (auto Item : A) if (!Self(Self,Item,Depth+1)) return false;
                return Writer.endArray();
            }
            if (!V.isString() && !V.isByteArray() && !V.isInteger() && !V.isBool() && !V.isNull()) return false;
            V.toCbor(Writer);
            return true;
        };
        if (!Write(Write,Fields,0)) return {};
        return Result;
    }
    std::optional<QCborMap> Decode(const QByteArray &Body)
    {
        if (Body.isEmpty() || Body.size() > MaxBody)
            return {};
        QCborStreamReader R(Body);
        int Budget = 65536;
        if (!R.isMap() || !scan(R, 0, Budget) || R.lastError() != QCborError::NoError || R.currentOffset() != Body.size())
            return {};
        auto Map = QCborValue::fromCbor(Body).toMap();
        if (Encode(Map) != Body)
            return {};
        return Map;
    }
    QCborMap Frame::Fields() const
    {
        return QCborValue::fromCbor(body_).toMap();
    }
    QByteArray Pack(const Frame &Value)
    {
        if (Value.body_.size() > MaxBody)
            return {};
        QByteArray B(HeaderSize, 0);
        memcpy(B.data(), "HCR1", 4);
        qToBigEndian<quint16>(1, B.data() + 4);
        qToBigEndian<quint16>(quint16(Value.kind_), B.data() + 8);
        qToBigEndian<quint16>(Value.Final(), B.data() + 10);
        qToBigEndian<quint32>(quint32(Value.body_.size()), B.data() + 12);
        qToBigEndian(Value.request_, B.data() + 16);
        qToBigEndian(Value.stream_, B.data() + 24);
        qToBigEndian(Value.seq_, B.data() + 32);
        Frame F{};
        quint32 N;
        if (!header(B.data(), F, N))
            return {};
        return B.append(Value.body_);
    }
    bool Decoder::Feed(QByteArrayView Bytes, QList<Frame> &Output)
    {
        if (failed_)
            return false;
        while (!Bytes.isEmpty())
        {
            auto Take = [&](qsizetype Target) {
                auto N = std::min(Target - buffer_.size(), Bytes.size());
                if (Target > buffer_.capacity())
                    buffer_.reserve(Target);
                buffer_.append(Bytes.first(N));
                Bytes = Bytes.sliced(N);
                return buffer_.size() == Target;
            };
            if (buffer_.size() < HeaderSize && !Take(HeaderSize))
                break;
            Frame F{};
            quint32 N;
            if (!header(buffer_.constData(), F, N))
            {
                failed_ = true;
                return false;
            }
            if (!Take(HeaderSize + N))
                break;
            // Transfer ownership of large data frames. Answer buffers still
            // follow the separate wipe path below.
            if (F.kind_ == Kind::Data)
                F.body_ = std::move(buffer_).sliced(HeaderSize, N);
            else
                F.body_ = QByteArray(buffer_.constData() + HeaderSize, N);
            if (F.kind_ == Kind::Answer)
                Frame::Wipe(buffer_);
            else
                buffer_.clear();
            if (F.kind_ == Kind::Answer
                    ? !ReadAnswer(F.body_)
                    : F.kind_ != Kind::Data && (!Decode(F.body_) || (F.kind_ == Kind::Prompt && N > MaxText + 1024)))
            {
                failed_ = true;
                return false;
            }
            Output.append(std::move(F));
        }
        return true;
    }
    QStringList Features()
    {
        return QStringLiteral("session exec fs.list fs.stat fs.read fs.unlock fs.write fs.rename fs.attrs fs.watch fs.hash fs.copy fs.find "
                              "job.submit job.follow job.stage view.lines view.tile view.pdf edit.patch compare index.query "
                              "index.snippet index.tags shell shell.resume shell.build admin.approve update.notice")
            .split(' ');
    }
    QCborMap Offer::Fields() const
    {
        return {{1, product_},
                {2, role_},
                {3, instance_},
                {4, QCborArray::fromStringList(features_)},
                {5, QCborArray::fromStringList(required_)},
                {6, qint64(frame_)},
                {7, qint64(window_)},
                {8, major_},
                {9, minMinor_},
                {10, maxMinor_}};
    }
    std::optional<Offer> Offer::Parse(const QCborMap &M)
    {
        Offer O{M.value(1).toString(), M.value(2).toString(), M.value(3).toString()};
        if (M.size() != 10 || !token(O.product_) || !token(O.role_) || !token(O.instance_))
            return {};
        for (int K : {4, 5})
        {
            if (!M.value(K).isArray())
                return {};
            auto &L = K == 4 ? O.features_ : O.required_;
            for (auto V : M.value(K).toArray())
            {
                auto S = V.toString();
                if (!token(S) || L.contains(S))
                    return {};
                L << S;
            }
        }
        for (int K = 6; K <= 10; ++K)
            if (M.value(K).toInteger(-1) < 0 || M.value(K).toInteger() > (K < 8 ? INT_MAX : 65535))
                return {};
        O.frame_ = M.value(6).toInteger();
        O.window_ = M.value(7).toInteger();
        O.major_ = M.value(8).toInteger();
        O.minMinor_ = M.value(9).toInteger();
        O.maxMinor_ = M.value(10).toInteger();
        if (!O.frame_ || !O.window_ || !O.major_ || O.minMinor_ > O.maxMinor_)
            return {};
        return O;
    }
    std::optional<Offer> Negotiate(const Offer &Local, const Offer &Peer)
    {
        Offer R = Local;
        if (Local.major_ != Peer.major_)
            return {};
        R.maxMinor_ = std::min(Local.maxMinor_, Peer.maxMinor_);
        if (R.maxMinor_ < std::max(Local.minMinor_, Peer.minMinor_))
            return {};
        R.minMinor_ = R.maxMinor_;
        R.features_.removeIf([&](const auto &F) { return !Peer.features_.contains(F); });
        for (const auto &F : Local.required_ + Peer.required_)
            if (!R.features_.contains(F))
                return {};
        R.frame_ = std::min(Local.frame_, Peer.frame_);
        R.window_ = std::min(Local.window_, Peer.window_);
        return R;
    }
    QCborMap Error::Fields() const
    {
        return {{1, int(category_)}, {2, code_}, {3, retryable_}, {4, action_}, {5, native_}};
    }
    std::optional<Error> Error::Parse(const QCborMap &M)
    {
        auto C = M.value(1).toInteger(-1);
        if (M.size() != 5 || C < 0 || C > int(storage::ErrorCategory::Internal) || !token(M.value(2).toString()) ||
            !M.value(3).isBool() || !M.value(4).isString() ||
            (!M.value(4).toString().isEmpty() && !token(M.value(4).toString())) || !M.value(5).isInteger())
            return {};
        return Error{storage::ErrorCategory(C), M.value(2).toString(), M.value(3).toBool(), M.value(4).toString(),
                     M.value(5).toInteger()};
    }
} // namespace hc::remote
