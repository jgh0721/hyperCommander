#pragma once

#include "UniqueLibs/components/componentManager.hpp"
#include "commonLibs/document/epub/epubArchive.hpp"
#include <QFile>
#include <QUrl>
#include <QCryptographicHash>
#include <QJsonArray>

namespace hc::tests
{
    inline QString sha(const QByteArray& Data)
    {
        return QString::fromLatin1(QCryptographicHash::hash(Data,QCryptographicHash::Sha256).toHex());
    }
    inline QJsonObject manifest(const QString& Path,const QString& Id="ExifTool")
    {
        using namespace document::epub::detail;
        QFile F(Path);
        if (!F.open(QIODevice::ReadOnly)) return {};
        const auto Data=F.readAll();
        const bool Exif=Id=="ExifTool";
        const auto Prefix=Exif ? QString("exiftool-13.68_64/") : QString();
        const auto Entry=Exif ? QString("exiftool.exe") : QString("hc-xmp.dll");
        const auto Source=Exif ? QString("exiftool(-k).exe") : Entry;
        QJsonObject Files;
        try {
            Archive Zip(Data,{},64<<20,ZipMode::General);
            for (const auto& Item : Zip.Entries()) {
                if (Item.directory_) continue;
                const auto Relative=Item.path_.mid(Prefix.size());
                Files[Relative==Source ? Entry : Relative]=sha(Zip.Read(Item.path_));
            }
        } catch (const Rejected& Error) { qWarning() << Error.code_ << Error.location_; return {}; }
        return {{"url",QUrl::fromLocalFile(Path).toString()},{"version","test"},{"id",Id},{"arch","x64"},{"abi",1},
            {"maxBytes",32<<20},{"entry",Entry},{"source",Source},{"prefix",Prefix},{"archive",sha(Data)},{"files",Files}};
    }
}
