#include "stdafx.h"
#include "tagEngines.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "HyperCommanderUpdater/updateProtocol.hpp"
#include "hcTagManifest.hpp"
#include "hcExifToolFiles.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/layout/productLayout.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDirIterator>
#include <QHash>
#include <windows.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagEngines,"hc.tag.engines")

namespace hc::meta
{
    struct EngineLease::Locks {
        QList<HANDLE> handles_;
        ~Locks() { for (auto Handle : handles_) CloseHandle(Handle); }

        bool Hold(const QString& Path,bool Directory)
        {
            const auto Handle=CreateFileW(Path.toStdWString().c_str(),Directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                Directory ? FILE_SHARE_READ|FILE_SHARE_WRITE : FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT|(Directory ? FILE_FLAG_BACKUP_SEMANTICS : 0),nullptr);
            if (Handle==INVALID_HANDLE_VALUE) return false;
            handles_.append(Handle);
            BY_HANDLE_FILE_INFORMATION Info{};
            return GetFileInformationByHandle(Handle,&Info) && !(Info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)
                && bool(Info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)==Directory && (Directory || Info.nNumberOfLinks==1);
        }
    };

    QString EngineVersion(BundledEngine Engine)
    {
        return QString::fromLatin1(Engine==BundledEngine::ExifTool ? HcExifToolVersion : HcXmpVersion);
    }

    EngineLease AcquireEngine(BundledEngine Engine)
    {
        return VerifyEngine(Engine,QCoreApplication::applicationDirPath());
    }

    EngineLease VerifyEngine(BundledEngine Engine,const QString& ProductRoot)
    {
        const QDir Root(ProductRoot);
        const bool Exif=Engine==BundledEngine::ExifTool;
        const auto Directory=QString::fromLatin1(Exif ? layout::ExifToolLibraries : layout::XmpLibraries);
        const auto Entry=Directory+(Exif ? "/exiftool.exe" : "/hc-xmp.dll");
        auto Executable=Root.filePath(Entry);
        auto Locks=std::make_shared<EngineLease::Locks>();
        try {
            if (!Root.isAbsolute()) return {};
#ifdef HC_TAG_XMP_TEST_SHA
            if (!Exif && ProductRoot==QCoreApplication::applicationDirPath()) {
                Executable=QString::fromUtf8(HC_TAG_XMP_TEST_PATH);
                update::CheckPlainPath(Executable.toStdWString());
                if (!Locks->Hold(Executable,false) || update::HashFile(Executable.toStdWString())!=HC_TAG_XMP_TEST_SHA)
                    return {};
                return {Executable,HC_TAG_XMP_TEST_SHA,Locks};
            }
#endif
            const auto Folder=Root.filePath(Directory);
            update::CheckPlainPath(Folder.toStdWString());
            if (!Locks->Hold(Root.filePath("Libs"),true) || !Locks->Hold(Folder,true)) return {};
            QHash<QString,QByteArray> Pins;
            if (Exif) {
                for (const auto& File : HcExifToolFiles)
                    Pins.insert(Directory+"/"+QString::fromLatin1(File.path_),File.hash_);
            } else Pins.insert(Entry,HcBuiltinXmpSha256);
            const auto EntryHash=Pins.value(Entry);
            if (EntryHash.isEmpty()) return {};

            QHash<QString,quint64> Sizes;
            if constexpr (HC_VERIFY_TAG_SIGNATURE) {
                const auto Inventory=update::ParseInventory(update::ReadBounded(
                    Root.filePath("product-inventory.json").toStdWString(),1048576));
                for (const auto& File : Inventory.files_) {
                    const auto Name=QString::fromStdString(File.path_);
                    if (!Name.startsWith(Directory+"/")) continue;
                    if (Pins.value(Name)!=QByteArray::fromStdString(File.hash_)) return {};
                    Sizes.insert(Name,File.size_);
                }
                if (Sizes.size()!=Pins.size()) return {};
            }
            // The Perl runtime loads scripts and native extensions by name. Reject
            // extra files as well as changes to the launcher or its dependencies.
            QDirIterator Items(Folder,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
            while (Items.hasNext()) {
                const auto Path=Items.next();
                const auto IsDir=Items.fileInfo().isDir();
                if (!Locks->Hold(Path,IsDir)) return {};
                if (IsDir) continue;
                const auto Name=Root.relativeFilePath(Path);
                const auto Pin=Pins.take(Name);
                if (Pin.isEmpty()) return {};
                if constexpr (HC_VERIFY_TAG_SIGNATURE)
                    update::VerifyProductFile(Path.toStdWString(),Name.toStdString(),Pin.toStdString(),Sizes.value(Name));
                else if (update::HashFile(Path.toStdWString())!=Pin.toStdString()) return {};
            }
            if (!Pins.isEmpty()) return {};
            return {Executable,EntryHash,Locks};
        } catch (const std::exception&) { return {}; }
    }
}
