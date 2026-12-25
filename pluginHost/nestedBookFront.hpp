#pragma once

/// 공통 라이브러리
#include "commonLibs/document/documentFormatSupport.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QDir>
#include <QString>
#include <QTemporaryFile>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

namespace hc::plugins
{
/// Collects the first bytes of a ZIP that is being taken out of another archive.
/// Over a network that takes seconds, but its first page is there much earlier.
/// Only the headers are looked at here; the isolated viewer decodes the image.
class NestedBookFront final
{
public:
    /// Gets a file with the front of the archive. False if it holds no complete image yet.
    using Show = std::function<bool(const QString& File)>;
    explicit NestedBookFront(Show Show) : show_(std::move(Show)) {}

    static bool Supports(const QString& Name)
    {
        return Name.endsWith(".zip", Qt::CaseInsensitive) || Name.endsWith(".cbz", Qt::CaseInsensitive);
    }
    void Add(const std::vector<std::byte>& Bytes)
    {
        if (done_) return;
        bytes_.append(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size()));
        while (!done_ && bytes_.size() >= needed_) look();
        if (bytes_.size() > Limit) done_ = true;
        if (done_) bytes_ = {};
    }

private:
    static constexpr qsizetype Limit = 32 * 1024 * 1024, HeaderSize = 30, FirstTry = 512 * 1024;

    void look()
    {
        const auto* Header = bytes_.constData() + at_;
        const auto U16 = [&](int At) { return qFromLittleEndian<quint16>(Header + At); };
        const auto Flags = U16(6);
        const qsizetype Packed = qFromLittleEndian<quint32>(Header + 18);
        // Not a plain archive in reading order: wait for the whole file instead of guessing.
        if (std::memcmp(Header, "PK\x03\x04", 4) != 0 || (Flags & (1 | 64)) || Packed > Limit) {
            done_ = true;
            return;
        }
        const auto NameEnd = at_ + HeaderSize + U16(26);
        if (bytes_.size() < NameEnd) {
            needed_ = NameEnd;
            return;
        }
        const auto Name = QString::fromUtf8(bytes_.constData() + at_ + HeaderSize, U16(26));
        const auto Start = NameEnd + U16(28);
        const bool SizeFollows = (Flags & 8) && !Packed;
        if (!isPage(Name)) {
            // The length of a descriptor behind the data is only known by what comes after it.
            done_ = (Flags & 8) != 0;
            at_ = Start + Packed;
            needed_ = at_ + HeaderSize;
            return;
        }
        if (!SizeFollows && bytes_.size() < Start + Packed) {
            needed_ = Start + Packed;
            return;
        }
        if (SizeFollows && bytes_.size() < Start + FirstTry) {
            needed_ = Start + FirstTry;
            return;
        }
        QTemporaryFile File(QDir::tempPath() + "/hc-front-XXXXXX.zip");
        const bool Shown = File.open() && File.write(bytes_) == bytes_.size() && File.flush() && show_(File.fileName());
        // Without a size in the header, try again when twice as much has arrived.
        done_ = Shown || !SizeFollows;
        needed_ = bytes_.size() * 2;
    }
    static bool isPage(const QString& Name)
    {
        for (const auto& Part : Name.split('/'))
            if (Part.startsWith('.') || Part.compare("__MACOSX", Qt::CaseInsensitive) == 0) return false;
        const auto Suffix = Name.section('.', -1).toLower().toStdString();
        return std::ranges::find(document::ImageDocumentExtensions, Suffix) != document::ImageDocumentExtensions.end();
    }

    Show show_;
    QByteArray bytes_;
    qsizetype at_ = 0, needed_ = HeaderSize;
    bool done_ = false;
};
}
