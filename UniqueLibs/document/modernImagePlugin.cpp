#include <QImageIOPlugin>
#include <QPainter>
#include <src/webp/decode.h>
#include <png.h>
#include "imageJpegPreview.hpp"
#include <algorithm>
#include <vector>
#include <QImageIOHandler>
#include <QImage>
#include <QColorSpace>
#include <QIODevice>
#include <QBuffer>
#include <QTransform>
#include <QDebug>
#include <QThread>
#include <QtEndian>
#include <libheif/heif.h>
#include <avif/avif.h>
#include <cstring>
#include <limits>
#include <memory>

namespace
{
QColorSpace ColorSpace(int Primaries, int Transfer)
{
    const auto P = Primaries == 9    ? QColorSpace::Primaries::Bt2020
                   : Primaries == 12 ? QColorSpace::Primaries::DciP3D65
                                     : QColorSpace::Primaries::SRgb;
    const auto T = Transfer == 16                                      ? QColorSpace::TransferFunction::St2084
                   : Transfer == 18                                    ? QColorSpace::TransferFunction::Hlg
                   : Transfer == 8                                     ? QColorSpace::TransferFunction::Linear
                   : Transfer == 1 || Transfer == 14 || Transfer == 15 ? QColorSpace::TransferFunction::Bt2020
                                                                       : QColorSpace::TransferFunction::SRgb;
    return QColorSpace(P, T);
}
bool Avif(QIODevice *Device)
{
    if (!Device)
        return false;
    const auto Bytes = Device->peek(256);
    avifROData Raw{reinterpret_cast<const uint8_t *>(Bytes.constData()), size_t(Bytes.size())};
    return avifPeekCompatibleFileType(&Raw);
}
bool Heif(QIODevice *Device)
{
    if (!Device)
        return false;
    const auto Bytes = Device->peek(256);
    if (Bytes.size() < 12)
        return false;
    const auto Type = heif_check_filetype(reinterpret_cast<const uint8_t *>(Bytes.constData()), int(Bytes.size()));
    if (Type == heif_filetype_yes_supported)
        return true;
    if (Type != heif_filetype_maybe || Bytes.mid(4, 4) != "ftyp")
        return false;
    const auto BoxSize = qFromBigEndian<quint32>(Bytes.constData());
    for (int At = 8; At + 4 <= Bytes.size() && quint32(At + 4) <= BoxSize; At += 4)
    {
        if (At == 12)
            continue;
        const auto Brand = Bytes.mid(At, 4);
        if (Brand == "heic" || Brand == "heix" || Brand == "hevc" || Brand == "hevx")
            return true;
    }
    return false;
}
class ModernHandler final : public QImageIOHandler
{
  public:
    ~ModernHandler() override
    {
        if (handle_)
            heif_image_handle_release(handle_);
        if (heif_)
            heif_context_free(heif_);
        if (avif_)
            avifDecoderDestroy(avif_);
    }
    bool canRead() const override
    {
        return parsed_ ? !size_.isEmpty() : device() && (Avif(device()) || Heif(device()));
    }
    bool supportsOption(ImageOption Option) const override
    {
        return Option == Size || Option == ImageFormat || Option == ImageTransformation || Option == Animation;
    }
    QVariant option(ImageOption Option) const override
    {
        if (Option == Animation)
            return false;
        if (Option == ImageTransformation)
            return int(TransformationNone);
        auto *Self = const_cast<ModernHandler *>(this);
        if (!Self->parse())
            return {};
        if (Option == Size)
            return size_;
        if (Option == ImageFormat)
            return int(depth_ > 8 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
        return {};
    }
    bool read(QImage *Output) override
    {
        if (!Output || !parse())
            return false;
        if (avif_)
        {
            // Four threads saturated the large-image comparison; retain spare
            // cores for navigation and filters, and avoid overhead on small files.
            const int Threads=qMin(qMax(1,QThread::idealThreadCount()/4),size_.width()*qint64(size_.height())>=1000000?4:2);
            avif_->maxThreads=Threads;
            const auto DecodeResult = avifDecoderNextImage(avif_);
            if (DecodeResult != AVIF_RESULT_OK)
            {
                qWarning() << "AVIF decode:" << avifResultToString(DecodeResult) << avif_->diag.error;
                return false;
            }
            const auto *Image = avif_->image;
            QImage Result(int(Image->width), int(Image->height),
                          depth_ > 8 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
            if (Result.isNull())
                return false;
            avifRGBImage RGB;
            avifRGBImageSetDefaults(&RGB, Image);
            RGB.format = AVIF_RGB_FORMAT_RGBA;
            RGB.depth = depth_ > 8 ? 16 : 8;
            RGB.pixels = Result.bits();
            RGB.rowBytes = uint32_t(Result.bytesPerLine());
            RGB.maxThreads = Threads;
            RGB.chromaUpsampling = AVIF_CHROMA_UPSAMPLING_BEST_QUALITY;
            // Preserve the exact high-bit conversion path. The measured 8-bit
            // SIMD conversion differs by at most two channel levels in the corpus.
            RGB.avoidLibYUV = depth_ > 8 ? AVIF_TRUE : AVIF_FALSE;
            const auto ConvertResult = avifImageYUVToRGB(Image, &RGB);
            if (ConvertResult != AVIF_RESULT_OK)
            {
                qWarning() << "AVIF RGB:" << avifResultToString(ConvertResult);
                return false;
            }
            auto Profile = Image->icc.size
                               ? QColorSpace::fromIccProfile(QByteArray(reinterpret_cast<const char *>(Image->icc.data),
                                                                        qsizetype(Image->icc.size)))
                               : ColorSpace(Image->colorPrimaries, Image->transferCharacteristics);
            if (Profile.isValid())
                Result.setColorSpace(Profile);
            if (Image->transformFlags & AVIF_TRANSFORM_CLAP)
            {
                avifCropRect Crop;
                avifDiagnostics Diagnostics;
                if (!avifCropRectConvertCleanApertureBox(&Crop, &Image->clap, Image->width, Image->height,
                                                         Image->yuvFormat, &Diagnostics))
                    return false;
                Result = Result.copy(int(Crop.x), int(Crop.y), int(Crop.width), int(Crop.height));
            }
            if (Image->transformFlags & AVIF_TRANSFORM_IROT)
                Result = Result.transformed(QTransform().rotate(-90 * Image->irot.angle));
            if (Image->transformFlags & AVIF_TRANSFORM_IMIR)
                Result = Result.flipped(Image->imir.axis == 0 ? Qt::Vertical : Qt::Horizontal);
            if (avif_->imageCount > 1)
                Result.setText("ImagePreview", "Animated AVIF: first frame only");
            Result.setText("SourceBitDepth", QString::number(depth_));
            *Output = std::move(Result);
            return true;
        }
        heif_image *Decoded = nullptr;
        auto Options = heif_decoding_options_alloc();
        if (!Options)
            return false;
        Options->convert_hdr_to_8bit = 0;
        const auto Chroma = depth_ > 8 ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA;
        const auto Error = heif_decode_image(handle_, &Decoded, heif_colorspace_RGB, Chroma, Options);
        heif_decoding_options_free(Options);
        if (Error.code != heif_error_Ok || !Decoded)
            return false;
        std::unique_ptr<heif_image, decltype(&heif_image_release)> Owner(Decoded, heif_image_release);
        const int Width = heif_image_get_width(Decoded, heif_channel_interleaved),
                  Height = heif_image_get_height(Decoded, heif_channel_interleaved);
        QImage Result(Width, Height, depth_ > 8 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
        if (Result.isNull())
            return false;
        int Stride = 0;
        const auto *Pixels = heif_image_get_plane_readonly(Decoded, heif_channel_interleaved, &Stride);
        const qsizetype RowBytes = qsizetype(Width) * (depth_ > 8 ? 8 : 4);
        if (!Pixels || Stride < RowBytes)
            return false;
        for (int Y = 0; Y < Height; ++Y)
            std::memcpy(Result.scanLine(Y), Pixels + qsizetype(Y) * Stride, RowBytes);
        if (depth_ > 8)
        {
            const int Bits = heif_image_get_bits_per_pixel_range(Decoded, heif_channel_interleaved);
            if (Bits > 8 && Bits < 16)
            {
                const quint32 Max = (1u << Bits) - 1;
                for (int Y = 0; Y < Height; ++Y)
                {
                    auto *Row = reinterpret_cast<quint16 *>(Result.scanLine(Y));
                    for (int X = 0; X < Width * 4; ++X)
                        Row[X] = quint16(qMin(quint32(Row[X]), Max) * 65535u / Max);
                }
            }
        }
        // libheif applies irot/imir/clap during decode; report no further Qt transform.
        const auto ProfileSize = heif_image_handle_get_raw_color_profile_size(handle_);
        QColorSpace Profile;
        if (ProfileSize && ProfileSize <= size_t(std::numeric_limits<int>::max()))
        {
            QByteArray Data(qsizetype(ProfileSize), Qt::Uninitialized);
            if (heif_image_handle_get_raw_color_profile(handle_, Data.data()).code == heif_error_Ok)
                Profile = QColorSpace::fromIccProfile(Data);
        }
        if (!Profile.isValid())
        {
            heif_color_profile_nclx *Nclx = nullptr;
            if (heif_image_handle_get_nclx_color_profile(handle_, &Nclx).code == heif_error_Ok && Nclx)
            {
                Profile = ColorSpace(Nclx->color_primaries, Nclx->transfer_characteristics);
                heif_nclx_color_profile_free(Nclx);
            }
        }
        if (Profile.isValid())
            Result.setColorSpace(Profile);
        Result.setText("SourceBitDepth", QString::number(depth_));
        *Output = std::move(Result);
        return true;
    }

  private:
    bool parse()
    {
        if (parsed_)
            return !size_.isEmpty();
        parsed_ = true;
        if (!device())
            return false;
        const bool IsAvif = Avif(device());
        // The document loader already owns immutable compressed bytes. Reuse
        // QBuffer storage instead of copying the whole HEIC/AVIF payload again.
        if(auto* Buffer=qobject_cast<QBuffer*>(device());Buffer&&Buffer->pos()==0){bytes_=Buffer->data();Buffer->seek(Buffer->size());}
        else bytes_ = device()->readAll();
        if (bytes_.isEmpty())
            return false;
        if (IsAvif)
        {
            avif_ = avifDecoderCreate();
            if (!avif_)
                return false;
            avif_->maxThreads = 2;
            avif_->strictFlags &= ~AVIF_STRICT_PIXI_REQUIRED;
            if (avifDecoderSetIOMemory(avif_, reinterpret_cast<const uint8_t *>(bytes_.constData()),
                                       size_t(bytes_.size())) != AVIF_RESULT_OK)
                return false;
            const auto ParseResult = avifDecoderParse(avif_);
            if (ParseResult != AVIF_RESULT_OK)
            {
                qWarning() << "AVIF parse:" << avifResultToString(ParseResult) << avif_->diag.error;
                return false;
            }
            if (avif_->image->width > uint32_t(std::numeric_limits<int>::max()) ||
                avif_->image->height > uint32_t(std::numeric_limits<int>::max()))
                return false;
            size_ = QSize(int(avif_->image->width), int(avif_->image->height));
            depth_ = avif_->image->depth;
            return true;
        }
        heif_ = heif_context_alloc();
        if (!heif_)
            return false;
        if (heif_context_read_from_memory_without_copy(heif_, bytes_.constData(), size_t(bytes_.size()), nullptr)
                .code != heif_error_Ok)
            return false;
        if (heif_context_get_primary_image_handle(heif_, &handle_).code != heif_error_Ok)
            return false;
        size_ = QSize(heif_image_handle_get_width(handle_), heif_image_handle_get_height(handle_));
        depth_ = heif_image_handle_get_luma_bits_per_pixel(handle_);
        return !size_.isEmpty();
    }
    bool parsed_ = false;
    QByteArray bytes_;
    QSize size_;
    int depth_ = 8;
    heif_context *heif_ = nullptr;
    heif_image_handle *handle_ = nullptr;
    avifDecoder *avif_ = nullptr;
};
} // namespace
class ModernImagePlugin final : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QImageIOHandlerFactoryInterface" FILE "modernImagePlugin.json")
  public:
    Capabilities capabilities(QIODevice *Device, const QByteArray &Format) const override
    {
        if (!Format.isEmpty())
            return Format == "heic" || Format == "heif" || Format == "avif" ? CanRead : Capabilities{};
        return Avif(Device) || Heif(Device) ? CanRead : Capabilities{};
    }
    QImageIOHandler *create(QIODevice *Device, const QByteArray &Format) const override
    {
        auto *Handler = new ModernHandler;
        Handler->setDevice(Device);
        Handler->setFormat(Format);
        return Handler;
    }
};

namespace {
class AvifStreamPreview
{
public:
    AvifStreamPreview()
    {
        if(!decoder_)return;
        decoder_->maxThreads=2;decoder_->imageSizeLimit=16*1024*1024;decoder_->imageDimensionLimit=16384;
        decoder_->allowIncremental=AVIF_TRUE;decoder_->ignoreExif=AVIF_TRUE;decoder_->ignoreXMP=AVIF_TRUE;
        io_.data=this;io_.persistent=AVIF_FALSE;
        io_.read=[](avifIO* Io,uint32_t Flags,uint64_t Offset,size_t Size,avifROData* Out)->avifResult {
            auto& S=*static_cast<AvifStreamPreview*>(Io->data);
            if(Flags || !S.input_)return AVIF_RESULT_IO_ERROR;
            if(Offset>uint64_t(S.input_->size()) || Size>uint64_t(S.input_->size())-Offset)return AVIF_RESULT_WAITING_ON_IO;
            // Non-persistent IO still promises validity until the next read.
            // The caller may reallocate its growing QByteArray between updates.
            S.scratch_=QByteArray(S.input_->constData()+qsizetype(Offset),qsizetype(Size));
            Out->data=reinterpret_cast<const uint8_t*>(S.scratch_.constData());Out->size=Size;
            return AVIF_RESULT_OK;
        };
        avifDecoderSetIO(decoder_,&io_);
    }
    ~AvifStreamPreview(){if(decoder_)avifDecoderDestroy(decoder_);}
    bool Update(const QByteArray& Bytes,QSize Bounds,QImage* Output)
    {
        if(!decoder_)return false;
        input_=&Bytes;
        if(!parsed_) {
            const auto Status=avifDecoderParse(decoder_);
            if(Status==AVIF_RESULT_WAITING_ON_IO)return true;
            if(Status!=AVIF_RESULT_OK)return false;
            parsed_=true;
        }
        const auto Status=avifDecoderNextImage(decoder_);
        if(Status!=AVIF_RESULT_OK && Status!=AVIF_RESULT_WAITING_ON_IO)return false;
        const auto Rows=avifDecoderDecodedRowCount(decoder_);const auto* Image=decoder_->image;
        if(Rows<=lastRows_ || !Image || Rows>Image->height || !Image->width || !Image->height)return true;
        avifImage Available=*Image;Available.height=Rows;
        QImage Pixels(int(Image->width),int(Rows),QImage::Format_RGBA8888);if(Pixels.isNull())return false;
        avifRGBImage Rgb;avifRGBImageSetDefaults(&Rgb,&Available);Rgb.depth=8;Rgb.format=AVIF_RGB_FORMAT_RGBA;
        Rgb.pixels=Pixels.bits();Rgb.rowBytes=uint32_t(Pixels.bytesPerLine());Rgb.maxThreads=2;
        if(avifImageYUVToRGB(&Available,&Rgb)!=AVIF_RESULT_OK)return false;
        const auto Size=QSize(int(Image->width),int(Image->height)).scaled(Bounds,Qt::KeepAspectRatio);
        QImage Result(Size,QImage::Format_RGBA8888);if(Result.isNull())return false;Result.fill(Qt::transparent);
        {QPainter Painter(&Result);Painter.drawImage(QRect(0,0,Size.width(),qMax(1,qRound(double(Rows)*Size.height()/Image->height))),Pixels);}
        auto Profile=Image->icc.size?QColorSpace::fromIccProfile(QByteArray(reinterpret_cast<const char*>(Image->icc.data),qsizetype(Image->icc.size))):ColorSpace(Image->colorPrimaries,Image->transferCharacteristics);
        if(Profile.isValid())Result.setColorSpace(Profile);
        if(Image->transformFlags&AVIF_TRANSFORM_IROT)Result=Result.transformed(QTransform().rotate(-90*Image->irot.angle));
        if(Image->transformFlags&AVIF_TRANSFORM_IMIR)Result=Result.flipped(Image->imir.axis==0?Qt::Vertical:Qt::Horizontal);
        lastRows_=Rows;
        Result.setText("PreviewRows",QString::number(Rows));*Output=std::move(Result);return true;
    }
private:
    avifIO io_{};
    avifDecoder* decoder_=avifDecoderCreate();
    const QByteArray* input_=nullptr;
    QByteArray scratch_;
    uint32_t lastRows_=0;
    bool parsed_=false;
};
struct StreamingPreview
{
    std::unique_ptr<AvifStreamPreview> avif_;
    QSize bounds_;
    QImage image_;
    png_structp png_ = nullptr;
    png_infop info_ = nullptr;
    std::unique_ptr<hc::document::JpegStreamPreview> jpeg_;
    WebPIDecoder* webp_ = nullptr;
    int width_ = 0, height_ = 0, nextRow_ = 0, rows_ = 0;
    // Premultiplied sums of the output row being filled and of the current source row.
    std::vector<quint64> area_, line_;
    bool largePng_ = false, pngComplete_ = false;
    QIODevice* pixelSink_ = nullptr;
    ~StreamingPreview() {
        if (png_) png_destroy_read_struct(&png_, &info_, nullptr);
        if (webp_) WebPIDelete(webp_);
    }
    bool allocate(int Width, int Height) {
        if (Width <= 0 || Height <= 0) return false;
        if (largePng_) {
            if (Width > 1024 * 1024 || Height > 1024 * 1024) return false;
        } else if (Width > 16384 || Height > 16384 || qint64(Width)*Height > 16*1024*1024) return false;
        width_=Width; height_=Height;
        QSize Size(Width,Height);
        if(Size.width()>bounds_.width() || Size.height()>bounds_.height())Size.scale(bounds_,Qt::KeepAspectRatio);
        image_=QImage(Size.expandedTo(QSize(1,1)),QImage::Format_RGBA8888);
        if(image_.isNull())return false;
        image_.fill(Qt::transparent);
        return true;
    }
    // Each output pixel is the area average of the source pixels it covers. Keeping one source pixel
    // and dropping the rest loses thin lines, and no later display filter can bring them back.
    void acceptRow(int Y,const uchar* Pixels) {
        rows_=Y+1;
        const int Width=image_.width(),Height=image_.height();
        if(nextRow_>=Height)return;
        if(Width==width_ && Height==height_) {
            std::memcpy(image_.scanLine(nextRow_++),Pixels,size_t(Width)*4);
            return;
        }
        // One source pixel spans Width units and one output pixel spans width_ units, so weights are exact integers.
        area_.resize(size_t(Width)*4);
        line_.assign(size_t(Width)*4,0);
        for(int X=0;X<Width;++X) {
            const qint64 Begin=qint64(X)*width_,End=Begin+width_;
            const int First=int(Begin/Width),Last=int((End-1)/Width);
            auto* Sum=line_.data()+size_t(X)*4;
            const auto Add=[&](int Source,quint64 Weight) {
                const auto* P=Pixels+qsizetype(Source)*4;
                const quint64 Alpha=Weight*P[3];
                Sum[0]+=Alpha*P[0];Sum[1]+=Alpha*P[1];Sum[2]+=Alpha*P[2];Sum[3]+=Alpha;
            };
            if(First==Last){Add(First,quint64(width_));continue;}
            Add(First,quint64(qint64(First+1)*Width-Begin));
            for(int Source=First+1;Source<Last;++Source)Add(Source,quint64(Width));
            Add(Last,quint64(End-qint64(Last)*Width));
        }
        qint64 Begin=qint64(Y)*Height;
        const qint64 End=Begin+Height;
        while(Begin<End && nextRow_<Height) {
            const qint64 RowEnd=qint64(nextRow_+1)*height_;
            const auto Weight=quint64(std::min(End,RowEnd)-Begin);
            for(size_t I=0;I<area_.size();++I)area_[I]+=Weight*line_[I];
            Begin=std::min(End,RowEnd);
            if(Begin<RowEnd)break;
            const auto Total=quint64(width_)*quint64(height_);
            auto* Out=image_.scanLine(nextRow_++);
            for(int X=0;X<Width;++X) {
                auto* Sum=area_.data()+size_t(X)*4;
                const auto Alpha=Sum[3];
                for(int C=0;C<3;++C)Out[4*X+C]=Alpha?uchar((Sum[C]+Alpha/2)/Alpha):0;
                Out[4*X+3]=uchar((Alpha+Total/2)/Total);
            }
            std::fill(area_.begin(),area_.end(),0);
        }
    }
    static void header(png_structp Reader,png_infop Info) {
        auto& S=*static_cast<StreamingPreview*>(png_get_progressive_ptr(Reader));
        const int Type=png_get_color_type(Reader,Info);
        if(png_get_interlace_type(Reader,Info)!=PNG_INTERLACE_NONE ||
            !S.allocate(png_get_image_width(Reader,Info),png_get_image_height(Reader,Info)))
            png_error(Reader,"unsupported preview dimensions or interlace");
        if (png_get_bit_depth(Reader, Info) == 16) {
            if (S.pixelSink_) png_error(Reader,"native depth required for backing");
            png_set_strip_16(Reader);
        }
        if(Type==PNG_COLOR_TYPE_PALETTE)png_set_palette_to_rgb(Reader);
        if(Type==PNG_COLOR_TYPE_GRAY && png_get_bit_depth(Reader,Info)<8)png_set_expand_gray_1_2_4_to_8(Reader);
        if(Type==PNG_COLOR_TYPE_GRAY || Type==PNG_COLOR_TYPE_GRAY_ALPHA)png_set_gray_to_rgb(Reader);
        if(png_get_valid(Reader,Info,PNG_INFO_tRNS))png_set_tRNS_to_alpha(Reader);
        else if(!(Type & PNG_COLOR_MASK_ALPHA))png_set_add_alpha(Reader,255,PNG_FILLER_AFTER);
        png_read_update_info(Reader,Info);
        if(png_get_rowbytes(Reader,Info)!=png_size_t(S.width_)*4)png_error(Reader,"unexpected row format");
        if (S.largePng_) {
            png_charp Name = nullptr;
            int Compression = 0;
            png_bytep Data = nullptr;
            png_uint_32 Length = 0;
            int Intent = 0;
            if (png_get_iCCP(Reader, Info, &Name, &Compression, &Data, &Length))
                S.image_.setColorSpace(QColorSpace::fromIccProfile(
                    QByteArray::fromRawData(reinterpret_cast<const char*>(Data), Length)));
            else if (png_get_sRGB(Reader, Info, &Intent)) S.image_.setColorSpace(QColorSpace::SRgb);
        }
    }
    static void row(png_structp Reader,png_bytep Pixels,png_uint_32 Y,int) {
        if (!Pixels) return;
        auto& State = *static_cast<StreamingPreview*>(png_get_progressive_ptr(Reader));
        if (State.pixelSink_ && State.pixelSink_->write(reinterpret_cast<const char*>(Pixels), qint64(State.width_) * 4)
            != qint64(State.width_) * 4)
            png_error(Reader,"cannot write raster backing");
        State.acceptRow(int(Y), Pixels);
    }
    static void end(png_structp Reader, png_infop) {
        static_cast<StreamingPreview*>(png_get_progressive_ptr(Reader))->pngComplete_ = true;
    }
};
}
extern "C" Q_DECL_EXPORT void* HC_CreateStreamPreview(int Format,const QSize* Bounds)
{
    auto S=std::make_unique<StreamingPreview>();
    S->bounds_=Bounds->boundedTo(QSize(4096,4096));
    if(Format==3)S->avif_=std::make_unique<AvifStreamPreview>();
    else if(Format==2)S->jpeg_=std::make_unique<hc::document::JpegStreamPreview>();
    else if(Format==0) {
        S->png_=png_create_read_struct(PNG_LIBPNG_VER_STRING,nullptr,nullptr,nullptr);
        if(!S->png_)return nullptr;
        S->info_=png_create_info_struct(S->png_);
        if(!S->info_)return nullptr;
        png_set_progressive_read_fn(S->png_,S.get(),StreamingPreview::header,StreamingPreview::row,StreamingPreview::end);
    } else {
        S->webp_=WebPINewRGB(MODE_RGBA,nullptr,0,0);
        if(!S->webp_)return nullptr;
    }
    return S.release();
}
extern "C" Q_DECL_EXPORT void HC_DestroyStreamPreview(void* State){delete static_cast<StreamingPreview*>(State);}
extern "C" Q_DECL_EXPORT bool HC_AppendStreamPreview(void* State,const QByteArray* Bytes,qsizetype Offset,QImage* Output)
{
    auto& S=*static_cast<StreamingPreview*>(State);
    if(S.avif_)return S.avif_->Update(*Bytes,S.bounds_,Output);
    const auto* Data=reinterpret_cast<const uchar*>(Bytes->constData()+Offset);
    const auto Count=Bytes->size()-Offset;
    if(S.jpeg_)return S.jpeg_->Append(Data,Count,S.bounds_,*Output);
    const int Before=S.nextRow_;
    if(S.png_) {
        if(setjmp(png_jmpbuf(S.png_)))return false;
        png_process_data(S.png_,S.info_,const_cast<png_bytep>(Data),size_t(Count));
    } else {
        if(S.image_.isNull()) {
            int Width=0,Height=0;
            if(!WebPGetInfo(Data,size_t(Count),&Width,&Height) || !S.allocate(Width,Height))return false;
        }
        const auto Status=WebPIAppend(S.webp_,Data,size_t(Count));
        if(Status!=VP8_STATUS_SUSPENDED && Status!=VP8_STATUS_OK)return false;
        int Rows=0,Stride=0;
        const auto* Pixels=WebPIDecGetRGB(S.webp_,&Rows,nullptr,nullptr,&Stride);
        if(Pixels && Stride>=S.width_*4 && Rows<=S.height_)
            for(int Y=S.rows_;Y<Rows;++Y)S.acceptRow(Y,Pixels+qsizetype(Y)*Stride);
    }
    if(S.nextRow_>Before) {
        *Output=S.image_;
        Output->setText("PreviewRows",QString::number(S.rows_));
    }
    return true;
}

// Internal preview ABI. The caller treats every pixel as provisional; these
// entry points never change QImageReader's complete-input success contract.
extern "C" Q_DECL_EXPORT bool HC_ReadWebpPreview(const QByteArray* Bytes,QImage* Output)
{
    if(!Bytes || !Output)return false;
    const auto* Data=reinterpret_cast<const uint8_t*>(Bytes->constData());
    int Width=0,Height=0;
    if(!WebPGetInfo(Data,size_t(Bytes->size()),&Width,&Height) || Width<=0 || Height<=0
        || Width>16384 || Height>16384 || qint64(Width)*Height>16*1024*1024)return false;
    auto* Decoder=WebPINewRGB(MODE_RGBA,nullptr,0,0);if(!Decoder)return false;
    const std::unique_ptr<WebPIDecoder,decltype(&WebPIDelete)> Owner(Decoder,WebPIDelete);
    const auto Status=WebPIAppend(Decoder,Data,size_t(Bytes->size()));
    if(Status!=VP8_STATUS_OK && Status!=VP8_STATUS_SUSPENDED)return false;
    int Rows=0,Stride=0;const auto* Pixels=WebPIDecGetRGB(Decoder,&Rows,&Width,&Height,&Stride);
    if(!Pixels || Rows<=0 || Rows>Height || Stride<Width*4)return false;
    const auto Size=QSize(Width,Height).scaled(1024,1024,Qt::KeepAspectRatio);
    QImage Result(Size,QImage::Format_RGBA8888);if(Result.isNull())return false;Result.fill(Qt::transparent);
    const QImage Available(Pixels,Width,Rows,Stride,QImage::Format_RGBA8888);
    {QPainter Painter(&Result);Painter.drawImage(QRect(0,0,Size.width(),qMax(1,qRound(double(Rows)*Size.height()/Height))),Available);}
    Result.setText("PreviewRows",QString::number(Rows));*Output=std::move(Result);return true;
}
extern "C" Q_DECL_EXPORT bool HC_ReadAvifPreview(const QByteArray* Bytes,QImage* Output)
{
    AvifStreamPreview Preview;
    return Bytes && Output && Preview.Update(*Bytes,QSize(1024,1024),Output) && !Output->isNull();
}

#include "modernImagePlugin.moc"

static bool readPngScaled(const QByteArray* Bytes,const QSize* Bounds,QImage* Output,QIODevice* PixelSink)
{
    if (!Bytes || !Bounds || !Output || Bounds->isEmpty()) return false;
    auto State = std::unique_ptr<StreamingPreview>(static_cast<StreamingPreview*>(HC_CreateStreamPreview(0, Bounds)));
    if (!State) return false;
    State->largePng_ = true;
    State->pixelSink_ = PixelSink;
    if (!HC_AppendStreamPreview(State.get(), Bytes, 0, Output) || !State->pngComplete_ ||
        State->nextRow_ != State->image_.height()) {
        *Output = {};
        return false;
    }
    return true;
}

extern "C" Q_DECL_EXPORT bool HC_ReadPngScaled(const QByteArray* Bytes,const QSize* Bounds,QImage* Output)
{
    return readPngScaled(Bytes, Bounds, Output, nullptr);
}

extern "C" Q_DECL_EXPORT bool HC_ReadPngRows(const QByteArray* Bytes,QIODevice* Output,QColorSpace* ColorSpace)
{
    if (!Output || !ColorSpace) return false;
    const QSize Bounds(1, 1);
    QImage Metadata;
    if (!readPngScaled(Bytes, &Bounds, &Metadata, Output)) return false;
    *ColorSpace = Metadata.colorSpace();
    return true;
}
