#include "render.hpp"

/// 외부 라이브러리
#include <fpdfview.h>
#include <fpdf_text.h>

/// 플랫폼/프레임워크 헤더파일
#include <QImageReader>
#include <QPainter>
#include <QColorSpace>
#include <QScopeGuard>
#include <QBuffer>
#include <cmath>

namespace hc::remote::peer::view
{
namespace
{
bool SizeAllowed(QSize Size)
{
    return Size.width() > 0 && Size.height() > 0 && Size.width() <= 32768 && Size.height() <= 32768
        && qint64(Size.width()) * Size.height() <= 32LL * 1024 * 1024;
}

bool Photo(Packet& Data, QByteArray& Source)
{
    QBuffer Buffer(&Source);
    if (!Buffer.open(QIODevice::ReadOnly)) return false;
    QImageReader Reader(&Buffer);
    Reader.setAutoTransform(true);
    QImageReader::setAllocationLimit(128);
    if (!SizeAllowed(Reader.size())) return false;
    auto Image = Reader.read();
    if (!SizeAllowed(Image.size())) return false;
    Data.originalWidth_ = Image.width();
    Data.originalHeight_ = Image.height();
    Data.pages_ = 1;
    if (Image.colorSpace().isValid()) Image.convertToColorSpace(QColorSpace::SRgb);
    if (Image.isNull()) return false;
    if (Data.width_ == 0) return true;
    QImage Output(reinterpret_cast<uchar*>(Data.pixels_), Data.cropWidth_, Data.cropHeight_, QImage::Format_RGBA8888);
    Output.fill(Qt::transparent);
    if (Data.width_ == Image.width() && Data.height_ == Image.height()) {
        auto Original = Image.copy(Data.x_, Data.y_, Data.cropWidth_, Data.cropHeight_).convertToFormat(QImage::Format_RGBA8888);
        if (Original.size() != Output.size()) return false;
        memcpy(Data.pixels_, Original.constBits(), Output.sizeInBytes());
        return true;
    }
    QPainter Painter(&Output);
    Painter.setRenderHint(QPainter::SmoothPixmapTransform);
    Painter.drawImage(QRect(-Data.x_, -Data.y_, Data.width_, Data.height_), Image);
    return Painter.end();
}

bool Pdf(Packet& Data, const QByteArray& Source)
{
    FPDF_InitLibrary();
    const auto End = qScopeGuard([] { FPDF_DestroyLibrary(); });
    auto Doc = FPDF_LoadMemDocument64(Source.constData(), Source.size(), nullptr);
    if (!Doc) return false;
    const auto Close = qScopeGuard([&] { FPDF_CloseDocument(Doc); });
    Data.pages_ = FPDF_GetPageCount(Doc);
    if (Data.pages_ > 10000 || Data.page_ < 0 || Data.page_ >= Data.pages_) return false;
    auto Page = FPDF_LoadPage(Doc, Data.page_);
    if (!Page) return false;
    const auto Release = qScopeGuard([&] { FPDF_ClosePage(Page); });
    auto W = FPDF_GetPageWidthF(Page), H = FPDF_GetPageHeightF(Page);
    if (!(W > 0 && W <= 16384 && H > 0 && H <= 16384)) return false;
    Data.originalWidth_ = int(std::ceil(W));
    Data.originalHeight_ = int(std::ceil(H));
    if (!Data.width_) {
        auto Text = FPDFText_LoadPage(Page);
        if (!Text) return true;
        const auto FreeText = qScopeGuard([&] { FPDFText_ClosePage(Text); });
        const auto Count = FPDFText_CountChars(Text);
        if (Count < 0 || Count > MaxGlyphs) return false;
        // Coordinates are thousandths of a page point, in top-left view order.
        for (int I = 0; I < Count; ++I) {
            auto& G = Data.glyphs_[Data.count_++];
            G.scalar_ = FPDFText_GetUnicode(Text, I);
            double L{}, R{}, B{}, T{};
            if (!FPDFText_GetCharBox(Text, I, &L, &R, &B, &T)) continue;
            if (!FPDF_PageToDevice(Page, 0, 0, Data.originalWidth_ * 1000, Data.originalHeight_ * 1000, 0, L, T, &G.left_, &G.top_)
                || !FPDF_PageToDevice(Page, 0, 0, Data.originalWidth_ * 1000, Data.originalHeight_ * 1000, 0, R, B, &G.right_, &G.bottom_)) return false;
        }
        return true;
    }
    auto Bitmap = FPDFBitmap_CreateEx(Data.cropWidth_, Data.cropHeight_, FPDFBitmap_BGRA, Data.pixels_, Data.cropWidth_ * 4);
    if (!Bitmap) return false;
    const auto FreeBitmap = qScopeGuard([&] { FPDFBitmap_Destroy(Bitmap); });
    FPDFBitmap_FillRect(Bitmap, 0, 0, Data.cropWidth_, Data.cropHeight_, 0xffffffff);
    FPDF_RenderPageBitmap(Bitmap, Page, -Data.x_, -Data.y_, Data.width_, Data.height_, 0, FPDF_ANNOT | FPDF_REVERSE_BYTE_ORDER);
    return true;
}
}

int Render(HANDLE Mapping, HANDLE ReadOnly)
{
    auto Data = static_cast<Packet*>(MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Packet)));
    if (!Data) return 11;
    const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
    LARGE_INTEGER Size{};
    if (!GetFileSizeEx(ReadOnly, &Size) || Size.QuadPart < 1 || Size.QuadPart > 96LL * 1024 * 1024
        || Data->cropWidth_ < 0 || Data->cropWidth_ > Edge || Data->cropHeight_ < 0 || Data->cropHeight_ > Edge) return 12;
    QByteArray Source(Size.QuadPart, Qt::Uninitialized);
    DWORD Got{};
    if (!ReadFile(ReadOnly, Source.data(), DWORD(Source.size()), &Got, nullptr) || Got != Source.size()) return 13;
    return (Data->pdf_ ? Pdf(*Data, Source) : Photo(*Data, Source)) ? 0 : 1;
}
}
