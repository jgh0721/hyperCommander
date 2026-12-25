#include "stdafx.h"
#include "location.hpp"

/// 공통 라이브러리
#include "../wire/protocol.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QRegularExpression>
#include <QStringConverter>
#include <QUuid>

namespace hc::remote
{
    namespace
    {
        QString escape(const QByteArray &B)
        {
            return QString::fromLatin1(B.toPercentEncoding());
        }
        bool component(const QByteArray &B)
        {
            return !B.isEmpty() && B != "." && B != ".." && !B.contains('\0') && !B.contains('/');
        }
        bool validWindows(const QByteArray &B)
        {
            static const QRegularExpression Forbidden(
                R"([<>:"/\\|?*\x00-\x1f]|^(?:con|prn|aux|nul|conin\$|conout\$|com[0-9¹²³]|lpt[0-9¹²³]) *(?:\.|$))",
                QRegularExpression::CaseInsensitiveOption);
            auto S = QString::fromUtf8(B);
            return B.isValidUtf8() && !B.endsWith('.') && !B.endsWith(' ') && S.size() <= 255 &&
                   !Forbidden.match(S).hasMatch();
        }
        std::optional<QByteArray> unescape(QStringView S, const QByteArray &Codec)
        {
            QByteArray B;
            for (qsizetype I = 0; I < S.size();)
            {
                if (S[I] == '%')
                {
                    if (S.size() - I < 3)
                        return {};
                    auto Hex = S.sliced(I + 1, 2).toLatin1();
                    if (QByteArray::fromHex(Hex).toHex() != Hex.toLower())
                        return {};
                    B += QByteArray::fromHex(Hex);
                    I += 3;
                }
                else
                {
                    auto End = S.indexOf('%', I);
                    if (End < 0)
                        End = S.size();
                    // A dot can occur between two escaped bytes in one name.
                    // Reject traversal after decoding the complete component.
                    auto Text = S.sliced(I, End - I);
                    auto Part = Text == u"." || Text == u".." ? std::optional(Text.toLatin1()) : NameBytes(Text, Codec);
                    if (!Part)
                        return {};
                    B += *Part;
                    I = End;
                }
            }
            if (!component(B))
                return {};
            return B;
        }
        QString join(const Location &L)
        {
            auto Result = QString::fromStdString(L.root_);
            for (const auto &H : L.nesting_)
            {
                if (H.provider_ != "wcx" || H.entry_.empty())
                    return {};
                QStringList Names;
                for (auto B : QByteArray::fromStdString(H.entry_).split('/'))
                {
                    if (!component(B))
                        return {};
                    Names << escape(B);
                }
                Result += "!/" + Names.join('/');
            }
            return Result;
        }
    } // namespace
    bool ValidId(QStringView Id)
    {
        auto U = QUuid::fromString(Id);
        return !U.isNull() && Id == U.toString(QUuid::WithoutBraces);
    }
    std::optional<QByteArray> NameBytes(QStringView Input, const QByteArray &Charset)
    {
        if (!Input.isValidUtf16() || Input.isEmpty() || Charset.contains('\0'))
            return {};
        QStringEncoder E(Charset.constData(), QStringConverter::Flag::Stateless);
        QStringDecoder D(Charset.constData(), QStringConverter::Flag::Stateless);
        if (!E.isValid() || !D.isValid())
            return {};
        QByteArray B = E(Input);
        QString RoundTrip = D(B);
        if (E.hasError() || D.hasError() || RoundTrip != Input || !component(B))
            return {};
        return B;
    }
    std::optional<Location> Parse(QStringView Input, QByteArray Charset)
    {
        bool Pc = Input.startsWith(u"hc://");
        if ((!Pc && !Input.startsWith(u"sftp://")) || Input.size() > MaxPath || Input.contains('?') || Input.contains('#') ||
            Input.contains('\\') || Input.contains(QChar::Null))
            return {};
        if (Pc)
            Charset = "UTF-8";
        auto Start = Pc ? 5 : 7;
        auto Slash = Input.indexOf('/', Start);
        if (Slash < 0 || !ValidId(Input.sliced(Start, Slash - Start)))
            return {};
        Location L{storage::LocatorKind::Plugin, Input.first(Slash + 1).toString().toStdString()};
        auto Path = Input.sliced(Slash + 1);
        if (Path.isEmpty())
            return L;
        auto Hops = Path.split(u"!/");
        if (Hops.size() > 9)
            return {};
        for (qsizetype I = 0; I < Hops.size(); ++I)
        {
            if (Hops[I].contains('!'))
                return {};
            QStringList Escaped;
            QByteArrayList Raw;
            for (auto S : Hops[I].split('/'))
            {
                auto B = unescape(S, Charset);
                if (!B)
                    return {};
                if (Pc && !I && Raw.isEmpty())
                {
                    auto Drive = B->toUpper();
                    if (Drive.size() != 2 || Drive[0] < 'A' || Drive[0] > 'Z' || Drive[1] != ':')
                        return {};
                    Escaped << QString::fromLatin1(Drive);
                }
                else
                {
                    if ((Pc && !I && !validWindows(*B)) || (I && (B->contains('\\') || B->contains(':'))))
                        return {};
                    Escaped << escape(*B);
                }
                Raw << *B;
            }
            if (!I)
            {
                if (Pc && Raw.size() == 1 && Hops.size() > 1)
                    return {};
                L.root_ += Escaped.join('/').toStdString();
            }
            else
            {
                L.kind_ = storage::LocatorKind::Archive;
                L.nesting_.push_back({"wcx", Raw.join('/').toStdString()});
            }
        }
        if (join(L).size() > MaxPath)
            return {};
        return L;
    }
    QString Uri(const Location &Value)
    {
        auto S = join(Value);
        if (Parse(S) != Value)
            return {};
        return S;
    }
    std::optional<Location> Parent(const Location &Value)
    {
        auto S = Uri(Value);
        if (S.isEmpty() || S.endsWith('/'))
            return {};
        auto I = S.lastIndexOf('/');
        if (S[I - 1] == '!')
            --I;
        else if (I == S.indexOf('/', S.indexOf("://") + 3))
            ++I;
        return Parse(S.left(I));
    }
    std::optional<Location> Child(const Location &Value, const QByteArray &Raw)
    {
        auto S = Uri(Value);
        if (S.isEmpty() || !component(Raw))
            return {};
        if (!S.endsWith('/'))
            S += '/';
        return Parse(S + escape(Raw));
    }
    DirectoryNames::DirectoryNames(const Location &Parent) : parent_(Parent), uri_(Uri(Parent)) {}
    std::optional<Location> DirectoryNames::Child(const QByteArray &Raw) const
    {
        if (uri_.isEmpty() || !component(Raw)) return {};
        if (parent_.kind_ != storage::LocatorKind::Plugin || (uri_.startsWith("hc:") && uri_.endsWith('/'))
            || Raw.startsWith("\xef\xbb\xbf"))
            return remote::Child(parent_, Raw);
        if (uri_.startsWith("hc:") && !validWindows(Raw)) return {};
        auto Escaped = Raw.toPercentEncoding();
        auto Prefix = !uri_.endsWith('/');
        if (uri_.size() + Prefix + Escaped.size() > MaxPath) return {};
        auto Result = parent_;
        if (Prefix) Result.root_ += '/';
        Result.root_.append(Escaped.constData(), Escaped.size());
        return Result;
    }
    QString Display(const Location &Value, const QString &Name, QByteArray Charset, bool Edit)
    {
        auto S = Uri(Value);
        if (S.isEmpty())
            return {};
        bool Pc = S.startsWith("hc:");
        if (Pc)
            Charset = "UTF-8";
        auto Parts = S.mid(S.indexOf('/', S.indexOf("://") + 3) + 1).split('/');
        QStringList Names;
        for (auto Part : Parts)
        {
            if (Part.isEmpty())
                continue;
            bool Hop = Part.endsWith('!');
            if (Hop)
                Part.chop(1);
            auto B = QByteArray::fromPercentEncoding(Part.toLatin1());
            QStringDecoder D(Charset.constData(), QStringConverter::Flag::Stateless);
            QString Text = D.isValid() ? QString(D(B)) : QString();
            if (NameBytes(Text, Charset) != B || Text.contains('\\') || std::any_of(Text.cbegin(), Text.cend(), [](QChar C) {
                    return C.category() == QChar::Other_Control || C == u'\u061c' || C == u'\u200e' || C == u'\u200f' ||
                           (C >= u'\u202a' && C <= u'\u202e') || (C >= u'\u2066' && C <= u'\u2069');
                }))
                Text = Part;
            Names << (Hop ? Text + "!" : Text);
        }
        if (Edit)
            return Pc ? Name + " " + Names.join('\\') : Name + ":/" + Names.join('/');
        Names.prepend(Name);
        return Names.join(" › ");
    }
} // namespace hc::remote
