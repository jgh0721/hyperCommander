#pragma once

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/remote/wire/protocol.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QStringConverter>
#include <QtEndian>

namespace hc::remote::peer::compare
{
    // The caller can choose a fixed comparison mode, never a binary or command line.
    inline constexpr int TextLimit = 16 * 1024 * 1024, ResultLimit = 32 * 1024 * 1024;

    // Treat a final newline as content. Invalid text falls back to the raw digest.
    inline QByteArray TextDigest(QByteArrayView Bytes)
    {
        if (Bytes.size() > TextLimit) return {};
        const auto Codec = QStringConverter::encodingForData(Bytes).value_or(QStringConverter::Utf8);
        if (Codec != QStringConverter::Utf8 && Codec != QStringConverter::Utf16LE && Codec != QStringConverter::Utf16BE) return {};
        QStringDecoder Decoder(Codec, QStringConverter::Flag::Stateless);
        QString Text = Decoder.decode(Bytes);
        if (Decoder.hasError() || Text.contains(QChar(0))) return {};
        Text.replace("\r\n", "\n").replace('\r', '\n');
        return crypto::Sha256::Hash(Text.toUtf8());
    }

    // A bounded result consists of [status, left, right] rows. Each side is
    // absent or [relative path, length, modified, attributes, revision].
    inline std::optional<QCborArray> Rows(const QCborMap &Reply)
    {
        const auto Payload = Reply.value(1).toByteArray();
        if (Payload.size() < 5 || Payload.size() > MaxBody || qFromBigEndian<quint32>(Payload.constData()) > ResultLimit) return {};
        const auto Data = qUncompress(Payload);
        if (Data.isEmpty() || Data.size() > ResultLimit) return {};
        auto Result = QCborValue::fromCbor(Data);
        if (!Result.isArray() || Result.toArray().size() > 100000) return {};
        return Result.toArray();
    }
}
