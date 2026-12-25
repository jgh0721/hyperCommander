#pragma once
#include "defaults.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUuid>
#include <QStringConverter>
#include <QRegularExpression>
#include <QDir>
#include <QMap>
#include <QJsonDocument>
#include "commonLibs/Qt/sha256.hpp"

namespace hc::remote::profiles
{
    inline QString NewId()
    {
        return QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    inline QJsonObject NewItem(QString Name, QString Host, QString User)
    {
        return {{"id", NewId()},
                {"type", "sftp"},
                {"name", Name},
                {"folder", QJsonValue::Null},
                {"order", 0},
                {"host", Host},
                {"port", 22},
                {"user", User},
                {"start", "/"},
                {"jumpId", QJsonValue::Null},
                {"auth", QJsonArray{QJsonObject{{"kind", "agent"}}, QJsonObject{{"kind", "password"}},
                                    QJsonObject{{"kind", "keyboardInteractive"}}}},
                {"remember", QJsonObject{{"password", "session"}, {"passphrase", "session"}}},
                {"agentForward", false},
                {"terminal", QJsonObject{{"font", "panel"},
                                         {"colors", "theme"},
                                         {"term", "xterm-256color"},
                                         {"scrollback", 10000},
                                         {"startCommand", ""},
                                         {"panelCwd", true},
                                         {"confirmMultiline", true},
                                         {"closeOnExit", false},
                                         {"clipboardWrite", "ask"}}},
                {"advanced", QJsonObject{{"charset", "UTF-8"},
                                         {"parallel", 4},
                                         {"keepAliveSec", 30},
                                         {"idleMin", 10},
                                         {"preserveMtime", true},
                                         {"compress", false},
                                         {"allowExec", true},
                                         {"serverHash", true},
                                         {"legacySignatures", false}}}};
    }
    inline QJsonObject Clone(QJsonObject Item)
    {
        Item["id"] = NewId();
        return Item;
    }
    namespace detail
    {
        inline bool text(const QJsonValue &V, int Max = 255)
        {
            auto S = V.toString();
            return !S.trimmed().isEmpty() && S.size() <= Max && !S.contains(QChar::Null) && !S.contains('\n') &&
                   !S.contains('\r');
        }
        inline bool range(const QJsonValue &V, int Min, int Max)
        {
            auto N = V.toInteger(-1);
            return N >= Min && N <= Max;
        }
        inline bool shape(const QJsonObject &Object, const QJsonObject &Model)
        {
            for (auto I = Object.begin(); I != Object.end(); ++I)
            {
                auto V = Model.value(I.key());
                if (V.isUndefined())
                    return false;
                if (V.isNull())
                {
                    if (!I->isNull() && !text(*I))
                        return false;
                    continue;
                }
                if (V.type() != I->type())
                    return false;
                if (V.isObject() && !shape(I->toObject(), V.toObject()))
                    return false;
                if (V.isString() && (I->toString().contains(QChar::Null) || I->toString().size() > 32768))
                    return false;
            }
            return true;
        }
        inline bool host(const QJsonValue &V)
        {
            static const QRegularExpression Pattern(R"(^[a-zA-Z0-9_\p{L}][a-zA-Z0-9._:\p{L}-]*$|^::[a-fA-F0-9:]+$)");
            return text(V) && Pattern.match(V.toString()).hasMatch();
        }
        inline bool item(const QJsonObject &I)
        {
            static const auto Model = NewItem("", "", "");
            if (!shape(I, Model) || !host(I["host"]) || !range(I["port"], 1, 65535) || !text(I["user"]) ||
                !I["start"].toString().startsWith('/'))
                return false;
            auto Auth = I["auth"].toArray();
            if (Auth.isEmpty() || Auth.size() > 16)
                return false;
            for (auto Value : Auth)
            {
                auto A = Value.toObject();
                auto K = A["kind"].toString();
                if (K == "key")
                {
                    if (A.size() != 2 || !text(A["path"], 32768) || !QDir::isAbsolutePath(A["path"].toString()))
                        return false;
                }
                else if (A.size() != 1 || (K != "agent" && K != "password" && K != "keyboardInteractive"))
                    return false;
            }
            auto Remember = I["remember"].toObject();
            for (auto Key : {"password", "passphrase"})
                if (!QStringList{"ask", "session", "windows"}.contains(Remember[Key].toString()))
                    return false;
            auto T = I["terminal"].toObject();
            auto A = I["advanced"].toObject();
            auto Codec = A["charset"].toString().toLatin1();
            return text(T["term"]) && range(T["scrollback"], 0, 1000000) &&
                   QStringList{"ask", "allow", "deny"}.contains(T["clipboardWrite"].toString()) &&
                   range(A["parallel"], 1, 16) && range(A["keepAliveSec"], 1, 3600) && range(A["idleMin"], 1, 1440) &&
                   !Codec.isEmpty() && QStringEncoder(Codec.constData()).isValid() &&
                   !Codec.toUpper().startsWith("UTF-16") && !Codec.toUpper().startsWith("UTF-32");
        }
        inline bool acyclic(const QMap<QString, QString> &Edges)
        {
            QSet<QString> Done;
            for (auto I = Edges.begin(); I != Edges.end(); ++I)
            {
                QSet<QString> Seen;
                for (auto Id = I.key(); !Id.isEmpty() && !Done.contains(Id); Id = Edges.value(Id))
                {
                    if (!Edges.contains(Id) || Seen.contains(Id))
                        return false;
                    Seen.insert(Id);
                }
                Done.unite(Seen);
            }
            return true;
        }
    } // namespace detail
    inline bool Valid(const QJsonObject &Section)
    {
        using namespace detail;
        if (Section["version"].toInt() != 1 || !shape(Section, Defaults()))
            return false;
        QMap<QString, QString> Parents, Jumps;
        QSet<QString> Ids;
        for (QString Group : {"folders", "items", "peers"})
        {
            if (!Section[Group].isArray())
                return false;
            for (auto V : Section[Group].toArray())
            {
                auto I = V.toObject();
                auto Id = I["id"].toString();
                if (QUuid(Id).isNull() || QUuid(Id).toString(QUuid::WithoutBraces) != Id || Ids.contains(Id) ||
                    !text(I["name"]) || !range(I["order"], 0, INT_MAX))
                    return false;
                Ids.insert(Id);
                if (Group == "folders")
                {
                    if (!I["parent"].isNull() && !text(I["parent"]))
                        return false;
                    Parents.insert(Id, I["parent"].toString());
                    continue;
                }
                if (!I["folder"].isNull() && !Parents.contains(I["folder"].toString()))
                    return false;
                if (Group == "peers")
                {
                    if (I["type"] != "hc" || !host(I["address"]) || !range(I["port"], 1, 65535))
                        return false;
                    continue;
                }
                if (!text(I["type"]))
                    return false;
                if (I["type"] != "sftp")
                    continue;
                if (!item(I) || (!I["jumpId"].isNull() && !text(I["jumpId"])))
                    return false;
                Jumps.insert(Id, I["jumpId"].toString());
            }
        }
        auto A = Section["accept"].toObject();
        return range(A["port"], 1, 65535) && range(A["externalPort"], 1, 65535) && acyclic(Parents) && acyclic(Jumps);
    }
    inline QList<QJsonObject> Sorted(const QJsonArray &Items)
    {
        QList<QJsonObject> Out;
        for (auto V : Items)
            Out << V.toObject();
        std::sort(Out.begin(), Out.end(), [](const auto &A, const auto &B) {
            auto Key = [](const QJsonObject &O) {
                return std::tuple{O[O.contains("parent") ? "parent" : "folder"].toString(), O["order"].toInt(),
                                  O["id"].toString()};
            };
            return Key(A) < Key(B);
        });
        return Out;
    }
    inline QList<QJsonObject> Chain(const QJsonObject &Section, QString Id)
    {
        if (!Valid(Section))
            return {};
        QMap<QString, QJsonObject> ById;
        for (auto V : Section["items"].toArray())
            if (V.toObject()["type"] == "sftp")
                ById.insert(V.toObject()["id"].toString(), V.toObject());
        QList<QJsonObject> Out;
        while (!Id.isEmpty())
        {
            if (!ById.contains(Id) || Out.size() >= 16)
                return {};
            auto Item = ById.value(Id);
            Out.prepend(Item);
            Id = Item["jumpId"].toString();
        }
        return Out;
    }
    inline qint64 Generation(const QList<QJsonObject> &Chain)
    {
        QJsonArray A;
        for (auto I : Chain)
            A.append(I);
        return crypto::Sha256::Hash(QJsonDocument(A).toJson(QJsonDocument::Compact))
            .toHex()
            .left(15)
            .toLongLong(nullptr, 16);
    }
    inline QJsonObject Export(const QJsonObject &Section)
    {
        auto Pick = [](const QJsonObject &V, QStringList Keys) {
            QJsonObject Out;
            for (auto K : Keys)
                if (V.contains(K) && !V[K].isObject() && !V[K].isArray())
                    Out[K] = V[K];
            return Out;
        };
        QJsonArray Folders, Items;
        if (Section["version"] != 1)
            return {};
        for (auto V : Section["folders"].toArray())
            Folders.append(Pick(V.toObject(), {"id", "parent", "name", "order"}));
        for (auto V : Section["items"].toArray())
        {
            auto I = V.toObject();
            if (I["type"] != "sftp")
                continue;
            auto Out = Pick(I, {"id", "type", "name", "folder", "order", "host", "port", "user", "start", "jumpId"});
            Out["terminal"] = Pick(I["terminal"].toObject(),
                                   {"font", "colors", "term", "scrollback", "panelCwd", "confirmMultiline", "closeOnExit"});
            Items.append(Out);
        }
        return {{"version", 1}, {"folders", Folders}, {"items", Items}};
    }
    // No file traversal, command expansion or access to the user's SSH directory.
    inline QJsonArray Import(QStringView Config, const QString &Home, const QString &User, bool FieldsOnly = false)
    {
        QList<QJsonObject> Items;
        QMap<QString, QString> Aliases, Jumps;
        QList<int> Active;
        static const QRegularExpression Line(R"(^\s*(\w+)(?:\s*=\s*|\s+)(.*?)\s*$)");
        for (auto Raw : Config.split('\n'))
        {
            auto S = Raw.toString().section('#', 0, 0).trimmed();
            auto M = Line.match(S);
            if (!M.hasMatch())
                continue;
            auto Key = M.captured(1).toLower(), Value = M.captured(2);
            if (Key == "match" || Key == "host")
            {
                Active.clear();
                if (Key == "match")
                    continue;
                for (auto Alias : Value.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts))
                {
                    if (!detail::host(Alias) || Aliases.contains(Alias))
                        continue;
                    auto I = NewItem(Alias, Alias, User);
                    if (FieldsOnly)
                        I = QJsonObject{{"id", I.value("id")}, {"name", Alias}, {"type", "sftp"}};
                    else
                        I["order"] = Items.size();
                    Aliases.insert(Alias, I["id"].toString());
                    Active << Items.size();
                    Items << I;
                }
                continue;
            }
            if (Value.size() > 1 && Value.startsWith('"') && Value.endsWith('"'))
                Value = Value.mid(1, Value.size() - 2);
            for (auto Index : Active)
            {
                auto &I = Items[Index];
                if (Key == "hostname" && detail::host(Value))
                    I["host"] = Value;
                if (Key == "user" && detail::text(Value))
                    I["user"] = Value;
                if (Key == "port")
                    I["port"] = Value.toInt();
                if (Key == "proxyjump")
                    Jumps.insert(I["id"].toString(), Value);
                if (Key == "identityfile")
                {
                    if (Value.startsWith("~/"))
                        Value = QDir(Home).filePath(Value.mid(2));
                    if (!QDir::isAbsolutePath(Value) || Value.contains('%') || Value.contains('$'))
                        continue;
                    auto Auth = I.value("auth").toArray();
                    if (Auth.isEmpty())
                        Auth = NewItem({}, {}, {})["auth"].toArray();
                    Auth.insert(Auth.size() - 2, QJsonObject{{"kind", "key"}, {"path", Value}});
                    I["auth"] = Auth;
                }
            }
        }
        QJsonArray Result;
        for (auto I : Items)
        {
            auto Jump = Jumps.value(I["id"].toString());
            if (Aliases.contains(Jump))
                I["jumpId"] = Aliases[Jump];
            else if (FieldsOnly && !Jump.isEmpty())
                I["jumpId"] = Jump;
            Result.append(I);
        }
        return Result;
    }
} // namespace hc::remote::profiles
