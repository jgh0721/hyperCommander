#pragma once
#include <QColorSpace>
#include <QImage>
namespace hc::document
{
    // convertToFormat() carries the profile into any pixel layout, so a gray
    // JPEG converted to ARGB32 keeps its gray profile. Qt then rejects every
    // color conversion of that image (Qt 6.12.1: convertedToColorSpace() is
    // null, setColorSpace() refuses the same pairing). Gray profiles describe
    // only gray (or alpha) pixels, CMYK profiles only CMYK pixels.
    inline bool ImageColorFitsPixels(const QImage& Image)
    {
        const auto Profile=Image.colorSpace();
        if(!Profile.isValid())return true;
        const auto Pixels=Image.pixelFormat().colorModel();
        switch(Profile.colorModel()){
        case QColorSpace::ColorModel::Rgb:return Pixels!=QPixelFormat::CMYK;
        case QColorSpace::ColorModel::Gray:return Pixels==QPixelFormat::Grayscale||Pixels==QPixelFormat::Alpha;
        case QColorSpace::ColorModel::Cmyk:return Pixels==QPixelFormat::CMYK;
        default:return false;
        }
    }
    inline QImage ImageColorSource(QImage Source)
    {
        // A profile that cannot describe the pixels is treated as untagged.
        // Rendering then matches an untagged page instead of failing it.
        if(!Source.colorSpace().isValid()||!ImageColorFitsPixels(Source)){
            // An RGB profile cannot be assigned to CMYK pixels. Untagged JPEGs
            // use Qt's default CMYK conversion before the RGB color pipeline.
            if(Source.format()==QImage::Format_CMYK8888)Source=Source.convertToFormat(QImage::Format_RGBA8888);
            Source.setColorSpace(QColorSpace::SRgb);
        }
        return Source;
    }
    inline QColorSpace ImageWorkingColorSpace(const QImage& Source)
    {
        const auto Profile=Source.colorSpace();
        if(!Profile.isValid()||!ImageColorFitsPixels(Source))return QColorSpace(QColorSpace::SRgb);
        // CMYK, gray and LUT profiles require a transform to a linear RGB space.
        if(Profile.colorModel()!=QColorSpace::ColorModel::Rgb||Profile.transformModel()!=QColorSpace::TransformModel::ThreeComponentMatrix)
            return QColorSpace(QColorSpace::ProPhotoRgb);
        return Profile;
    }
    inline QColorSpace ImageEncodedColorSpace(const QImage& Source,const QColorSpace& Working,const QColorSpace& Target)
    {
        const auto Profile=Source.colorSpace();
        if(Profile.isValid()&&ImageColorFitsPixels(Source)&&(Profile.colorModel()!=QColorSpace::ColorModel::Rgb||Profile.transformModel()!=QColorSpace::TransformModel::ThreeComponentMatrix))
            return Target.isValid()?Target:QColorSpace(QColorSpace::SRgb);
        return Working;
    }
}
