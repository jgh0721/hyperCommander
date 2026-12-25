#pragma once
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include <QObject>

namespace hc::remote::ui
{
    enum class Conflict
    {
        Rename,
        Skip,
        Replace
    };

    // Keep the source fields sparse. Only a new connection receives defaults.
    inline QJsonArray Candidates(const QByteArray &Data, QString Home, QString User)
    {
        auto Source = QJsonDocument::fromJson(Data);
        if (!Source.isObject())
            return profiles::Import(QString::fromUtf8(Data), Home, User, true);
        const auto Config = Source.object();
        return profiles::Export(Config.contains("connections") ? Config["connections"].toObject() : Config)["items"]
            .toArray();
    }

    inline QString PpkNotice()
    {
        return QObject::tr("PuTTY 키(.ppk)는 지원하지 않습니다. PuTTYgen에서 키를 열고 Conversions → Export OpenSSH key로 "
                           "변환한 뒤 OpenSSH 키 파일을 선택하세요.");
    }

    inline bool Merge(QJsonObject &Draft, const QJsonArray &Selected, Conflict Policy, QStringList *Issues = nullptr)
    {
        QMap<QString, QString> Names, Imported;
        QMap<QString, QJsonObject> Pending;
        QSet<QString> Visiting, Failed;
        for (auto V : Draft["items"].toArray())
        {
            auto I = V.toObject();
            if (I["type"] == "sftp")
                Names[I["name"].toString()] = I["id"].toString();
        }
        for (auto V : Selected)
        {
            const auto I = V.toObject();
            Pending.insert(I["id"].toString(), I);
        }
        // Resolve each selected jump before its dependent. A broken row must
        // never discard successful, unrelated imports or drop a required jump.
        auto Apply = [&](auto &&Self, QString Id) -> bool {
            if (Imported.contains(Id))
                return true;
            if (Failed.contains(Id))
                return false;
            auto Row = Pending.value(Id);
            auto Name = Row.value("name").toString();
            auto Reject = [&](QString Reason) {
                if (Issues)
                    Issues->append(QObject::tr("%1 · %2").arg(Name, Reason));
                Failed.insert(Id);
                return false;
            };
            if (Id.isEmpty() || Name.trimmed().isEmpty())
                return Reject(QObject::tr("이름 또는 연결 ID가 없습니다."));
            if (Names.contains(Name) && Policy == Conflict::Skip)
            {
                Imported[Id] = Names[Name];
                return true;
            }
            for (auto A : Row.value("auth").toArray())
                if (A.toObject()["path"].toString().endsWith(".ppk", Qt::CaseInsensitive))
                    return Reject(PpkNotice());
            auto Jump = Row.value("jumpId").toString();
            if (!Jump.isEmpty())
            {
                if (!Pending.contains(Jump))
                    return Reject(QObject::tr("경유 서버도 함께 선택하세요."));
                if (Jump == Id || Visiting.contains(Jump) || Visiting.size() >= 15)
                    return Reject(QObject::tr("경유 서버가 순환하거나 연결 단계가 너무 많습니다."));
                Visiting.insert(Id);
                const bool Ready = Self(Self, Jump);
                Visiting.remove(Id);
                if (!Ready)
                    return Reject(QObject::tr("경유 서버를 가져오지 못했습니다."));
                Row["jumpId"] = Imported[Jump];
            }
            if (Policy == Conflict::Rename)
            {
                const auto Base = Name;
                for (int N = 2; Names.contains(Name); ++N)
                    Name = Base + " (" + QString::number(N) + ")";
            }
            auto Items = Draft["items"].toArray();
            int Index = 0;
            while (Index < Items.size() && Items.at(Index).toObject()["id"] != Names.value(Name))
                ++Index;
            auto I = Index == Items.size()
                         ? profiles::NewItem(Name, Row.value("name").toString(), qEnvironmentVariable("USERNAME"))
                         : Items.at(Index).toObject();
            if (Index == Items.size())
                I["order"] = Index;
            for (QString Key : {"host", "port", "user", "start", "jumpId", "auth"})
                if (Row.contains(Key))
                    I[Key] = Row[Key];
            auto Terminal = I["terminal"].toObject();
            const auto Fields = Row.value("terminal").toObject();
            for (auto Key : Fields.keys())
                Terminal[Key] = Fields[Key];
            I["terminal"] = Terminal;
            if (Index == Items.size())
                Items.append(I);
            else
                Items.replace(Index, I);
            auto Next = Draft;
            Next["items"] = Items;
            if (!profiles::Valid(Next))
                return Reject(QObject::tr("주소, 포트 또는 연결 설정이 올바르지 않습니다."));
            Draft = Next;
            Imported[Id] = Names[Name] = I["id"].toString();
            return true;
        };
        for (auto V : Selected)
            Apply(Apply, V.toObject()["id"].toString());
        return Failed.isEmpty() || !Imported.isEmpty();
    }
} // namespace hc::remote::ui
