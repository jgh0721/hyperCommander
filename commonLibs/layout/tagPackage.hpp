#pragma once
#include "productLayout.hpp"
#include "../Qt/sha256.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <array>
#include <mutex>
#include <optional>

namespace hc::layout
{
    // The inventory continues to list the carrier paths after retirement. A
    // carrier is never a loadable plugin. Unpackaged builds supply compiled pins.
    using TagPins = std::array<QByteArray, 3>;
    namespace detail {
        inline constexpr std::array TagFiles{"hc_tag_core.dll", "hypertag.json", "source-lock.json"};
#ifdef Q_OS_WIN
        struct TagFileStamp {
            QByteArray id_;
            qint64 size_{}, written_{}, changed_{};
            bool operator==(const TagFileStamp&) const = default;
        };
        using TagStamps = std::array<TagFileStamp, TagFiles.size() + 1>;

        inline std::optional<TagStamps> tagStamps(const QDir& Base)
        {
            TagStamps Result{};
            const auto Package = QString::fromLatin1(HyperTagPackage) + '/';
            for (size_t Index = 0; Index < Result.size(); ++Index) {
                const bool Inventory = Index == TagFiles.size();
                const auto Path = QDir::toNativeSeparators(Base.absoluteFilePath(
                    Inventory ? QStringLiteral("product-inventory.json") : Package + QString::fromLatin1(TagFiles[Index])));
                const HANDLE File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), GENERIC_READ,
                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (File == INVALID_HANDLE_VALUE) {
                    if (Inventory && GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                    return {};
                }
                FILE_ID_INFO Id{};
                FILE_STANDARD_INFO Size{};
                FILE_BASIC_INFO Times{};
                const bool Valid = GetFileInformationByHandleEx(File, FileIdInfo, &Id, sizeof Id)
                    && GetFileInformationByHandleEx(File, FileStandardInfo, &Size, sizeof Size)
                    && GetFileInformationByHandleEx(File, FileBasicInfo, &Times, sizeof Times);
                CloseHandle(File);
                if (!Valid || !Times.ChangeTime.QuadPart || (Times.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
                Result[Index] = {QByteArray(reinterpret_cast<const char*>(&Id), sizeof Id),
                    Size.EndOfFile.QuadPart, Times.LastWriteTime.QuadPart, Times.ChangeTime.QuadPart};
            }
            return Result;
        }
#endif

        inline bool verifyTagPackage(const QDir& Base, const TagPins& Pins, int* FileHashes)
        {
            QFile Inventory(Base.filePath("product-inventory.json"));
            const bool Installed = Inventory.exists();
            QJsonArray Entries;
            if (Installed) {
                if (!Inventory.open(QIODevice::ReadOnly) || Inventory.size() > 1048576) return false;
                Entries = QJsonDocument::fromJson(Inventory.readAll()).object()["files"].toArray();
                if (Entries.isEmpty()) return false;
            }
            const auto Package = QString::fromLatin1(HyperTagPackage) + '/';
            const auto Prefix = QString::fromLatin1(RootCarrier) + '/' + Package;
            for (size_t Index = 0; Index < TagFiles.size(); ++Index) {
                const QString Leaf = QString::fromLatin1(TagFiles[Index]);
                const QFileInfo Info(Base.filePath(Package + Leaf));
                if (!Info.isFile() || Info.isSymLink() || Info.size() > 536870912
                    || Info.canonicalFilePath().compare(Base.canonicalPath() + '/' + Package + Leaf, Qt::CaseInsensitive)) return false;
                QByteArray Expected;
                if (Installed) {
                    for (const auto& Value : Entries) {
                        const auto Entry = Value.toObject();
                        if (Entry["path"].toString() != Prefix + Leaf) continue;
                        if (!Expected.isEmpty() || Entry["size"].toInteger(-1) != Info.size()) return false;
                        Expected = Entry["sha256"].toString().toLatin1();
                        if (Expected.size() != 64) return false;
                    }
                    if (Expected.isEmpty() || (!Pins[Index].isEmpty() && Expected != Pins[Index])) return false;
                } else Expected = Pins[Index];
                QFile File(Info.absoluteFilePath());
                crypto::Sha256 Hash;
                if (Expected.size() != 64 || !File.open(QIODevice::ReadOnly)) return false;
                if (FileHashes) ++*FileHashes;
                if (!Hash.AddData(&File) || Hash.Result().toHex() != Expected)
                    return false;
            }
            return true;
        }
    }

    inline bool TagPackageReady(const QString& Root, const TagPins& Pins = {}, bool ForceVerification = false,
        int* FileHashes = nullptr)
    {
        if (FileHashes) *FileHashes = 0;
        const QDir Base(Root);
#ifdef Q_OS_WIN
        // The host independently verifies the pinned files after acquiring its read locks.
        if (ForceVerification) return detail::verifyTagPackage(Base, Pins, FileHashes);
        struct Decision {
            QString root_;
            TagPins pins_;
            detail::TagStamps stamps_;
            bool ready_;
        };
        static std::mutex Mutex;
        static std::optional<Decision> Last;
        const std::lock_guard Guard(Mutex);
        const auto Before = detail::tagStamps(Base);
        if (Before && Last && Last->root_ == Base.absolutePath() && Last->pins_ == Pins && Last->stamps_ == *Before)
            return Last->ready_;
        Last.reset();
        const bool Ready = detail::verifyTagPackage(Base, Pins, FileHashes);
        if (Before && Before == detail::tagStamps(Base))
            Last = Decision{Base.absolutePath(), Pins, *Before, Ready};
        return Ready;
#else
        Q_UNUSED(ForceVerification);
        return detail::verifyTagPackage(Base, Pins, FileHashes);
#endif
    }
}
