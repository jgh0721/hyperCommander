#pragma once

#include <QStringList>
#include <QMap>

namespace hc::tag
{
    // Stable provider IDs and versions shared by the in-host descriptor and the cache.
    // Extension matching only narrows the set. The parser still verifies the signature.
    struct ProviderInfo {
        const char* id_;
        const char* extensions_;
        int version_ = 1;
        bool Accepts(const QString& Ext) const
        {
            return QString::fromLatin1(extensions_).split(' ').contains(Ext,Qt::CaseInsensitive);
        }
    };

    inline constexpr ProviderInfo Audio{"audioTagLib","mp3 flac ogg opus m4a ape wv wav aiff aif dsf dff wma mp4 m4v mov mkv webm"};
    inline constexpr ProviderInfo Wic{"imageWic","jpg jpeg tiff tif png",2};
    inline constexpr ProviderInfo Heif{"imageHeif","heic heif avif",2};
    inline constexpr ProviderInfo Raw{"rawLibRaw","cr3 arw nef dng"};
    inline constexpr ProviderInfo XmpReader{"xmpSidecar","xmp",2};
    inline constexpr ProviderInfo Tiny{"imageTinyExif","jpg jpeg webp",2};
    inline constexpr ProviderInfo Video{"videoMediaInfo","mp4 mov m4v mkv webm avi ts wmv"};

    inline QMap<QString,int> Versions(const QString& Ext, bool Sidecar)
    {
        QMap<QString,int> Result;
        for (const auto& Info : {Audio,Wic,Heif,Raw,XmpReader,Tiny,Video})
            if (Info.Accepts(Ext)) Result.insert(Info.id_,Info.version_);
        if (Sidecar) Result.insert(XmpReader.id_,XmpReader.version_);
        return Result;
    }
}
