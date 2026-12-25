#include "stdafx.h"
#include "../install/install.hpp"

/// 공통 라이브러리
#include "HyperCommanderUpdater/updateProtocol.hpp"

namespace hc::remote::admin
{
namespace
{
using namespace hc::update;

bool dependencies(const QString& File, const QStringList& Allowed)
{
    // Inspect PE imports without running DllMain or consulting PATH.
    const auto Bytes = ReadBounded(QDir::toNativeSeparators(File).toStdWString(), 128 << 20);
    auto At = [&](size_t Offset, void* Target, size_t Length) {
        if (Offset > Bytes.size() || Length > Bytes.size() - Offset) return false;
        memcpy(Target, Bytes.data() + Offset, Length);
        return true;
    };
    IMAGE_DOS_HEADER Dos{};
    IMAGE_NT_HEADERS64 Nt{};
    if (!At(0, &Dos, sizeof Dos) || Dos.e_magic != IMAGE_DOS_SIGNATURE || Dos.e_lfanew < 0
        || !At(Dos.e_lfanew, &Nt, sizeof Nt) || Nt.Signature != IMAGE_NT_SIGNATURE
        || Nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || Nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC
        || Nt.FileHeader.NumberOfSections > 96 || Nt.FileHeader.SizeOfOptionalHeader != sizeof Nt.OptionalHeader
        || Nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].Size) return false;
    std::vector<IMAGE_SECTION_HEADER> Sections(Nt.FileHeader.NumberOfSections);
    if (!At(Dos.e_lfanew + sizeof Nt, Sections.data(), Sections.size() * sizeof(IMAGE_SECTION_HEADER))) return false;
    auto Offset = [&](DWORD Rva) -> size_t {
        for (auto& S : Sections)
            if (Rva >= S.VirtualAddress && Rva - S.VirtualAddress < S.SizeOfRawData)
                return size_t(S.PointerToRawData) + (Rva - S.VirtualAddress);
        return Bytes.size();
    };
    wchar_t System[MAX_PATH]{};
    if (!GetSystemDirectoryW(System, MAX_PATH)) return false;
    const auto Imports = Nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    size_t Start = Offset(Imports.VirtualAddress);
    for (int I = 0; I < 512; ++I) {
        IMAGE_IMPORT_DESCRIPTOR Entry{};
        if (!At(Start + I * sizeof Entry, &Entry, sizeof Entry)) return false;
        if (!Entry.Name) return true;
        const auto Pos = Offset(Entry.Name), End = Bytes.find('\0', Pos);
        if (End == std::string::npos || End - Pos > 128 || End == Pos) return false;
        const auto Leaf = QString::fromLatin1(Bytes.data() + Pos, End - Pos);
        if (!Leaf.endsWith(".dll", Qt::CaseInsensitive) || Leaf.contains('/') || Leaf.contains('\\') || Leaf.contains(':'))
            return false;
        if (!Allowed.contains(Leaf, Qt::CaseInsensitive) && !Leaf.startsWith("api-ms-win-", Qt::CaseInsensitive)
            && !QFileInfo(QString::fromWCharArray(System) + '/' + Leaf).isFile()) return false;
    }
    return false;
}

bool product(const QString& File, const QString& Leaf, const QString& Version, QByteArray Hash, qint64 Size)
{
    auto Path = QDir::toNativeSeparators(File).toStdWString();
    if (Size <= 0 || QFileInfo(File).size() != Size || Hash.size() != 64 || HashFile(Path) != Hash.toStdString())
        return false;
#ifndef HC_ADMIN_VM_FIXTURE
    VerifyProductFile(Path, Leaf.toStdString(), Hash.toStdString(), Size);
    if (Leaf == Image) {
        VerifyImageVersion(Path, Version.toStdString());
        DWORD Length = GetFileVersionInfoSizeW(Path.c_str(), nullptr);
        QByteArray Info(Length, 0);
        if (!Length || !GetFileVersionInfoW(Path.c_str(), 0, Length, Info.data())) return false;
        auto Match = [&](PCWSTR Field, PCWSTR Expected) {
            LPVOID Value{};
            UINT Count{};
            return VerQueryValueW(Info.data(), Field, &Value, &Count) && Count > 0 &&
                QString::fromWCharArray(static_cast<PCWSTR>(Value), Count - 1) == QString::fromWCharArray(Expected);
        };
        if (!Match(L"\\StringFileInfo\\041204b0\\ProductName", L"HyperCommander")
            || !Match(L"\\StringFileInfo\\041204b0\\OriginalFilename", L"HyperCommanderAdmin.exe")) return false;
    }
#endif
    return true;
}
}

bool Stage(const QString& Product, const QString& Copy, const QString& Version, const QString& Floor)
{
    using namespace hc::update;
    try {
        if (Version.isEmpty() || Version.size() > 23 || (!Floor.isEmpty()
            && ParseVersion(Version.toStdString()) <= ParseVersion(Floor.toStdString()))) return false;
        ParseVersion(Version.toStdString());
        const auto Root = Path(QDir::toNativeSeparators(Product).toStdWString());
        const auto Bytes = ReadBounded(Root / L"product-inventory.json", 1048576);
        const QStringList Required{Image, "Qt6Core.dll", "Qt6Network.dll"};
        struct Entry { QByteArray hash_; qint64 size_; };
        QHash<QString, Entry> Entries;
#ifndef HC_ADMIN_VM_FIXTURE
        const auto Release = ParseManifest(AuthenticateManifest(Root / L"update-manifest.cat", Root / L"update-manifest.json"));
        if (Release.version_ != Version.toStdString() || Release.inventoryHash_ != HashBytes(Bytes)) return false;
        const auto Inventory = ParseInventory(Bytes);
        if (Inventory.version_ != Release.version_) return false;
        for (const auto& File : Inventory.files_) {
            auto Key = QString::fromStdString(File.path_);
            if (Key.startsWith("Libs/RootFiles/")) Key.remove(0, QStringLiteral("Libs/RootFiles/").size());
            if (!Required.contains(Key)) continue;
            if (Entries.contains(Key)) return false;
            Entries.insert(Key, {QByteArray::fromStdString(File.hash_), qint64(File.size_)});
        }
#else
        const auto Manifest = QJsonDocument::fromJson(QByteArray::fromStdString(Bytes)).object();
        if (Manifest["version"].toString() != Version) return false;
        for (const auto V : Manifest["files"].toArray()) {
            auto F = V.toObject();
            const auto Key = F["path"].toString();
            if (!Required.contains(Key) || Entries.contains(Key) || F["version"].toString() != Version) return false;
            Entries.insert(Key, {F["sha256"].toString().toLatin1(), F["size"].toInteger()});
        }
#endif
        if (Entries.size() != Required.size() || !QDir().mkdir(Copy)) return false;
        auto Cleanup = qScopeGuard([&] {
            for (const auto& Leaf : Required) QFile::remove(Copy + '/' + Leaf);
            QDir().rmdir(Copy);
        });
        for (const auto& Leaf : Required) {
            const auto Destination = Copy + '/' + Leaf;
            const auto Source = Product + '/' + Leaf;
            CheckPlainPath(QDir::toNativeSeparators(Source).toStdWString());
            const auto Entry = Entries.value(Leaf);
            if (Entry.size_ <= 0 || Entry.size_ > (128 << 20)) return false;
            // Create new files with the protected directory's inherited ACL. CopyFile can carry source ACLs.
            auto Content = ReadBounded(QDir::toNativeSeparators(Source).toStdWString(), 128 << 20);
            QFile Output(Destination);
            if (!Output.open(QIODevice::NewOnly | QIODevice::WriteOnly)
                || Output.write(Content.data(), Content.size()) != Content.size() || !Output.flush()) return false;
            Output.close();
            if (!product(Destination, Leaf, Version, Entry.hash_, Entry.size_) || !dependencies(Destination, Required))
                return false;
        }
        Cleanup.dismiss();
        return true;
    } catch (...) { return false; }
}
}
