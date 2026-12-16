#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "indexProtocol.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include <QDir>

namespace hc::index::propsWire
{
    // The envelope remains v1. These bits apply to one connection, independently of HCXW.
    enum Feature { Query = 1, Page = 2, Subscribe = 4, Search = 8 };
    inline constexpr int Version = 1, Features = Query | Page | Subscribe | Search;
    inline const QByteArray Rescan = R"({"rescan":true})";

    inline QByteArray Json(const QJsonObject& Object) { return QJsonDocument(Object).toJson(QJsonDocument::Compact); }
    inline constexpr int MaxChanges = 128;
    inline QByteArray Notification(const QString& Scope, const QJsonArray& Paths, const QJsonArray& Keys)
    {
        if (Paths.isEmpty() || Paths.size() > MaxChanges || (!Keys.isEmpty() && Keys.size() != Paths.size())) return Rescan;
        QJsonObject Event{{"scope", Scope}, {"rescan", false}, {"paths", Paths}};
        if (!Keys.empty()) Event["files"] = Keys;
        const auto Body = Json(Event);
        return Body.size() > MaxPayload ? Rescan : Body;
    }

    inline QByteArray Hello(int Bits = Features)
    {
        return Json({{"version", int(ProtocolVersion)}, {"propsVersion", Version}, {"features", Bits}});
    }

    inline int Negotiated(const QJsonObject& Peer)
    {
        const auto Bits = Peer["features"].toInt();
        return Peer["version"].toInt() == ProtocolVersion && Peer["propsVersion"].toInt() == Version
            && Bits > 0 ? Bits & Features : 0;
    }

    inline bool LocalPath(const QString& Path)
    {
        return Path.size() >= 3 && Path.size() <= 32767 && Path[0].toUpper() >= 'A' && Path[0].toUpper() <= 'Z'
            && Path.mid(1, 2) == ":/" && !Path.contains(QChar::Null) && !Path.contains('\\')
            && Path.lastIndexOf(':') == 1 && QDir::cleanPath(Path) == Path
            && !Path.contains("/../") && !Path.endsWith("/..") && !Path.endsWith("/.");
    }

    struct Batch {
        QList<meta::FileKey> files_; // Path alone, or path bound to a volume + file ID. Never accept a bare ID as authority.
        QStringList fields_;
    };

    inline QByteArray Encode(const Batch& Request)
    {
        QJsonArray Files;
        for (const auto& File : Request.files_) {
            QJsonObject Item{{"path", File.path_}};
            if (!File.fileId_.isEmpty()) {
                Item["id"] = QString::fromLatin1(File.fileId_.toHex());
                Item["serial"] = QString::number(File.volumeSerial_);
            }
            Files.append(Item);
        }
        return Json({{"files", Files}, {"fields", QJsonArray::fromStringList(Request.fields_)}});
    }

    inline std::optional<Batch> Decode(const QByteArray& Payload)
    {
        if (Payload.size() > MaxPayload || !Payload.isValidUtf8()) return {};
        const auto Object = QJsonDocument::fromJson(Payload).object();
        const auto Files = Object["files"].toArray(), Fields = Object["fields"].toArray();
        if (Files.empty() || Files.size() > meta::limits::Files || Fields.empty() || Fields.size() > 128) return {};
        Batch Result;
        for (const auto& Entry : Files) {
            const auto Item = Entry.toObject();
            meta::FileKey File;
            File.path_ = Item["path"].toString();
            if (!LocalPath(File.path_) || File.path_.size() == 3) return {};
            if (Item.contains("id")) {
                File.fileId_ = QByteArray::fromHex(Item["id"].toString().toLatin1());
                File.volumeSerial_ = Item["serial"].toString().toULongLong();
                if (File.fileId_.size() != 16) return {};
            }
            Result.files_.append(File);
        }
        for (const auto& Field : Fields) {
            const auto Name = Field.toString();
            if (!Name.startsWith("tag.") || Name.size() <= 4 || Name.size() > 256 || Name.contains(QChar::Null)) return {};
            Result.fields_.append(Name);
        }
        if (Encode(Result) != Json(Object)) return {};
        return Result;
    }
}
