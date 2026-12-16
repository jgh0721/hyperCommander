#pragma once

#include "metaTypes.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <cmath>

namespace hc::meta
{
    // Protocol v1. All wide integers are canonical decimal strings, bytes
    // lowercase hex. Unknown fields/types require negotiation of a new version.
    inline QJsonObject RevisionJson(const Revision& Rev)
    {
        return {{"size", QString::number(Rev.size_)}, {"mtime", QString::number(Rev.mtime_)},
            {"ctime", QString::number(Rev.ctime_)}};
    }

    inline Revision ParseRevision(const QJsonObject& Json)
    {
        return {Json["size"].toString().toLongLong(), Json["mtime"].toString().toLongLong(),
            Json["ctime"].toString().toLongLong()};
    }

    inline QJsonObject FileJson(const FileKey& Key)
    {
        QJsonObject Json{{"volume", Key.volumeGuid_.toString(QUuid::WithoutBraces)},
            {"serial", QString::number(Key.volumeSerial_)}, {"id", QString::fromLatin1(Key.fileId_.toHex())},
            {"source", int(Key.idSource_)}, {"path", Key.path_}, {"revision", RevisionJson(Key.rev_)}};
        if (Key.sidecarRev_) Json["sidecar"] = RevisionJson(*Key.sidecarRev_);
        return Json;
    }

    inline QJsonObject ValueJson(const TagValue& Value)
    {
        QJsonObject Json{{"type", int(Value.value_.index())}, {"truncated", Value.truncated_}};
        std::visit([&](const auto& Item) {
            using T = std::decay_t<decltype(Item)>;
            if constexpr (std::is_same_v<T, BinaryRef>) {
                Json["value"] = QJsonObject{{"id", Item.id_}, {"mime", Item.mime_},
                    {"size", QString::number(Item.size_)}, {"sha256", QString::fromLatin1(Item.sha256_.toHex())}};
            } else if constexpr (std::is_same_v<T, QDateTime>) {
                // Preserve zone identity across DST folds, and distinguish a floating
                // wall clock (no offset supplied by camera) from explicit UTC.
                Json["value"] = Item.toString(Qt::ISODateWithMs);
                if (Item.timeSpec() == Qt::TimeZone) Json["zone"] = QString::fromUtf8(Item.timeZone().id());
            } else if constexpr (std::is_same_v<T, qint64>) Json["value"] = QString::number(Item);
            else Json["value"] = Item;
        }, Value.value_);
        return Json;
    }

    inline std::optional<TagValue> ParseValue(const QJsonObject& Json)
    {
        TagValue Value;
        Value.truncated_ = Json["truncated"].toBool();
        const auto Item = Json["value"];
        switch (Type(Json["type"].toInt(-1))) {
        case Type::Text: Value.value_ = Item.toString(); break;
        case Type::Integer: Value.value_ = Item.toString().toLongLong(); break;
        case Type::Real:
            if (!Item.isDouble() || !std::isfinite(Item.toDouble())) return {};
            Value.value_ = Item.toDouble();
            break;
        case Type::DateTime: {
            auto Date = QDateTime::fromString(Item.toString(), Qt::ISODateWithMs);
            if (Json.contains("zone")) Date = Date.toTimeZone(QTimeZone(Json["zone"].toString().toUtf8()));
            if (!Date.isValid()) return {};
            Value.value_ = Date;
            break;
        }
        case Type::Binary: {
            const auto Object = Item.toObject();
            BinaryRef Ref{Object["id"].toString(), Object["mime"].toString(), Object["size"].toString().toLongLong(),
                QByteArray::fromHex(Object["sha256"].toString().toLatin1())};
            if (Ref.size_ < 0 || Ref.sha256_.size() != 32 || Ref.id_.isEmpty()) return {};
            Value.value_ = Ref;
            break;
        }
        default: return {};
        }
        if (ValueJson(Value) != Json) return {};
        return Value;
    }

    inline QJsonObject ResultJson(const ReadResult& Result)
    {
        QJsonObject Fields;
        for (auto It = Result.fields_.cbegin(); It != Result.fields_.cend(); ++It) {
            QJsonArray Values;
            for (const auto& Value : It.value()) Values.append(ValueJson(Value));
            Fields.insert(It.key(), Values);
        }
        return {{"protocol", Protocol}, {"key", FileJson(Result.key_)}, {"state", int(Result.state_)},
            {"generation", QString::number(Result.generation_)}, {"fields", Fields},
            {"error", Result.errorCode_}, {"truncated", Result.truncated_}};
    }

    inline std::optional<ReadResult> ParseResult(const QByteArray& Bytes)
    {
        if (Bytes.size() > limits::ResponseBytes || !Bytes.isValidUtf8()) return {};
        const auto Json = QJsonDocument::fromJson(Bytes).object();
        const int State = Json["state"].toInt(-1);
        if (Json["protocol"].toInt() != Protocol || State < 0 || State > int(ReadState::Error)) return {};
        ReadResult Result;
        Result.state_ = ReadState(State);
        Result.errorCode_ = Json["error"].toString();
        Result.truncated_ = Json["truncated"].toBool();
        Result.generation_ = Json["generation"].toString().toULongLong();
        const auto Key = Json["key"].toObject();
        Result.key_ = {QUuid(Key["volume"].toString()), Key["serial"].toString().toULongLong(),
            QByteArray::fromHex(Key["id"].toString().toLatin1()), IdSource(Key["source"].toInt(-1)),
            Key["path"].toString(), ParseRevision(Key["revision"].toObject())};
        if (Key.contains("sidecar")) Result.key_.sidecarRev_ = ParseRevision(Key["sidecar"].toObject());
        if (!Result.key_.IsValid()) return {};
        const auto Fields = Json["fields"].toObject();
        if (Fields.size() > limits::Fields) return {};
        for (auto It = Fields.begin(); It != Fields.end(); ++It) {
            if (It.key().isEmpty() || It.value().toArray().isEmpty()) return {};
            auto& Values = Result.fields_[It.key()];
            for (const auto& Object : It.value().toArray()) {
                auto Value = ParseValue(Object.toObject());
                if (!Value) return {};
                Values.append(*Value);
            }
        }
        // Fail closed on coercion, malformed hex, overflow or missing keys.
        if (ResultJson(Result) != Json) return {};
        return Result;
    }

    inline TagValue Preview(const QString& Text)
    {
        auto Bytes = Text.toUtf8();
        if (Bytes.size() <= limits::PreviewBytes) return {Text};
        qsizetype End = limits::PreviewBytes;
        while ((Bytes[End] & 0xc0) == 0x80) --End;
        return {QString::fromUtf8(Bytes.first(End)), true};
    }
}
