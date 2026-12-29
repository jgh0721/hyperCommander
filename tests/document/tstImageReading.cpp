#define NOMINMAX
#include <QtTest>
#include <QScrollArea>
#include <QBuffer>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include "commonLibs/document/documentFormatSupport.hpp"
#include <QTemporaryDir>
#include <QToolBar>
#include <QPainter>
#include <QPdfWriter>
#include <QToolButton>
#include <QToolTip>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>
#include <QScreen>
#include <io.h>
#include <iostream>
#include <QScrollBar>
#include <QImageReader>
#include <QImageWriter>
#include <QRandomGenerator>
#include <jxl/encode.h>
#include <QDataStream>
#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QLocalSocket>
#include <QtEndian>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <QKeySequence>
#include <memory>
#include <QScopeGuard>
#include <QLineEdit>
#include <QMessageBox>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <algorithm>
#include "pluginHost/approvedWcxBackend.hpp"
#include "pluginHost/archiveCodec.hpp"
#include "pluginHost/imageArchiveBroker.hpp"
#include "pluginHost/nestedBookFront.hpp"
#include "commonLibs/document/imageVolume.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "image/QImageView.h"
#include "pdf/QPDFView.h"
#include <QtCore/private/qzipwriter_p.h>
#include "UniqueLibs/document/imageBook.hpp"
#include "UniqueLibs/document/imageZipRecovery.hpp"
#include "UniqueLibs/document/imagePartialDecoder.hpp"
#include "UniqueLibs/document/loadingImageFrame.hpp"
#include "UniqueLibs/document/imageReadingView.hpp"
#include "UniqueLibs/document/imageQualityPanel.hpp"
#include "UniqueLibs/document/imageWatermark.hpp"
#include "UniqueLibs/document/imageWatermarkController.hpp"
#include "UniqueLibs/document/imageExport.hpp"
#include "UniqueLibs/document/imageExportDialog.hpp"
#include "UniqueLibs/document/imageUpscaler.hpp"
#include <QCheckBox>
#include <QLockFile>
#include "UniqueLibs/document/imageReadingNavigator.hpp"
#include "UniqueLibs/document/imageFullscreen.hpp"
#include "UniqueLibs/document/epubProcessView.hpp"
#include "commonLibs/document/epub/epubTemplate.hpp"
#include "UniqueLibs/document/imageFramePlayer.hpp"
#include "core/AppSettings.h"
#include "UniqueLibs/settings/appSettings.hpp"
#include <QTabWidget>
#include <QScopeGuard>
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "documentTabsProbe.hpp"
#include "UniqueLibs/document/imageResampler.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "UniqueLibs/document/imageDecodeCache.hpp"
#include <QSemaphore>
#include "UniqueLibs/document/documentStorageAdapter.hpp"
using namespace hc::document;
namespace
{
namespace toon
{
struct ToonStrip { int left_, bottomOffset_, width_, height_; const char *packed_; };
#include "UniqueLibs/document/imageWatermarkToon.inl"
// 옅은 흰 띠와 그 위의 검은 글자를 정한 만큼 옮기고 크기를 바꿔 찍는다. 찍힌 자리를 돌려준다.
QRect Stamp(QImage& Page, int Layout, QPointF Shift, double Size)
{
    constexpr int Fine = 8;
    const auto& Strip = ToonStrips[Layout];
    const auto Raw = qUncompress(QByteArray::fromBase64(QByteArray(Strip.packed_)));
    const double Unit = Page.width() / 700.;
    const auto Ink = QImage(reinterpret_cast<const uchar*>(Raw.constData()), Strip.width_, Strip.height_, Strip.width_, QImage::Format_Grayscale8)
                         .scaled(qRound(Strip.width_ * Unit * Size * Fine), qRound(Strip.height_ * Unit * Size * Fine), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .convertToFormat(QImage::Format_Grayscale8);
    const QPoint From(qRound((Strip.left_ + Shift.x()) * Unit * Fine), qRound((Page.height() + (Shift.y() - Strip.bottomOffset_) * Unit) * Fine));
    const auto Area = QRect(QPoint((From.x() + Fine - 1) / Fine, (From.y() + Fine - 1) / Fine),
                            QPoint((From.x() + Ink.width()) / Fine - 1, (From.y() + Ink.height()) / Fine - 1)).intersected(Page.rect());
    for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
        for (int X = Area.left(); X <= Area.right(); ++X) {
            int Sum = 0;
            for (int V = 0; V < Fine; ++V)
                for (int U = 0; U < Fine; ++U) Sum += Ink.constScanLine(Y * Fine + V - From.y())[X * Fine + U - From.x()];
            const double Mask = double(Sum) / (Fine * Fine), Veil = 33 * (77 - Mask) / 77;
            const auto Mix = [&](int C) { return qRound(C * (255 - Mask - Veil) / 255 + Veil); };
            const auto C = Page.pixel(X, Y);
            Page.setPixel(X, Y, qRgb(Mix(qRed(C)), Mix(qGreen(C)), Mix(qBlue(C))));
        }
    return Area;
}
double Error(const QImage& A, const QImage& B, QRect Area)
{
    double Sum = 0;
    for (int Y = Area.top() + 2; Y < Area.bottom() - 1; ++Y)
        for (int X = Area.left() + 2; X < Area.right() - 1; ++X) Sum += std::pow(qGreen(A.pixel(X, Y)) - qGreen(B.pixel(X, Y)), 2);
    return std::sqrt(Sum / (double(Area.width()) * Area.height()));
}
// 띠의 가장자리와 그 바로 바깥에서 가장 크게 다른 값
int Rim(const QImage& A, const QImage& B, QRect Area)
{
    int Most = 0;
    for (int Y = Area.top() - 1; Y <= Area.bottom() + 1; ++Y)
        for (int X = Area.left() - 1; X <= Area.right() + 1; ++X)
            if (!Area.adjusted(1, 1, -1, -1).contains(X, Y)) Most = std::max(Most, std::abs(qGreen(A.pixel(X, Y)) - qGreen(B.pixel(X, Y))));
    return Most;
}
}
namespace plates
{
#include "UniqueLibs/document/imageWatermarkLogos.inl"
// 표에는 그림이 없다. 덮을 모양 안을 가장 가까운 점의 색으로 칠한 로고를 지어 쓴다.
QImage Emblem(const LogoData& Data)
{
    const auto Raw = qUncompress(QByteArray::fromBase64(Data.probes_)), Bits = qUncompress(QByteArray::fromBase64(Data.hole_));
    struct Dot { int x_, y_; QRgb color_; };
    std::vector<Dot> Dots;
    for (qsizetype I = 0; I+6 <= Raw.size(); I += 6) {
        const auto* P = reinterpret_cast<const uchar*>(Raw.constData())+I;
        const int U = qint8(P[4]), V = 2*qint8(P[5]);
        const int Light = (std::max(std::abs(U),V)+std::min(255-std::abs(U),255+V))/2;
        const auto Byte = [](int Value) { return std::clamp(Value,0,255); };
        Dots.push_back({P[0]|P[1]<<8,P[2]|P[3]<<8,qRgb(Byte(Light+U),Byte(Light-U),Byte(Light-V))});
    }
    QImage Image(Data.width_,Data.height_,QImage::Format_ARGB32);
    Image.fill(0);
    for (int Y = 0; Y < Data.height_; ++Y)
        for (int X = 0; X < Data.width_; ++X) {
            if (!(Bits[Y*((Data.width_+7)/8)+X/8] & (0x80 >> X%8))) continue;
            const auto Far = [&](const Dot& D) { return (D.x_-X)*(D.x_-X)+(D.y_-Y)*(D.y_-Y); };
            Image.setPixel(X,Y,std::min_element(Dots.begin(),Dots.end(),[&](const Dot& A, const Dot& B) { return Far(A) < Far(B); })->color_);
        }
    return Image;
}
}
// Decoder-level fixture: the archive engine has already yielded decoded bytes,
// then reports damage or an authority failure. This contract is format-neutral.
namespace st=hc::storage;namespace plug=hc::plugins;
class InterruptedArchive final : public plug::IArchiveBackend {
public:
    QByteArray bytes_;st::ErrorCategory failure_=st::ErrorCategory::Unavailable;
    st::Result<std::unique_ptr<plug::IArchiveListing>> Enumerate(std::string,bool,st::OperationContext) override{return st::Error{st::ErrorCategory::Unsupported,"unused"};}
    st::Result<st::Unit> Extract(std::string,plug::ArchiveHeader,std::string,st::OperationContext) override{return st::Error{st::ErrorCategory::Unsupported,"unused"};}
    st::Result<st::Unit> Update(plug::ArchiveUpdate,st::OperationContext) override{return st::Error{st::ErrorCategory::Unsupported,"unused"};}
    st::Result<std::unique_ptr<plug::IArchiveReadSession>> OpenReadSession(std::string,std::vector<std::uint32_t>,st::OperationContext) override {
        struct Stream final:plug::IArchiveReadSession {
            QByteArray bytes_;st::ErrorCategory failure_;bool sent_=false;
            st::Result<st::ReadChunk> Read(std::uint32_t,std::size_t,st::OperationContext) override {
                if(sent_)return st::Error{failure_,"archive-interrupted"};sent_=true;
                const auto* First=reinterpret_cast<const std::byte*>(bytes_.constData());return st::ReadChunk{std::vector<std::byte>(First,First+bytes_.size()),false};
            }
        };
        auto Result=std::make_unique<Stream>();Result->bytes_=bytes_;Result->failure_=failure_;return std::unique_ptr<plug::IArchiveReadSession>(std::move(Result));
    }
};
// Serves given members from memory, counts the calls and can hold one member back.
class MemoryArchive final : public plug::IArchiveBackend {
public:
    QHash<std::uint32_t, QByteArray> members_;
    std::atomic_int sessions_ = 0, reads_ = 0;
    // Bytes of this member after the first released_ ones wait. -1 holds nothing back.
    std::atomic_int held_ = -1, released_ = 0;
    // The first sessions, by number, whose reads report that their time is over.
    std::atomic_int endedSessions_ = 0;
    // The member that does not arrive in time.
    std::atomic_int late_ = -1;
    st::Result<std::unique_ptr<plug::IArchiveListing>> Enumerate(std::string, bool, st::OperationContext) override { return st::Error{st::ErrorCategory::Unsupported, "unused"}; }
    st::Result<st::Unit> Extract(std::string, plug::ArchiveHeader, std::string, st::OperationContext) override { return st::Error{st::ErrorCategory::Unsupported, "unused"}; }
    st::Result<st::Unit> Update(plug::ArchiveUpdate, st::OperationContext) override { return st::Error{st::ErrorCategory::Unsupported, "unused"}; }
    st::Result<std::unique_ptr<plug::IArchiveReadSession>> OpenReadSession(std::string, std::vector<std::uint32_t>, st::OperationContext) override {
        struct Stream final : plug::IArchiveReadSession {
            MemoryArchive* owner_ = nullptr;
            std::uint32_t ordinal_ = 0;
            qsizetype offset_ = 0;
            int number_ = 0;
            st::Result<st::ReadChunk> Read(std::uint32_t Ordinal, std::size_t Count, st::OperationContext Context) override {
                ++owner_->reads_;
                if (number_ <= owner_->endedSessions_ || owner_->late_ == int(Ordinal)) return st::Error{st::ErrorCategory::Unavailable, "deadline-exceeded", {}, {}, true, "retry"};
                if (Ordinal != ordinal_) { ordinal_ = Ordinal; offset_ = 0; }
                const auto& Bytes = owner_->members_[Ordinal];
                // Pieces and pauses give the incremental decoder a chance to publish.
                auto Size = qMin(qsizetype(Count), qMin(Bytes.size() - offset_, qsizetype(256 * 1024)));
                while (owner_->held_ == int(Ordinal) && offset_ + Size > owner_->released_) {
                    if (auto Stop = Context.Check({"memory-archive"})) return *Stop;
                    QThread::msleep(2);
                }
                if (owner_->held_ == int(Ordinal)) QThread::msleep(10);
                const auto* First = reinterpret_cast<const std::byte*>(Bytes.constData()) + offset_;
                offset_ += Size;
                return st::ReadChunk{std::vector<std::byte>(First, First + Size), offset_ == Bytes.size()};
            }
        };
        auto Result = std::make_unique<Stream>();
        Result->owner_ = this;
        Result->number_ = ++sessions_;
        return std::unique_ptr<plug::IArchiveReadSession>(std::move(Result));
    }
};
QImage Picture(QColor Color = Qt::red, QSize Size = {80, 120})
{
    QImage I(Size, QImage::Format_RGBA8888);
    I.fill(Color);
    return I;
}
#include "UniqueLibs/document/imageWatermarkSites.inl"
watermark::Mark ReaderMark(bool Opaque)
{
    watermark::Mark Mark;
    Mark.page_ = {480, 640};
    Mark.id_ = Opaque ? "opaque" : "letters";
    Mark.pattern_ = Picture(Qt::transparent, {174, 78});
    Mark.center_ = {99, 47};
    Mark.kind_ = Opaque ? watermark::Mark::Kind::Opaque : watermark::Mark::Kind::Translucent;
    QPainter Painter(&Mark.pattern_);
    Painter.setRenderHint(QPainter::Antialiasing);
    for (int I = 0; I < 8; ++I)
    {
        const int X = 12 + I * 19;
        QPolygon Line{{X, 48}, {X + 6, 25 + I % 3}, {X + 13, 49}, {X + 5, 41}};
        if (Opaque)
        {
            Painter.setPen(QPen(Qt::white, 9));
            Painter.drawPolyline(Line);
        }
        Painter.setPen(QPen(QColor(32, 32, 32, Opaque ? 255 : 146), 4));
        if (!Opaque && I % 3 == 1) Painter.drawEllipse(QRect(X, 25, 14, 24));
        else if (!Opaque && I % 3 == 2)
        {
            Painter.drawArc(QRect(X, 25, 14, 24), 40 * 16, 270 * 16);
            Painter.drawLine(X + 2, 37, X + 12, 37);
        }
        else Painter.drawPolyline(Line);
    }
    Painter.end();
    Mark.mask_ = Mark.pattern_.convertToFormat(QImage::Format_Alpha8);
    Mark.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
    Mark.hole_ = Mark.mask_;
    return Mark;
}
QImage ReaderPage(int Page, const watermark::Mark &Mark, bool Logo = true)
{
    auto Image = Picture(Page == 5 || Page == 9 ? Qt::black : Qt::white, Mark.page_);
    QPainter Painter(&Image);
    Painter.setPen(QPen(Qt::gray, 3));
    Painter.drawLine(14, 92 + Page * 17, 440, 520 - Page * 11);
    Painter.drawEllipse(QRect(200 + Page * 5, 50 + Page * 6, 93, 146));
    if (Mark.kind_ == watermark::Mark::Kind::Opaque)
        for (int Y = 0; Y < 85; Y += 6)
            for (int X = 0; X < 200; X += 6) Painter.fillRect(X, Y, 2, 2, Qt::black);
    if (Logo) Painter.drawImage(12, 8, Mark.pattern_);
    Painter.end();
    return Image;
}
// 다섯 장에 한 번은 오른쪽 위에 색 글줄이 더 찍힌 책. 그림은 가끔 글줄을 지나간다.
QImage RarePage(int Page, const watermark::Mark &Mark, bool Line = true)
{
    auto Image = Picture(Qt::white, Mark.page_);
    QPainter Painter(&Image);
    Painter.setPen(QPen(QColor(70, 70, 70), 3));
    Painter.drawLine(14, 150 + Page * 7, 440, 560 - Page * 5);
    Painter.drawEllipse(QRect(120 + Page * 37 % 200, 140 + Page * 53 % 260, 93, 146));
    if (Page % 3 == 1)
        for (int I = 0; I < 9; ++I) Painter.drawLine(230 + I * 26 + Page % 20, 6, 200 + I * 26 + Page % 23, 110);
    Painter.drawImage(12, 8, Mark.pattern_);
    if (Line && Page % 5 == 2)
    {
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(QPen(QColor(90, 120, 118), 2));
        for (int I = 0; I < 11; ++I)
        {
            const int X = 250 + I * 17, Y = 40;
            switch (I % 4)
            {
            case 0: Painter.drawLine(X, Y, X, Y + 16); Painter.drawLine(X, Y + 8, X + 11, Y + 8); break;
            case 1: Painter.drawEllipse(X, Y + 2, 12, 13); break;
            case 2: Painter.drawLine(X, Y, X + 11, Y + 16); Painter.drawLine(X + 11, Y, X, Y + 16); break;
            default: Painter.drawRect(X, Y + 3, 11, 12); Painter.drawLine(X + 5, Y, X + 5, Y + 16);
            }
        }
    }
    return Image;
}
bool StoreReaderMark(const QString &Path, const watermark::Mark &Mark)
{
    return watermark::Write(Path, {}, {{"version", 1}, {"marks", QJsonArray{Mark.Encode()}}}, true);
}
// 표식이 있던 자리의 밝기가 깨끗한 그림과 얼마나 다른가
double MarkError(const QImage &Image, const QImage &Clean, const QRect &Area)
{
    double Sum = 0;
    for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
        for (int X = Area.left(); X <= Area.right(); ++X) Sum += std::abs(qGray(Image.pixel(X, Y)) - qGray(Clean.pixel(X, Y)));
    return Sum / (Area.width() * Area.height());
}
// 시험에서는 그래픽 장치를 쓰지 않아 모델이 느리다. 채운 결과를 보지 않는 시험은 한 색으로 메운다.
std::shared_ptr<ImageFiller> QuickFiller()
{
    return std::make_shared<ImageFiller>([](auto, auto, auto Output) { std::fill(Output.begin(), Output.end(), .65f); });
}
bool RunExport(ImageExportJob &Job, std::shared_ptr<ImageFiller> Filler = {})
{
    QSignalSpy Done(&Job, &ImageExportJob::Finished);
    Job.Start(std::move(Filler));
    return Done.count() || Done.wait(60000);
}
ImageExportOptions WatermarkExport(const QString &Folder, bool Fill)
{
    auto Options = ImageExportOptions::FromJson({{"model", "none"}, {"watermark", true}, {"aiFill", Fill}, {"adjust", false}, {"conflict", "overwrite"}});
    Options.folder_ = Folder;
    Options.name_ = QStringLiteral("{이름}");
    return Options;
}
QImage StampPage(int Index, bool Marked = true)
{
    auto Page = Picture(Qt::white, {500, 720});
    Page.setPixelColor(200, 20 + Index, Qt::black);
    for (int Y = 0; Y < 100; ++Y)
        for (int X = 0; X < 100; ++X)
        {
            const int Tone = Index == 2 && X > 25 && Y > 30 ? 128 : ((X + Index * 11) % 60 < 8 ? 0 : 255);
            const int Offset = X >= 97 || Y < 3 ? 0 : (X * 7 / 13 + Y * 5 / 11 + X * Y / 97) % 4 * 11;
            const int V = Marked ? qRound(Tone * 209. / 255.) + Offset : Tone;
            Page.setPixel(X, Y + 620, qRgb(V, V, V));
        }
    return Page;
}
QImage BadgePage(int Index, bool Disc = true, bool Lines = true)
{
    auto Page = Picture(Qt::white, {750, 1080}).convertToFormat(QImage::Format_ARGB32);
    QPainter Draw(&Page);
    Draw.translate(582, 940);
    Draw.fillRect(0, 0, 15, 15, QColor(155, 155, 155));
    Draw.setPen(Qt::NoPen);
    if (Disc)
    {
        Draw.setBrush(QColor(207, 207, 207));
        Draw.drawEllipse(QPoint(84, 70), 66, 66);
        Draw.setBrush(Qt::white);
        Draw.drawEllipse(QPoint(82, 46), 22, 18);
    }
    if (Lines)
    {
        for (int Y : {74, 94, 115})
            for (int X = 6; X < 157; X += 11)
            {
                Draw.fillRect(X, Y, 10, 15, Qt::white);
                Draw.fillRect(X, Y, 8, 12, QColor(132, 132, 132));
                Draw.fillRect(X + 2, Y + 2, 4, 7, Qt::white);
            }
    }
    Draw.fillRect(32 + 10 * Index, 0, 3, 135, Qt::black);
    Draw.end();
    return Page;
}
QImage LetteringPage(int Index, bool Left = true, bool Right = true)
{
    auto Page = Picture(Qt::white, {800, 1135}).convertToFormat(QImage::Format_ARGB32);
    QPainter Pen(&Page);
    Pen.fillRect(120 + Index, 52, 20, 40, Qt::black);
    for (bool Faint : {false, true})
    {
        if (Faint ? !Right : !Left)
            continue;
        Pen.save();
        Pen.translate(Faint ? QPoint(718, 93) : QPoint(4, 5));
        const int W = Faint ? 10 : 9, H = Faint ? 12 : 11;
        const auto Ink = Faint ? QColor(209, 219, 217) : QColor(Qt::black);
        const auto Stroke = [&](int X, int Y, int Width, int Height) { Pen.fillRect(X, Y, Width, Height, Ink); };
        for (int X : {0, 12, Faint ? 24 : 22, Faint ? 36 : 34})
        {
            Stroke(X + W - 2, 0, 2, H);
            if (X < 30)
                Stroke(X, 0, Faint ? 2 : (X == 12 ? 2 : 3), H - 1);
            if (X)
                Stroke(X + 1, 0, W - 2, 2);
            if (X != 12)
                Stroke(X + 1, H - 2, W - 2, 2);
            if (X > 30)
            {
                Stroke(X, 6, 2, 4);
                Stroke(X + 2, 4, W - 2, 2);
            }
        }
        const int G = Faint ? 24 : 22, S = Faint ? 48 : 45;
        Stroke(G + W - 2, H, 2, 3);
        Stroke(G + 1, H + 2, W - 3, 2);
        Stroke(S, 0, 8, 2);
        Stroke(S, 1, 2, 4);
        Stroke(S + 1, 5, 5, 2);
        Stroke(S + 6, 6, 2, 4);
        Stroke(S, H - 2, 7, 2);
        Pen.restore();
    }
    Pen.end();
    return Page;
}
QByteArray Png(QColor Color = Qt::red, QSize Size = {80, 120})
{
    QByteArray Bytes;
    QBuffer B(&Bytes);
    B.open(QIODevice::WriteOnly);
    Picture(Color, Size).save(&B, "PNG");
    return Bytes;
}
// A book whose pages come from the memory archive; Path is any existing file.
std::shared_ptr<ImageBook> MemoryBook(const QString& Path, const std::shared_ptr<MemoryArchive>& Archive, const QStringList& Names)
{
    QFile File(Path);
    if (!File.exists() && File.open(QIODevice::WriteOnly)) File.write("catalog"), File.close();
    const QFileInfo Info(Path);
    auto Book = std::make_shared<ImageBook>();
    Book->path_ = Info.absoluteFilePath();
    Book->revision_ = QString::number(Info.size()) + ":" + QString::number(Info.lastModified().toMSecsSinceEpoch());
    Book->archive_ = Archive;
    for (int I = 0; I < Names.size(); ++I) {
        ImagePage Page;
        Page.name_ = Names[I];
        Page.id_ = QString::number(I);
        Page.ordinal_ = std::uint32_t(I);
        Page.entry_.size_ = std::uint64_t(Archive->members_[std::uint32_t(I)].size());
        Book->pages_ << Page;
    }
    return Book;
}
QByteArray NoisePage(QSize Size, const char* Format = "PNG", int Quality = -1)
{
    QImage Image(Size, QImage::Format_RGB32);
    QRandomGenerator Random(7);
    Random.fillRange(reinterpret_cast<quint32*>(Image.bits()), Image.sizeInBytes() / 4);
    QByteArray Bytes;
    QBuffer Buffer(&Bytes);
    Buffer.open(QIODevice::WriteOnly);
    QImageWriter Writer(&Buffer, Format);
    if (Quality >= 0) Writer.setQuality(Quality);
    else Writer.setCompression(0);
    Writer.write(Image);
    return Bytes;
}
QByteArray TwoPageTiff()
{
    QByteArray Bytes;
    QDataStream S(&Bytes, QIODevice::WriteOnly);
    S.setByteOrder(QDataStream::LittleEndian);
    S.writeRawData("II", 2);
    S << quint16(42) << quint32(8);
    for (int Page = 0; Page < 2; ++Page)
    {
        S << quint16(9);
        const auto Tag = [&](quint16 Id, quint16 Type, quint32 Count, quint32 Value)
        { S << Id << Type << Count << Value; };
        Tag(256, 4, 1, 1);
        Tag(257, 4, 1, 1);
        Tag(258, 3, 3, 236);
        Tag(259, 3, 1, 1);
        Tag(262, 3, 1, 2);
        Tag(273, 4, 1, 242 + 3 * Page);
        Tag(277, 3, 1, 3);
        Tag(278, 4, 1, 1);
        Tag(279, 4, 1, 3);
        S << quint32(Page == 0 ? 122 : 0);
    }
    S << quint16(8) << quint16(8) << quint16(8);
    S.writeRawData("\xff\0\0\0\xff\0", 6);
    return Bytes;
}
void Fixture(const QString &Path, int Count = 3)
{
    QDir().mkpath(Path);
    for (int I = 1; I <= Count; ++I)
        Picture(QColor::fromHsv(I * 50 % 360, 220, 200)).save(Path + QString("/%1.png").arg(I));
}
QJsonObject Document(const DocumentWorkspaceWidget &W)
{
    const auto Docs = W.Snapshot()["documents"].toArray();
    return Docs.isEmpty() ? QJsonObject{} : Docs.first().toObject();
}
} // namespace
class ImageReadingTests : public QObject
{
    Q_OBJECT
    QTemporaryDir settings_, comicCache_;
  private slots:
    void initTestCase()
    {
        const auto ExpectedDpr = qEnvironmentVariable("HC_UI_EXPECT_DPR");
        if (!ExpectedDpr.isEmpty()) QCOMPARE(qApp->primaryScreen()->devicePixelRatio(), ExpectedDpr.toDouble());
        qInfo() << "Image navigator UI DPR:" << qApp->primaryScreen()->devicePixelRatio();
        QCoreApplication::instance()->setProperty("documentViewsConfigDir",
                                                  settings_.path());
        QVERIFY(settings_.isValid());
        QVERIFY(comicCache_.isValid());
        qputenv("HC_COMIC_CACHE_DIR", comicCache_.path().toUtf8());
        // These tests look at the pixels of the chosen filter. tstImageQuality covers the AI model.
        qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
    }
    void remoteBookKeepsALocalCopy()
    {
        QTemporaryDir Root;
        const auto Local = Root.filePath("book.cbz");
        const auto Path = "//localhost/" + Local.left(1) + "$" + Local.mid(2);
        {
            QZipWriter Zip(Local); Zip.setCompressionPolicy(QZipWriter::NeverCompress);
            for (int I = 0; I < 30; ++I) Zip.addFile(QString("%1.png").arg(I, 3, 10, QChar('0')), Png());
            Zip.close();
        }
        if (!QFileInfo::exists(Path)) QSKIP("The administrative share of this computer is not available.");
        const auto Copies = [&] { return QDir(comicCache_.path()).entryList({"*.hcblocks"}, QDir::Files).size(); };
        const auto Clear = [&] {
            for (const auto& Name : QDir(comicCache_.path()).entryList(QDir::Files)) QFile::remove(comicCache_.filePath(Name));
            return Copies() == 0;
        };
        QTRY_VERIFY(Clear());
        for (const bool Private : {true, false}) {
            hc::storage::OperationContext Context;
            Context.contentCache_.emplace().privateReading_ = Private;
            auto Book = OpenImageBook(Path, Context);
            QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
            QVERIFY(Book.Value()->remote_); QCOMPARE(Book.Value()->private_.load(), Private);
            QCOMPARE(Book.Value()->pages_.size(), 30);
            // Forward, a jump, and back again.
            for (const int Page : {0, 1, 2, 20, 21, 3, 0}) {
                auto Read = ReadImagePage(Book.Value(), Page, {});
                QVERIFY2(Read.HasValue(), Read.HasValue() ? "" : Read.Failure().code_.c_str());
                QVERIFY(!Read.Value().image_.isNull());
            }
            QCOMPARE(Copies(), Private ? 0 : 1);
            // Private reading that starts in the open book takes its copy away.
            if (!Private) {
                Book.Value()->private_ = true;
                QVERIFY(ReadImagePage(Book.Value(), 10, {}).HasValue());
            }
            Book.Value().reset();
            Book = std::shared_ptr<ImageBook>{};
            QTRY_COMPARE(Copies(), 0);
        }
        // Nothing holds the archive after the last reader is gone.
        QTRY_VERIFY(QFile::remove(Local) || !QFileInfo::exists(Local));
        auto Same = OpenImageBook(Root.filePath("missing.cbz")); QVERIFY(!Same.HasValue());
    }
    void frontOfANestedBookShowsItsFirstPage()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("inner.zip");
        QImage Large(900, 1300, QImage::Format_RGB32);
        for (int Y = 0; Y < Large.height(); ++Y) for (int X = 0; X < Large.width(); ++X) Large.setPixel(X, Y, qRgb((X * 7 + Y) & 255, (Y * 3) & 255, (X * Y) & 255));
        QByteArray Page; { QBuffer Buffer(&Page); Buffer.open(QIODevice::WriteOnly); QVERIFY(Large.save(&Buffer, "JPEG", 92)); }
        for (const auto Policy : {QZipWriter::NeverCompress, QZipWriter::AlwaysCompress}) {
            {
                QZipWriter Zip(Path); Zip.setCompressionPolicy(Policy); Zip.addDirectory("pages"); Zip.addFile("pages/.hidden.jpg", "x"); Zip.addFile("info.txt", QByteArray(5000, 'a'));
                for (int I = 0; I < 8; ++I) Zip.addFile(QString("pages/%1.jpg").arg(I), Page);
                Zip.close();
            }
            QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); const auto Bytes = File.readAll();
            QImage Shown; qsizetype Fed = 0; int Calls = 0;
            plug::NestedBookFront Front([&](const QString& Name) { ++Calls; Shown = ReadFrontImage(Name, QSize(400, 400)); return !Shown.isNull(); });
            for (qsizetype At = 0; At < Bytes.size(); At += 10000) {
                const auto Part = Bytes.mid(At, 10000); const auto* Data = reinterpret_cast<const std::byte*>(Part.constData());
                Front.Add(std::vector<std::byte>(Data, Data + Part.size())); if (Shown.isNull()) Fed = At + Part.size();
            }
            QCOMPARE(Calls, 1); QVERIFY(!Shown.isNull());
            QVERIFY2(Fed < Bytes.size() / 4, qPrintable(QString("%1 of %2").arg(Fed).arg(Bytes.size())));
            QVERIFY(Shown.width() <= 900 && Shown.height() >= 300);
        }
        // Anything else waits for the whole file.
        int Calls = 0; plug::NestedBookFront Other([&](const QString&) { ++Calls; return true; });
        Other.Add(std::vector<std::byte>(100000, std::byte{7})); QCOMPARE(Calls, 0);
        QVERIFY(plug::NestedBookFront::Supports("a.CBZ") && !plug::NestedBookFront::Supports("a.rar"));
    }
    void watermarkCoordinatesAndPixels()
    {
        using namespace watermark;
        const QRectF Screen(-50, 8, 400, 600);
        const QRect Crop(800, 0, 800, 1200);
        QCOMPARE(SourcePoint(Screen, Crop, {150, 308}), QPoint(1200, 600));
        QCOMPARE(SourcePoint(Screen, Crop, {150, 609}), QPoint(-1, -1));
        QCOMPARE(SourcePoint(Screen, Crop, {350, 608}), QPoint(1599, 1199));
        auto Source = Picture(Qt::white, {480, 720}).convertToFormat(QImage::Format_ARGB32);
        for (int Y = 645; Y < 695; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Source.setPixelColor(X, Y, QColor(203, 203, 203));
        const auto Original = Source.copy();
        auto Rule = Sample(Source, QRect(8, 642, 68, 56));
        Rule.strength_ = 100;
        Rule.protect_ = QRect(8, 642, 15, 56);
        const auto Output = Display(Source, Rule);
        QCOMPARE(Source, Original);
        QVERIFY(Output != Original);
        for (int Y = 0; Y < Source.height(); ++Y)
            for (int X = 0; X < Source.width(); ++X)
                if (!Rule.area_.contains(X, Y) || Rule.protect_.contains(X, Y))
                    QVERIFY(Original.pixel(X, Y) == Output.pixel(X, Y));
                else
                    QVERIFY(Output.pixel(X, Y) == qRgb(255, 255, 255));
        Rule.strength_ = 0;
        QCOMPARE(Display(Source, Rule).cacheKey(), Source.cacheKey());
        Rule.strength_ = 100;
        std::stop_source Stop;
        Stop.request_stop();
        QCOMPARE(Display(Source, Rule, Stop.get_token()).cacheKey(), Source.cacheKey());
        QCOMPARE(Rule.Map(Rule.area_, QSize(960, 3100)), QRect(16, 2944, 136, 112));
        QVERIFY(!Check(Source, Rule).safe_);
        Rule.protect_ = {};
        QVERIFY(Check(Source, Rule).safe_);
        auto Lines = Original.copy();
        for (int I = 0; I < 100; ++I)
            Lines.setPixelColor(I, 677, Qt::black);
        QVERIFY(!Check(Lines, Rule).safe_);
        QCOMPARE(Display(Lines, Rule).pixel(35, 677), qRgb(0, 0, 0));
        QVERIFY(!Check(Picture(Qt::white, Source.size()), Rule).safe_);
        auto Red = Original.copy();
        for (int Y = 645; Y < 695; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Red.setPixelColor(X, Y, QColor(255, 185, 185));
        QVERIFY(Check(Red, Sample(Red, Rule.area_)).safe_);
        for (const auto Color : {QColor(Qt::black), QColor(150, 224, 150)})
        {
            auto Mark = Original.copy();
            for (int Y = 645; Y < 695; ++Y)
                for (int X = 10; X < 72; ++X)
                    if ((X / 3 + Y / 4) % 2)
                        Mark.setPixelColor(X, Y, Color);
            QVERIFY(!Check(Mark, Sample(Mark, Rule.area_)).safe_);
        }
        QVERIFY(Discover({Original, Original}).reference_.isNull());
        auto Detected = Discover({Original, Original, Original});
        QVERIFY(Detected.area_.contains(QPoint(32, 664)));
        QVERIFY(Check(Original, Detected).safe_);
    }
    void grayProfiledWatermarkPatchRenders()
    {
        // Gray comic JPEGs carry a gray ICC profile (Photoshop "Dot Gain 15%").
        // convertToFormat() kept it on the RGB patch copy, which Qt cannot
        // color-convert: in a two-page spread the patched page vanished with
        // "image-render-allocation-or-color" from its bottom right tiles.
        const QColorSpace Gray(QPointF(0.3457, 0.3585), QColorSpace::TransferFunction::Gamma, 2.2f);
        QVERIFY(Gray.isValid() && Gray.colorModel() == QColorSpace::ColorModel::Gray);
        QImage Page(1500, 2202, QImage::Format_Grayscale8);
        Page.fill(255);
        for (int Y = 0; Y < 1000; ++Y)
            for (int X = 0; X < Page.width(); ++X)
                Page.scanLine(Y)[X] = uchar(40 + (X * 7 + Y * 3) % 200);
        for (int Y = 2105; Y < 2155; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Page.scanLine(Y)[X] = 203;
        Page.setColorSpace(Gray);
        auto Rule = watermark::Sample(Page.convertToFormat(QImage::Format_ARGB32), QRect(8, 2102, 68, 56));
        Rule.strength_ = 100;
        const auto Patched = watermark::Display(Page, Rule);
        QCOMPARE(Patched.format(), QImage::Format_Grayscale8);
        QCOMPARE(Patched.colorSpace(), Gray);
        const auto Area = Rule.Map(Rule.area_, Page.size());
        bool Kept = true, Lifted = false;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X)
                if (Area.contains(X, Y))
                    Lifted |= Page.constScanLine(Y)[X] == 203 && Patched.constScanLine(Y)[X] == 255;
                else
                    Kept &= Page.constScanLine(Y)[X] == Patched.constScanLine(Y)[X];
        QVERIFY(Kept);
        QVERIFY(Lifted);

        // Patched gray page, the former RGB copy with the gray profile still
        // attached, and the original page all render every tile of a 4K spread.
        auto Mixed = Page.convertToFormat(QImage::Format_ARGB32);
        const QSize Output(1400, 2056);
        QList<QRect> Tiles;
        for (int Y = 0; Y < Output.height(); Y += 1024)
            for (int X = 0; X < Output.width(); X += 1024)
                Tiles << QRect(X, Y, 1024, 1024).intersected(QRect(QPoint(), Output));
        Tiles << QRect(1024, 2000, 376, 56);
        QMap<int, QImage> TopRight;
        for (const auto &[Index, Source] : {std::pair{0, Page}, std::pair{1, Patched}, std::pair{2, Mixed}})
            for (const auto &Target : {QColorSpace(QColorSpace::SRgb), QColorSpace()})
                for (const auto &Tile : Tiles)
                {
                    ImageRenderRequest R;
                    R.source_ = Source;
                    R.outputSize_ = Output;
                    R.tile_ = Tile;
                    R.targetColor_ = Target;
                    R.sourceToOutput_.scale(double(Output.width()) / Source.width(), double(Output.height()) / Source.height());
                    const auto Result = ResampleImage(R);
                    QVERIFY2(Result.error_.isEmpty(), qPrintable(QString("%1 %2,%3: %4").arg(Index).arg(Tile.x()).arg(Tile.y()).arg(Result.error_)));
                    QCOMPARE(Result.image_.size(), Tile.size());
                    if (Target.isValid() && Tile.topLeft() == QPoint(1024, 0))
                        TopRight[Index] = Result.image_;
                }
        // The patch keeps the page's own profile, so it matches its neighbors.
        QCOMPARE(TopRight[1], TopRight[0]);
        // Identity scale converts to the display profile without a blank tile.
        ImageRenderRequest Identity;
        Identity.source_ = Mixed;
        Identity.outputSize_ = Mixed.size();
        Identity.targetColor_ = QColorSpace(QColorSpace::SRgb);
        const auto Exact = ResampleImage(Identity);
        QVERIFY(Exact.error_.isEmpty());
        QVERIFY(!Exact.image_.isNull());
    }
    void watermarkProfileTransaction()
    {
        using namespace watermark;
        QTemporaryDir Root;
        auto Rule = Sample(Picture(Qt::gray), QRect(3, 5, 30, 36));
        Rule.name_ = "Test";
        Rule.id_ = "a";
        Rule.allowed_ = true;
        const auto Copy = Pattern::Decode(Rule.Encode());
        QCOMPARE(Copy.reference_, Rule.reference_);
        QCOMPARE(Copy.area_, Rule.area_);
        QVERIFY(Copy.allowed_);
        const auto Path = Root.filePath("settings.json");
        const QJsonObject Data{{"version", 1}, {"books", QJsonObject{}}, {"profiles", QJsonArray{Rule.Encode()}}};
        QJsonObject Stored;
        QVERIFY(Write(Path, {}, Data));
        QVERIFY(Read(Path, Stored));
        QCOMPARE(Stored, Data);
        QVERIFY(!Write(Path, {}, Data));
        QLockFile Lock(Path + ".lock");
        QVERIFY(Lock.tryLock());
        QVERIFY(!Write(Path, Data, Data));
        Lock.unlock();
        auto Bad = Rule.Encode();
        Bad["w"] = INT_MAX;
        QVERIFY(Pattern::Decode(Bad).reference_.isNull());
        QFile Broken(Path);
        QVERIFY(Broken.open(QIODevice::WriteOnly));
        Broken.write("{");
        Broken.close();
        QVERIFY(!Read(Path, Stored));
        QVERIFY(!Write(Path, {}, Data));
    }
    void watermarkLearnBook_data()
    {
        QTest::addColumn<bool>("Archive");
        QTest::newRow("folder") << false;
        QTest::newRow("cbz") << true;
    }
    void watermarkLearnBook()
    {
        QFETCH(bool, Archive);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        const auto Path = Archive ? Root.filePath("book.cbz") : Root.path();
        std::unique_ptr<QZipWriter> Zip;
        if (Archive) Zip = std::make_unique<QZipWriter>(Path);
        for (int I = 0; I < 16; ++I)
        {
            const auto Name = QString("%1.png").arg(I, 2, 10, QChar('0'));
            auto Page = ReaderPage(I, Mark, I != 4);
            if (Zip)
            {
                QBuffer Data;
                QVERIFY(Data.open(QIODevice::WriteOnly));
                QVERIFY(Page.save(&Data, "PNG"));
                Zip->addFile(Name, Data.data());
            }
            else QVERIFY(Page.save(Root.filePath(Name)));
        }
        if (Zip) Zip->close();
        auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        QVERIFY(CanSampleMarks(*Book.Value()));
        QCOMPARE(ReadMarkSamples(Book.Value(), {}).size(), 16);
        ImageReadingView View;
        View.resize(640, 780);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Single);
        View.show();
        auto *Controller = View.watermarks_;
        QTRY_VERIFY_WITH_TIMEOUT(Controller->learnedCount_ == 20, 30000);
        QVERIFY(!Controller->marks_.isEmpty());
        QVERIFY(QFile::exists(Config.filePath("comic-watermark-marks-v1.json")));
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(0), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(1), 10000);
        View.GoTo(4);
        QTRY_VERIFY(Controller->checked_.contains(4));
        QCOMPARE(Controller->Version(4), 0);
        const auto Blank = View.CurrentImage();
        QCOMPARE(Controller->Source(4, Blank).cacheKey(), Blank.cacheKey());
        QTemporaryDir Next;
        QVERIFY(ReaderPage(0, Mark).save(Next.filePath("0.png")));
        auto Second = OpenImageBook(Next.path());
        QVERIFY(Second.HasValue());
        View.Load(Second.Value());
        View.SetMode(ImageReadingView::Single);
        QTRY_VERIFY(Controller->Version(0));
        QVERIFY(!Controller->learning_);
    }
    void watermarkSavedPolicy_data()
    {
        QTest::addColumn<int>("Policy");
        QTest::addColumn<bool>("Private");
        QTest::addColumn<bool>("Printed");
        for (int I = 0; I <= 3; ++I) QTest::addRow("policy%d", I) << I << false << false;
        QTest::newRow("private") << 3 << true << false;
        QTest::newRow("printed") << 3 << false << true;
    }
    void watermarkSavedPolicy()
    {
        QFETCH(int, Policy);
        QFETCH(bool, Private);
        QFETCH(bool, Printed);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", Policy);
        Settings.sync();
        auto Mark = ReaderMark(false);
        Mark.printed_ = Printed;
        const auto Store = Config.filePath("comic-watermark-marks-v1.json");
        QVERIFY(StoreReaderMark(Store, Mark));
        const auto Source = ReaderPage(0, Mark);
        QVERIFY(Source.save(Root.filePath("0.png")));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.SetPrivate(Private);
        View.resize(620, 750);
        View.Load(Book.Value(), Source);
        View.SetMode(ImageReadingView::Single);
        View.show();
        auto *Controller = View.watermarks_;
        QTRY_VERIFY(Controller->initialized_);
        if (Private || !Policy)
        {
            QVERIFY(!Controller->learning_);
            QVERIFY(!Controller->Version(0));
            QVERIFY(!Controller->checked_.contains(0));
            if (Private) QVERIFY(Controller->marks_.isEmpty());
            return;
        }
        QTRY_VERIFY(Controller->checked_.contains(0));
        const bool Auto = Policy == 3 && !Printed;
        QCOMPARE(Controller->Version(0) != 0, Auto);
        QVERIFY(View.WatermarkStatus().contains("왼쪽 위 표식"));
        QVERIFY(!View.WatermarkStatus().contains(Mark.id_));
        if (!Auto) QVERIFY(View.WatermarkLabel().contains("확인"));
        if (Policy == 1) return;
        std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
        auto *Open = Menu->findChild<QAction *>("watermark.marks");
        QVERIFY(Open && Open->isEnabled());
        Open->trigger();
        QTRY_VERIFY(View.findChild<QDialog *>("watermarkMarks"));
        auto *Panel = View.findChild<QDialog *>("watermarkMarks");
        auto *List = Panel->findChild<QListWidget *>();
        QCOMPARE(List->count(), 1);
        auto *Row = List->item(0);
        QVERIFY(Row->text().startsWith("왼쪽 위 · "));
        QVERIFY(!Row->text().contains(Mark.id_));
        QCOMPARE(Row->text().contains("책에 인쇄된 것으로 보임"), Printed);
        QCOMPARE(Row->checkState(), Auto ? Qt::Checked : Qt::Unchecked);
        Row->setCheckState(Auto ? Qt::Unchecked : Qt::Checked);
        Panel->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        QTRY_VERIFY(Controller->checked_.contains(0));
        QCOMPARE(Controller->Version(0) != 0, !Auto);
        View.Load(Book.Value(), Source);
        QTRY_VERIFY(Controller->checked_.contains(0));
        QCOMPARE(Controller->Version(0) != 0, !Auto);
    }
    void watermarkChapterMarks_data()
    {
        QTest::addColumn<bool>("Off");
        QTest::newRow("on") << false;
        QTest::newRow("off") << true;
    }
    void watermarkChapterMarks()
    {
        // 여러 화를 묶은 책은 화마다 판이 다르다. 화마다 배우고, 앞 화에서 끈 것은 숫자만 바뀐 다음 화에서도 끈다.
        QFETCH(bool, Off);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto First = ReaderMark(false);
        auto Second = First;
        {
            // 끝의 세 글자만 다르다.
            QPainter Pen(&Second.pattern_);
            Pen.setCompositionMode(QPainter::CompositionMode_Source);
            Pen.fillRect(QRect(104, 18, 66, 40), Qt::transparent);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(QPen(QColor(32, 32, 32, 146), 4));
            for (int X = 110; X < 160; X += 20) { Pen.drawLine(X, 25, X + 12, 25); Pen.drawLine(X + 12, 25, X + 2, 49); }
        }
        constexpr int Pages = 16;
        QList<QImage> Images;
        QZipWriter Zip(Root.filePath("book.cbz"));
        for (int I = 0; I < 2 * Pages; ++I)
        {
            auto Page = ReaderPage(I % Pages, First, false);
            QPainter(&Page).drawImage(12, 8, I < Pages ? First.pattern_ : Second.pattern_);
            Images << Page;
            QBuffer Data;
            QVERIFY(Data.open(QIODevice::WriteOnly));
            QVERIFY(Page.save(&Data, "PNG"));
            Zip.addFile(QString("c%1/%2.png").arg(I / Pages + 1).arg(I % Pages, 2, 10, QChar('0')), Data.data());
        }
        Zip.close();
        const auto Store = Config.filePath("comic-watermark-marks-v1.json");
        QVERIFY(watermark::Write(Store, {}, {{"version", 1}, {"marks", QJsonArray{First.Encode()}},
            {"choices", Off ? QJsonObject{{First.id_, false}} : QJsonObject{}}}, true));
        for (const bool Again : {false, true})
        {
            const auto Book = OpenImageBook(Root.filePath("book.cbz"));
            QVERIFY(Book.HasValue());
            QCOMPARE(MarkChapters(*Book.Value()), QList<int>({0, Pages}));
            ImageReadingView View;
            View.resize(550, 720);
            View.Load(Book.Value());
            View.SetMode(ImageReadingView::Single);
            View.show();
            auto *Controller = View.watermarks_;
            // 앞 화를 배운 다음 화를 넘기기 전에 다음 화를 미리 배운다.
            QTRY_VERIFY_WITH_TIMEOUT(Controller->learned_.size() == 2 && !Controller->learning_, 30000);
            if (Again) QCOMPARE(Controller->marks_.size(), 2);
            const auto Ids = [&](int Start) { return Controller->learned_.value(Start); };
            QCOMPARE(Ids(0).size(), 1);
            QCOMPARE(Ids(Pages).size(), 1);
            QVERIFY(Ids(0) != Ids(Pages));
            for (const int Page : {3, Pages + 3})
            {
                View.GoTo(Page);
                QTRY_COMPARE_WITH_TIMEOUT(View.presentedPage_, Page, 10000);
                QTRY_VERIFY_WITH_TIMEOUT(Controller->checked_.contains(Page) && !Controller->busy_, 10000);
                QCOMPARE(Controller->Version(Page) != 0, !Off);
                QCOMPARE(Controller->choices_.value(Ids(Page / Pages * Pages).first(), true), !Off);
                if (Off) continue;
                const auto Clean = ReaderPage(3, First, false);
                const auto Fixed = watermark::RepairMarks(Images[Page], {}, Controller->marks_, {});
                QVERIFY(!Fixed.image_.isNull());
                QVERIFY(MarkError(Fixed.image_, Clean, QRect(20, 30, 160, 34)) < 6);
            }
        }
    }
    void watermarkChangesMidBook()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto First = ReaderMark(false);
        const auto Second = First.pattern_.flipped(Qt::Horizontal);
        QVERIFY(StoreReaderMark(Config.filePath("comic-watermark-marks-v1.json"), First));
        for (int I = 0; I < 60; ++I)
        {
            auto Page = ReaderPage(I % 30, First, I < 30);
            if (I >= 30)
            {
                QPainter Draw(&Page);
                Draw.drawImage(290, 550, Second);
            }
            QVERIFY(Page.save(Root.filePath(QString("%1.png").arg(I, 2, 10, QChar('0')))));
        }
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(550, 720);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Single);
        auto *Controller = View.watermarks_;
        Controller->initialize();
        // 전체 표본에서는 앞부분 표식만 찾은 경우를 따로 검증한다.
        Controller->learnedCount_ = 20;
        QCOMPARE(Controller->marks_.size(), 1);
        View.show();
        QTRY_VERIFY(Controller->Version(0));
        for (int I = 30; I < 42; ++I)
        {
            View.GoTo(I);
            QTRY_VERIFY_WITH_TIMEOUT(Controller->checked_.contains(I), 10000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(Controller->marks_.size() > 1, 15000);
        QCOMPARE(Controller->attempts_, 1);
        View.GoTo(42);
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(42), 10000);
    }
    void watermarkRareMarks()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        QZipWriter Zip(Root.filePath("book.cbz"));
        for (int I = 0; I < 80; ++I)
        {
            QBuffer Data;
            QVERIFY(Data.open(QIODevice::WriteOnly));
            QVERIFY(RarePage(I, Mark).save(&Data, "PNG"));
            Zip.addFile(QString("%1.png").arg(I, 2, 10, QChar('0')), Data.data());
        }
        Zip.close();
        const auto Store = Config.filePath("comic-watermark-marks-v1.json");
        const auto InLine = [](const watermark::Mark &M) { return M.center_.x() > 260 && M.center_.y() < 100; };
        int Learned = 0;
        for (const bool Again : {false, true})
        {
            auto Book = OpenImageBook(Root.filePath("book.cbz"));
            QVERIFY(Book.HasValue());
            QVERIFY(CanSurveyMarks(*Book.Value()));
            ImageReadingView View;
            View.resize(640, 780);
            View.Load(Book.Value());
            View.SetMode(ImageReadingView::Single);
            View.show();
            auto *Controller = View.watermarks_;
            QTRY_COMPARE_WITH_TIMEOUT(Controller->learnedCount_, 20, 30000);
            QTRY_VERIFY_WITH_TIMEOUT(Controller->surveyed_, 5000);
            // 한 번 훑은 책은 다시 읽지 않는다.
            if (Again) QVERIFY(!Controller->surveying_);
            QTRY_VERIFY_WITH_TIMEOUT(!Controller->surveying_, 60000);
            QCOMPARE(std::count_if(Controller->marks_.cbegin(), Controller->marks_.cend(), InLine), 1);
            if (Again) QCOMPARE(Controller->marks_.size(), Learned);
            Learned = int(Controller->marks_.size());
            QCOMPARE(Controller->surveys_.size(), 1);
            QFile File(Store);
            QVERIFY(File.open(QIODevice::ReadOnly));
            const auto Saved = QJsonDocument::fromJson(File.readAll()).object();
            QCOMPARE(Saved["surveys"].toArray().size(), 1);
            QCOMPARE(Saved["marks"].toArray().size(), Learned);
            View.GoTo(12);
            QTRY_COMPARE_WITH_TIMEOUT(View.presentedPage_, 12, 10000);
            QTRY_VERIFY_WITH_TIMEOUT(Controller->checked_.contains(12) && !Controller->busy_, 20000);
            for (const int Page : {2, 7, 12, 37})
            {
                const auto Fixed = watermark::RepairMarks(RarePage(Page, Mark), {}, Controller->marks_, {});
                QVERIFY(!Fixed.image_.isNull() || !Fixed.holes_.isEmpty());
                auto Shown = Fixed.image_.isNull() ? RarePage(Page, Mark) : Fixed.image_;
                const auto Clean = RarePage(Page, Mark, false);
                for (const auto &Hole : Fixed.holes_)
                    for (int Y = 0; Y < Hole.mask_.height(); ++Y)
                        for (int X = 0; X < Hole.mask_.width(); ++X)
                            if (const auto At = Hole.area_.topLeft() + QPoint(X, Y); Hole.mask_.constScanLine(Y)[X] && Shown.rect().contains(At))
                                Shown.setPixel(At, Clean.pixel(At));
                QVERIFY2(MarkError(Shown, Clean, QRect(245, 34, 195, 30)) < 2, qPrintable(QString("page %1").arg(Page)));
            }
        }
        // 표식이 저장본에서 밀려났으면 다시 훑어 배운다. 끄거나 지운 표식 때문에 다시 읽지는 않는다.
        auto Root2 = QJsonObject();
        { QFile File(Store); QVERIFY(File.open(QIODevice::ReadOnly)); Root2 = QJsonDocument::fromJson(File.readAll()).object(); }
        Root2["marks"] = QJsonArray();
        { QFile File(Store); QVERIFY(File.open(QIODevice::WriteOnly)); File.write(QJsonDocument(Root2).toJson()); }
        auto Book = OpenImageBook(Root.filePath("book.cbz"));
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(640, 780);
        View.Load(Book.Value());
        View.show();
        QTRY_VERIFY_WITH_TIMEOUT(View.watermarks_->surveyed_ && !View.watermarks_->surveying_, 60000);
        QCOMPARE(std::count_if(View.watermarks_->marks_.cbegin(), View.watermarks_->marks_.cend(), InLine), 1);
    }
    void watermarkServerBook()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        for (const bool Slow : {false, true})
        {
            auto Archive = std::make_shared<MemoryArchive>();
            QStringList Names;
            for (int I = 0; I < 40; ++I)
            {
                QBuffer Data(&Archive->members_[std::uint32_t(I)]);
                QVERIFY(Data.open(QIODevice::WriteOnly));
                QVERIFY(ReaderPage(I % 30, Mark).save(&Data, "PNG"));
                Names << QString::number(I) + ".png";
            }
            if (Slow) Archive->endedSessions_ = INT_MAX;
            const auto Book = MemoryBook(Root.filePath(Slow ? "slow.cbz" : "book.cbz"), Archive, Names);
            Book->remote_ = true;
            QVERIFY(!CanSampleMarks(*Book));
            Book->private_ = true;
            QVERIFY(!CanSurveyMarks(*Book));
            Book->private_ = false;
            QVERIFY(CanSurveyMarks(*Book));
            ImageReadingView View;
            View.Load(Book, ReaderPage(0, Mark));
            View.SetMode(ImageReadingView::Single);
            auto *Controller = View.watermarks_;
            Controller->initialize();
            QVERIFY(!Controller->independent_ && Controller->whole_);
            for (int I = 1; I < 6; ++I) View.sources_.insert(I, new ImagePageContent{ReaderPage(I, Mark)}, 1201);
            // 처음 여섯 장은 뷰어가 읽은 것으로 배우고 서버를 따로 읽지 않는다.
            Controller->learn();
            QTRY_COMPARE_WITH_TIMEOUT(Controller->learnedCount_, 6, 20000);
            QCOMPARE(Archive->sessions_.load(), 0);
            Controller->learn();
            QTRY_VERIFY_WITH_TIMEOUT(!Controller->learning_, 30000);
            QVERIFY(Archive->sessions_.load() > 0);
            // 표본을 모으지 못하면 읽은 장으로 이어서 배우는 방식으로 돌아간다.
            QCOMPARE(Controller->learnedCount_, Slow ? 6 : 20);
            QCOMPARE(Controller->whole_, !Slow);
            QVERIFY(!Controller->marks_.isEmpty());
            Controller->survey();
            QCOMPARE(Controller->surveying_, !Slow);
            QTRY_VERIFY_WITH_TIMEOUT(!Controller->surveying_, 30000);
        }
    }
    void watermarkCachedLearning()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        auto Archive = std::make_shared<MemoryArchive>();
        QStringList Names;
        for (int I = 0; I < 20; ++I) Names << QString::number(I) + ".png";
        const auto Book = MemoryBook(Root.filePath("book.7z"), Archive, Names);
        QVERIFY(!CanSampleMarks(*Book));
        Book->remote_ = true;
        QVERIFY(ReadMarkSamples(Book, {}).isEmpty());
        const auto Mark = ReaderMark(false);
        ImageReadingView View;
        View.Load(Book, ReaderPage(0, Mark));
        View.SetMode(ImageReadingView::Single);
        auto *Controller = View.watermarks_;
        Controller->initialize();
        QVERIFY(!Controller->independent_);
        int Added = 1;
        for (int Count : {6, 12, 20})
        {
            while (Added < Count)
            {
                View.sources_.insert(Added, new ImagePageContent{ReaderPage(Added, Mark)}, 1201);
                ++Added;
            }
            Controller->learn();
            QTRY_COMPARE_WITH_TIMEOUT(Controller->learnedCount_, Count, 20000);
        }
        QVERIFY(Controller->samples_.isEmpty());
        QCOMPARE(Archive->sessions_.load(), 0);
        QCOMPARE(Archive->reads_.load(), 0);
    }
    void watermarkSampleResolution()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const QSize Size(1500, 2168);
        QVERIFY(Picture(Qt::white, Size).save(Root.filePath("0.png")));
        for (int I = 1; I <= 2; ++I)
            QVERIFY(QFile::copy(Root.filePath("0.png"), Root.filePath(QString::number(I) + ".png")));
        QVERIFY(Picture(Qt::white, {2000, 2200}).save(Root.filePath("3.png")));
        auto Folder = OpenImageBook(Root.path());
        QVERIFY(Folder.HasValue());
        const auto Samples = ReadMarkSamples(Folder.Value(), {});
        QCOMPARE(Samples.size(), 4);
        QCOMPARE(Samples.front().image_.size(), Size);
        QCOMPARE(Samples.back().original_, QSize(2000, 2200));
        QVERIFY(Samples.back().image_.width() <= 1500);

        auto Archive = std::make_shared<MemoryArchive>();
        QStringList Names;
        for (int I = 0; I < 20; ++I) Names << QString::number(I) + ".png";
        const auto Book = MemoryBook(Root.filePath("book.7z"), Archive, Names);
        const auto Large = Picture(Qt::white, {2048, 2048});
        ImageReadingView View;
        View.Load(Book, Large);
        auto *Controller = View.watermarks_;
        Controller->initialize();
        for (int I = 0; I < 20; ++I) View.sources_.insert(I, new ImagePageContent{Large}, 1);
        Controller->learnedCount_ = 12;
        Controller->learn();
        // 그림은 아직 같은 메모리를 쓰고, 빈자리를 만드는 일은 학습 스레드가 맡는다.
        QCOMPARE(Controller->samples_.size(), 16);
        QCOMPARE(Controller->samples_.front().image_.cacheKey(), Large.cacheKey());
        QTRY_VERIFY_WITH_TIMEOUT(!Controller->learning_, 10000);
        QCOMPARE(Controller->samples_.front().image_, Large.scaled(1200, 1666, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        Controller->learn();
        QTRY_COMPARE_WITH_TIMEOUT(Controller->learnedCount_, 20, 20000);
        QCOMPARE(Archive->reads_.load(), 0);
    }
    void watermarkMarkStorage()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Store = Config.filePath("comic-watermark-marks-v1.json");
        auto Mark = ReaderMark(false);
        auto Original = ReaderPage(0, Mark);
        QVERIFY(Original.save(Root.filePath("0.png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.Load(Book.Value(), Original);
        auto *Controller = View.watermarks_;
        Controller->initialize();
        for (int I = 0; I < 42; ++I)
        {
            Mark.id_ = QString::number(I);
            Controller->marks_.prepend(Mark);
        }
        Controller->saveMarks();
        QJsonObject Saved;
        QVERIFY(watermark::Read(Store, Saved, true));
        QCOMPARE(Saved["marks"].toArray().size(), 40);
        QCOMPARE(Saved["marks"].toArray().first().toObject()["id"].toString(), QStringLiteral("41"));
        QCOMPARE(Saved["marks"].toArray().last().toObject()["id"].toString(), QStringLiteral("2"));
        QVERIFY(!watermark::Write(Store, {}, Saved, true));
        Controller->manageMarks();
        auto *List = Controller->dialog_->findChild<QListWidget *>();
        QVERIFY(List);
        QVERIFY(List->item(1)->text().startsWith("왼쪽 위 2 · "));
        Controller->dialog_->reject();
        QFile File(Store);
        QVERIFY(File.open(QIODevice::WriteOnly | QIODevice::Truncate));
        File.write("broken");
        File.close();
        View.Load(Book.Value(), Original);
        Controller->initialize();
        QVERIFY(!Controller->marksOk_);
        Controller->marks_.append(Mark);
        Controller->saveMarks();
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(), QByteArray("broken"));
    }
    void watermarkRenderOrder()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        QVERIFY(StoreReaderMark(Config.filePath("comic-watermark-marks-v1.json"), Mark));
        for (int I = 0; I < 3; ++I) QVERIFY(ReaderPage(I, Mark).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        const auto Original = ReaderPage(0, Mark);
        const auto Found = watermark::RecognizeMarks({0, Original, Original.size()}, {Mark}, {});
        const auto Expected = watermark::RepairMarks(Original, Original.size(), Found, {}).image_;
        QVERIFY(!Expected.isNull());
        ImageReadingView View;
        View.resize(1100, 800);
        View.Load(Book.Value(), Original);
        View.SetMode(ImageReadingView::Single);
        View.SetCover(false);
        View.SetFit(1);
        View.SetFilter("lanczos3");
        ImageAdjustment Adjust;
        Adjust.brightness_ = 8;
        Adjust.contrast_ = 12;
        Adjust.sharpness_ = 10;
        View.SetAdjustment(Adjust);
        View.show();
        QTRY_VERIFY(View.watermarks_->Version(0));
        QTRY_VERIFY(View.watermarks_->Version(1));
        QCOMPARE(View.CurrentImage(), Original);
        QCOMPARE(View.QualitySample(Original.size()), Expected);
        const auto Place = View.placements().first();
        const auto Tile = View.visibleTiles(Place, View.viewport()->rect()).first();
        auto Request = View.renderRequest(Place, Tile, *View.pageSource(0));
        QCOMPARE(Request.source_, Expected);
        QCOMPARE(Request.filter_, QStringLiteral("lanczos3"));
        const auto Upscaler = ImageUpscaler::Shared();
        const ImageUpscaleOptions Options{"anime4k", 2, {}, true};
        const auto Enlarged = Upscaler->Enlarge(Expected, {}, Options, {});
        QVERIFY2(Enlarged.error_.isEmpty(), qPrintable(Enlarged.error_));
        auto Direct = Request;
        Direct.source_ = Enlarged.image_;
        Direct.sourceRect_ = Enlarged.image_.rect();
        Direct.sourceToOutput_ = QTransform::fromScale(.5, .5) * Request.sourceToOutput_;
        auto Filtered = ResampleImage(Direct);
        QVERIFY2(Filtered.error_.isEmpty(), qPrintable(Filtered.error_));
        const auto Shown = Upscaler->Render(Request, Options);
        QVERIFY2(Shown.error_.isEmpty(), qPrintable(Shown.error_));
        const auto Scale = qMax(View.devicePixelRatioF(), double(Request.outputSize_.width()) / Original.width());
        ImageReadingView::RenderedTile Rendered{Shown.image_, Request.tile_, Tile, Scale, Shown.scale_};
        View.Adjustment().Apply(Filtered.image_, Scale);
        QCOMPARE(Rendered.Shown(View.Adjustment(), false), Filtered.image_.copy(Rendered.Inner()));
        for (const auto Mode : {ImageReadingView::Comic, ImageReadingView::Webtoon})
        {
            View.SetMode(Mode);
            View.GoTo(0);
            QTRY_COMPARE(View.presentedPage_, 0);
            if (Mode == ImageReadingView::Comic) QTRY_COMPARE(View.groupCount(0), 2);
            const auto Places = View.placements();
            for (const auto &P : Places)
            {
                if (P.page_ > 1) continue;
                const auto *Source = View.pageSource(P.page_);
                QVERIFY(Source);
                const auto R = View.renderRequest(P, {}, *Source);
                QCOMPARE(R.source_.cacheKey(), View.watermarks_->Version(P.page_));
            }
            QCOMPARE(View.QualitySample(Original.size()), Expected);
        }
        // 축소 디코드본에서도 비교 창이 원본을 다시 풀지 않는다.
        View.currentSource_.originalSize_ = Original.size() * 2;
        QCOMPARE(View.QualitySample(Original.size()), Expected);
    }
    void watermarkAiFill_data()
    {
        QTest::addColumn<bool>("Slow");
        QTest::newRow("ready") << false;
        QTest::newRow("slow") << true;
    }
    void watermarkAiFill()
    {
        QFETCH(bool, Slow);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        auto &Settings = ImageUpscaleSettings::Instance();
        Settings.Reload();
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); Settings.Reload(); });
        const auto Mark = ReaderMark(true);
        QVERIFY(StoreReaderMark(Config.filePath("comic-watermark-marks-v1.json"), Mark));
        const auto Source = ReaderPage(0, Mark);
        const auto Found = watermark::RecognizeMarks({0, Source, Source.size()}, {Mark}, {});
        const auto Result = watermark::RepairMarks(Source, Source.size(), Found, {});
        QVERIFY(!Result.holes_.isEmpty());
        for (int I = 0; I < 3; ++I) QVERIFY(Source.save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        bool Ready = false;
        std::atomic_int Calls = 0;
        std::atomic_bool Busy = Slow;
        const auto Filler = std::make_shared<ImageFiller>([&](auto, auto, auto Output) {
            ++Calls;
            if (Busy) QThread::msleep(525);
            std::fill(Output.begin(), Output.end(), .65f);
        });
        const auto Upscaler = ImageUpscaler::Shared();
        const auto Drain = qScopeGuard([&] { Upscaler->Pool()->waitForDone(); });
        ImageReadingView View;
        auto *Controller = View.watermarks_;
        Controller->ready_ = [&] { return Ready; };
        Controller->filler_ = Filler;
        View.resize(550, 720);
        View.Load(Book.Value(), Source);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_VERIFY(Controller->checked_.contains(0));
        QCOMPARE(Calls.load(), 0);
        if (Result.items_.first().state_ == watermark::MarkRepair::State::Covered)
            QVERIFY(View.WatermarkStatus().contains("AI로 채워야 하는 자리"));
        Ready = true;
        Controller->fillChanged();
        QTRY_VERIFY_WITH_TIMEOUT(View.WatermarkLabel().contains("AI로 채움"), 10000);
        QCOMPARE(View.CurrentImage(), Source);
        QVERIFY(View.QualitySample(Source.size()) != Source);
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(1), 10000);
        QVERIFY(Controller->patches_.object(1)->filled_.size() > 0);
        QCOMPARE(Filler->Slow(), Slow);
        std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
        auto *Fill = Menu->findChild<QAction *>("watermark.aiFill");
        auto *Show = Menu->findChild<QAction *>("watermark.showFills");
        QVERIFY(Fill && Show && Fill->isChecked() && !Show->isChecked());
        Show->trigger();
        QTRY_VERIFY(Controller->showFills_);
        Fill->trigger();
        QTRY_VERIFY(!Settings.AiFill());
        QVERIFY(!AppSettings().value("imageView/watermark/aiFill").toBool());
        QTRY_VERIFY(Controller->checked_.contains(0));
        QVERIFY(!View.WatermarkLabel().contains("AI로 채움"));
        Settings.SetAiFill(true);
        QTRY_VERIFY(Controller->checked_.contains(0));
        QCOMPARE(View.WatermarkLabel().contains("AI로 채움"), !Slow);
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(1), 10000);
        Busy = false;
        View.GoTo(1);
        QTRY_COMPARE(View.presentedPage_, 1);
        QVERIFY(View.WatermarkLabel().contains("AI로 채움"));
        // 다음 장을 채우며 다시 재면 느린 판정이 풀리고, 건너뛴 장도 돌아왔을 때 마저 채운다.
        QTRY_VERIFY(Controller->Version(2) && !Filler->Slow());
        View.GoTo(0);
        QTRY_COMPARE(View.presentedPage_, 0);
        QTRY_VERIFY(View.WatermarkLabel().contains("AI로 채움"));
    }
    void watermarkExport()
    {
        QTemporaryDir Root, Config, Out;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        QVERIFY(StoreReaderMark(Config.filePath("comic-watermark-marks-v1.json"), Mark));
        for (int I = 0; I < 6; ++I) QVERIFY(ReaderPage(I, Mark).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(550, 720);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Single);
        View.show();
        auto *Controller = View.watermarks_;
        QTRY_VERIFY_WITH_TIMEOUT(Controller->Version(0), 10000);
        QTRY_VERIFY(!Controller->busy_ && !Controller->learning_);
        Controller->state_.excluded_.insert(Controller->identity(2));
        const auto Cleaner = View.WatermarkCleaner();
        QVERIFY(Cleaner);
        // 저장 창을 연 뒤에 바꾼 것은 이번 저장에 끼어들지 않는다.
        Controller->state_.excluded_.insert(Controller->identity(3));
        QList<ImageExportSource> Items;
        for (int I = 0; I < 6; ++I) Items << ImageBookExportSource(Book.Value(), I);
        auto Options = WatermarkExport(Out.path(), false);
        ImageExportJob Job(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Job));
        QCOMPARE(Job.Report().saved_, 6);
        QVERIFY(Job.Report().warnings_.isEmpty());
        const QRect Area(12, 8, 174, 78);
        for (int I = 0; I < 6; ++I)
        {
            const auto Source = ReaderPage(I, Mark), Clean = ReaderPage(I, Mark, false);
            const QImage Saved(Out.filePath(QString::number(I) + ".png"));
            QCOMPARE(Saved.size(), Source.size());
            QCOMPARE(MarkError(QImage(Root.filePath(QString::number(I) + ".png")), Source, Source.rect()), 0.); // 원본은 그대로
            const double Before = MarkError(Source, Clean, Area), After = MarkError(Saved, Clean, Area);
            if (I == 2) QCOMPARE(After, Before);
            else QVERIFY2(After < Before * .4, qPrintable(QString("page %1: %2 -> %3").arg(I).arg(Before).arg(After)));
        }
        // 화면에 보이는 보정과 화소가 같다.
        QTRY_VERIFY(Controller->Version(0));
        const auto Shown = Controller->Source(0, View.CurrentImage());
        QVERIFY(Shown.cacheKey() != View.CurrentImage().cacheKey());
        QCOMPARE(MarkError(QImage(Out.filePath("0.png")), Shown, Shown.rect()), 0.);
        // 두 쪽에 걸친 장면: 표식이 잘려 나가도 쪽 전체에서 찾아 고친 뒤 자른다.
        const QList<ImageScenePart> Parts{{Items[0], QRect(40, 0, 300, 70), QRectF(0, 0, 300, 70)}, {Items[1], QRect(40, 20, 300, 60), QRectF(0, 70, 300, 60)}};
        Options.folder_ = Out.filePath("scene");
        ImageExportJob Scene({ImageSceneExportSource(Parts)}, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Scene));
        QCOMPARE(Scene.Report().files_.size(), 1);
        const QImage Joined(Scene.Report().files_.first());
        QCOMPARE(Joined.size(), QSize(300, 130));
        const auto Expected = [&](int Page) { return QImage(Out.filePath(QString::number(Page) + ".png")); };
        QCOMPARE(MarkError(Joined.copy(0, 0, 300, 70), Expected(0).copy(40, 0, 300, 70), QRect(0, 0, 300, 70)), 0.);
        QCOMPARE(MarkError(Joined.copy(0, 70, 300, 60), Expected(1).copy(40, 20, 300, 60), QRect(0, 0, 300, 60)), 0.);
        // 고르지 않으면 원래 그림 그대로 저장한다.
        Options.watermark_ = false;
        Options.folder_ = Out.filePath("plain");
        ImageExportJob Off(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Off));
        QVERIFY(!Off.Cleaner());
        QCOMPARE(MarkError(QImage(Out.filePath("plain/0.png")), ReaderPage(0, Mark), {QPoint(), Mark.page_}), 0.);
        // 화면에서는 찾기만 해도 저장 창에서 고르면 고친다. 이 책의 보정을 해제했으면 까닭을 알린다.
        Controller->policy_ = 1;
        QVERIFY(View.WatermarkCleaner());
        Controller->state_.blocked_ = true;
        QString Reason;
        QVERIFY(!View.WatermarkCleaner(&Reason));
        QVERIFY(Reason.contains("해제"));
    }
    void watermarkExportPrivate()
    {
        QTemporaryDir Root;
        for (int I = 0; I < 5; ++I) QVERIFY(ReaderPage(I, ReaderMark(false)).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.SetPrivate(true);
        View.Load(Book.Value());
        QString Reason;
        QVERIFY(!View.WatermarkCleaner(&Reason));
        QVERIFY(Reason.contains("시크릿"));
    }
    void watermarkExportFill()
    {
        QTemporaryDir Root, Config, Out;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(true);
        for (int I = 0; I < 5; ++I) QVERIFY(ReaderPage(I, Mark).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageWatermarkCleaner::Rules Rules;
        Rules.marks_ = {Mark};
        const auto Cleaner = std::make_shared<ImageWatermarkCleaner>(Book.Value(), Rules);
        QList<ImageExportSource> Items;
        for (int I = 0; I < 5; ++I) Items << ImageBookExportSource(Book.Value(), I);
        std::atomic_int Calls = 0, Inside = 0;
        std::atomic_bool Fails = false, Overlap = false;
        const auto Filler = std::make_shared<ImageFiller>([&](auto, auto, auto Output) {
            ++Calls;
            if (Inside.fetch_add(1)) Overlap = true;
            QThread::msleep(20);
            --Inside;
            if (Fails) throw std::bad_alloc();
            std::fill(Output.begin(), Output.end(), .65f);
        });
        auto Options = WatermarkExport(Out.filePath("fill"), true);
        ImageExportJob Job(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Job, Filler));
        QCOMPARE(Job.Report().saved_, 5);
        QVERIFY(Job.Report().warnings_.isEmpty());
        QVERIFY(Calls.load() >= 5);
        QVERIFY(!Overlap.load()); // 여러 쪽을 나란히 고쳐도 장치는 한 번에 하나만 쓴다
        const QRect Area(12, 8, 174, 78);
        for (int I = 0; I < 5; ++I) QVERIFY(MarkError(QImage(Out.filePath(QString("fill/%1.png").arg(I))), ReaderPage(I, Mark), Area) > 3);
        // 채우지 못하면 되살린 데까지만 저장하고 알린다.
        Fails = true;
        Options.folder_ = Out.filePath("failed");
        ImageExportJob Failed(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Failed, Filler));
        QCOMPARE(Failed.Report().saved_, 5);
        QCOMPARE(Failed.Report().warnings_.size(), 5);
        QCOMPARE(Failed.Report().warnings_.first().error_, QStringLiteral("image-export-fill"));
        QVERIFY(ImageExportErrorText("image-export-fill").contains("AI"));
        // 채우기를 끄면 모델을 부르지 않는다. CBZ 도 같은 길로 간다.
        Calls = 0;
        Options.aiFill_ = false;
        Options.container_ = "cbz";
        Options.folder_ = Out.filePath("cbz");
        ImageExportJob Archive(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Archive, Filler));
        QCOMPARE(Calls.load(), 0);
        QCOMPARE(Archive.Report().saved_, 5);
        QVERIFY(Archive.Report().warnings_.isEmpty());
        // 채우다가 취소해도 곧 멈춘다.
        Fails = false;
        std::atomic_bool Started = false, Release = false;
        const auto Slow = std::make_shared<ImageFiller>([&](auto, auto, auto Output) {
            Started = true;
            for (int I = 0; I < 1000 && !Release; ++I) QThread::msleep(5);
            std::fill(Output.begin(), Output.end(), .65f);
        });
        Options = WatermarkExport(Out.filePath("cancelled"), true);
        ImageExportJob Cancelled(Items, Options, {}, "book", Cleaner);
        QSignalSpy Done(&Cancelled, &ImageExportJob::Finished);
        Cancelled.Start(Slow);
        QTRY_VERIFY(Started.load());
        Cancelled.Cancel();
        Release = true;
        QVERIFY(Done.count() || Done.wait(5000));
        QVERIFY(Cancelled.Report().cancelled_);
        QCOMPARE(Cancelled.Report().saved_, 0);
    }
    void watermarkExportLearns()
    {
        // 화면이 표식을 배우기 전에 저장해도 책 전체에서 스스로 배운다. 배운 것은 저장소에 적지 않는다.
        QTemporaryDir Root, Config, Out;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        for (int I = 0; I < 16; ++I) QVERIFY(ReaderPage(I, Mark, I != 4).save(Root.filePath(QString("%1.png").arg(I, 2, 10, QChar('0')))));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageWatermarkCleaner::Rules Rules;
        Rules.learn_ = true;
        const auto Cleaner = std::make_shared<ImageWatermarkCleaner>(Book.Value(), Rules);
        QList<ImageExportSource> Items;
        for (const int Page : {0, 4, 7}) Items << ImageBookExportSource(Book.Value(), Page);
        ImageExportJob Job(Items, WatermarkExport(Out.path(), false), {}, "book", Cleaner);
        QVERIFY(RunExport(Job));
        QCOMPARE(Job.Report().saved_, 3);
        const QRect Area(12, 8, 174, 78);
        for (const int Page : {0, 7})
        {
            const auto Clean = ReaderPage(Page, Mark, false);
            const double Before = MarkError(ReaderPage(Page, Mark), Clean, Area);
            const double After = MarkError(QImage(Out.filePath(QString("%1.png").arg(Page, 2, 10, QChar('0')))), Clean, Area);
            QVERIFY2(After < Before * .4, qPrintable(QString("page %1: %2 -> %3").arg(Page).arg(Before).arg(After)));
        }
        QCOMPARE(MarkError(QImage(Out.filePath("04.png")), ReaderPage(4, Mark, false), {QPoint(), Mark.page_}), 0.);
        QVERIFY(QDir(Config.path()).entryList({"comic-watermark*"}, QDir::Files).isEmpty());
    }
    void watermarkExportRepeatedStamp()
    {
        // 배운 표식이 없어도 가까운 쪽끼리 견주는 기존 방식을 그대로 쓴다. 화의 첫 장은 저절로 고치지 않는다.
        QTemporaryDir Root, Out;
        for (int I = 0; I < 6; ++I) QVERIFY(StampPage(I).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        const auto Cleaner = std::make_shared<ImageWatermarkCleaner>(Book.Value(), ImageWatermarkCleaner::Rules{});
        QList<ImageExportSource> Items;
        for (const int Page : {0, 3}) Items << ImageBookExportSource(Book.Value(), Page);
        ImageExportJob Job(Items, WatermarkExport(Out.path(), false), {}, "book", Cleaner);
        QVERIFY(RunExport(Job));
        QCOMPARE(MarkError(QImage(Out.filePath("0.png")), StampPage(0), {0, 0, 500, 720}), 0.);
        const QRect Area(0, 620, 100, 100);
        const double Before = MarkError(StampPage(3), StampPage(3, false), Area), After = MarkError(QImage(Out.filePath("3.png")), StampPage(3, false), Area);
        QVERIFY2(After < Before * .5, qPrintable(QString("%1 -> %2").arg(Before).arg(After)));
        // 허용한 프로필만 쓰기로 했으면 반복 로고는 건드리지 않는다.
        ImageWatermarkCleaner::Rules Allowed;
        Allowed.policy_ = 2;
        ImageExportJob Strict(Items, WatermarkExport(Out.filePath("allowed"), false), {}, "book", std::make_shared<ImageWatermarkCleaner>(Book.Value(), Allowed));
        QVERIFY(RunExport(Strict));
        QCOMPARE(MarkError(QImage(Out.filePath("allowed/3.png")), StampPage(3), {0, 0, 500, 720}), 0.);
        // 사용자가 쪽에 정한 패턴은 첫 장이어도 따른다.
        ImageWatermarkCleaner::Rules Fixed;
        Fixed.policy_ = 0;
        QList<QImage> Samples;
        for (int I = 0; I < 6; ++I) Samples << StampPage(I);
        Fixed.pages_[0] = watermark::LearnStamp(Samples, {});
        QVERIFY(Fixed.pages_[0].transmission_ || Fixed.pages_[0].badge_);
        Fixed.pages_[0].strength_ = 90;
        ImageExportJob Manual(Items, WatermarkExport(Out.filePath("manual"), false), {}, "book", std::make_shared<ImageWatermarkCleaner>(Book.Value(), Fixed));
        QVERIFY(RunExport(Manual));
        QVERIFY(MarkError(QImage(Out.filePath("manual/0.png")), StampPage(0, false), Area) < MarkError(StampPage(0), StampPage(0, false), Area) * .5);
        QCOMPARE(MarkError(QImage(Out.filePath("manual/3.png")), StampPage(3), {0, 0, 500, 720}), 0.);
    }
    void watermarkExportDialog()
    {
        QTemporaryDir Root, Config, Out;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(false);
        for (int I = 0; I < 6; ++I) QVERIFY(ReaderPage(I, Mark, I != 5).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageWatermarkCleaner::Rules Rules;
        Rules.marks_ = {Mark};
        const auto Drain = qScopeGuard([] { ImageUpscaler::Shared()->Pool()->waitForDone(); });
        const auto Input = [&](int Page, bool Allowed) {
            ImageExportInput Result;
            Result.book_ = true;
            Result.title_ = "book";
            Result.pages_ = Book.Value();
            Result.current_ = Page;
            Result.now_ = {ImageBookExportSource(Book.Value(), Page)};
            Result.folder_ = Out.path();
            if (Allowed) Result.cleaner_ = std::make_shared<ImageWatermarkCleaner>(Book.Value(), Rules);
            else Result.cleanerReason_ = "까닭";
            return Result;
        };
        {
            auto Stored = ImageExportOptions::FromJson({{"model", "none"}});
            Stored.Store();
            ImageExportDialog Dialog(Input(1, true), nullptr);
            Dialog.show();
            auto *Watermark = Dialog.findChild<QCheckBox *>("imageExport.watermark");
            auto *Fill = Dialog.findChild<QCheckBox *>("imageExport.aiFill");
            auto *Facts = Dialog.findChild<QLabel *>("imageExport.facts");
            auto *Warning = Dialog.findChild<QLabel *>("imageExport.warning");
            auto *Preview = Dialog.findChild<QWidget *>("imageExport.preview");
            QVERIFY(Watermark && Fill && Facts && Warning && Preview);
            QVERIFY(Watermark->isEnabled() && !Watermark->isChecked() && !Fill->isEnabled() && Fill->isChecked());
            QTRY_VERIFY(Facts->text().contains("480 × 640") && !Preview->property("busy").toBool());
            QVERIFY(!Facts->text().contains("워터마크"));
            const auto Side = [&](int Index) {
                const auto Image = Preview->grab().toImage();
                return Image.copy(Index * Image.width() / 2, 0, Image.width() / 2, Image.height() - 40);
            };
            auto *Save = [&] { for (auto *Button : Dialog.findChildren<QPushButton *>()) if (Button->text().startsWith("저장(")) return Button; return static_cast<QPushButton *>(nullptr); }();
            QVERIFY(Save && Save->isEnabled());
            // 모델이 없으면 저장을 막고, 채우기를 끄면 바로 풀린다고 알린다.
            Watermark->click();
            QVERIFY(Fill->isEnabled());
            if (ImageUpscaleRuntime::FillModel().Current() != ImageUpscaleRuntime::State::Ready)
            {
                QVERIFY(!Save->isEnabled());
                QVERIFY(Warning->text().contains("AI로 채우기를 끄면"));
                Fill->click();
                QVERIFY(Save->isEnabled() && Warning->text().isEmpty());
            }
            QTRY_VERIFY2_WITH_TIMEOUT(Facts->text().contains("워터마크 · 1곳 보정"), qPrintable(Facts->text()), 10000);
            QTRY_VERIFY(!Preview->property("busy").toBool());
            // '지금' 칸은 원본, '변환 뒤' 칸은 고친 그림이다. 표식이 있는 자리로 저절로 옮겨 간다.
            QTRY_VERIFY(Side(0) != Side(1));
            Watermark->click();
            QTRY_VERIFY(!Facts->text().contains("워터마크"));
            Watermark->click();
            QVERIFY(Facts->text().contains("워터마크 · 1곳 보정")); // 다시 켜면 앞서 고친 그림을 바로 쓴다
            Dialog.findChild<QLineEdit *>("imageExport.folder")->setText(Out.path());
            Save->click();
            QVERIFY(!Dialog.isVisible());
            QVERIFY(Dialog.Options().watermark_ && Dialog.Cleaner());
        }
        QVERIFY(ImageExportOptions::Load().watermark_);
        const bool Fill = ImageExportOptions::Load().aiFill_;
        {
            // 표식이 없는 쪽
            ImageExportDialog Dialog(Input(5, true), nullptr);
            Dialog.show();
            auto *Facts = Dialog.findChild<QLabel *>("imageExport.facts");
            QVERIFY(Dialog.findChild<QCheckBox *>("imageExport.watermark")->isChecked());
            QTRY_VERIFY2_WITH_TIMEOUT(Facts->text().contains("이 쪽에는 보정할 것이 없음"), qPrintable(Facts->text()), 10000);
        }
        {
            // 고칠 수 없는 책: 까닭을 보이고, 지난 선택은 지킨다.
            ImageExportDialog Dialog(Input(1, false), nullptr);
            Dialog.show();
            auto *Watermark = Dialog.findChild<QCheckBox *>("imageExport.watermark");
            QVERIFY(!Watermark->isEnabled() && !Watermark->isChecked());
            QCOMPARE(Watermark->toolTip(), QStringLiteral("까닭"));
            QVERIFY(!Dialog.Options().watermark_);
            Dialog.findChild<QLineEdit *>("imageExport.folder")->setText(Out.path());
            auto *Save = [&] { for (auto *Button : Dialog.findChildren<QPushButton *>()) if (Button->text().startsWith("저장(")) return Button; return static_cast<QPushButton *>(nullptr); }();
            QTRY_VERIFY(Save->isEnabled());
            Save->click();
        }
        QVERIFY(ImageExportOptions::Load().watermark_);
        QCOMPARE(ImageExportOptions::Load().aiFill_, Fill);
        // 고치는 동안 창을 닫아도 된다.
        for (int I = 0; I < 5; ++I)
        {
            ImageExportDialog Dialog(Input(I, true), nullptr);
            Dialog.show();
            QTest::qWait(I * 15);
        }
        AppSettings Settings;
        Settings.remove("imageView/export");
        Settings.sync();
    }
    void watermarkCancelAndSkip()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mark = ReaderMark(true);
        QVERIFY(StoreReaderMark(Config.filePath("comic-watermark-marks-v1.json"), Mark));
        const auto Source = ReaderPage(0, Mark);
        for (int I = 0; I < 3; ++I) QVERIFY(Source.save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        std::atomic_bool Started = false, Release = false;
        const auto Filler = std::make_shared<ImageFiller>([&](auto, auto, auto Output) {
            Started = true;
            for (int I = 0; I < 1000 && !Release; ++I) QThread::msleep(5);
            std::fill(Output.begin(), Output.end(), .65f);
        });
        const auto Upscaler = ImageUpscaler::Shared();
        const auto Drain = qScopeGuard([&] { Release = true; Upscaler->Pool()->waitForDone(); });
        ImageReadingView View;
        auto *Controller = View.watermarks_;
        Controller->ready_ = [] { return true; };
        Controller->filler_ = Filler;
        View.resize(550, 720);
        View.Load(Book.Value(), Source);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_VERIFY(Started.load());
        const auto Token = Controller->pageStop_.get_token();
        QVERIFY(Controller->WaitForPage(0));
        QTRY_VERIFY_WITH_TIMEOUT(!Controller->WaitForPage(0), 2500);
        View.GoTo(2);
        QVERIFY(Token.stop_requested());
        Release = true;
        QTRY_VERIFY(Controller->Version(2));
        QVERIFY(!Controller->Version(0));
    }
    void watermarkReadingFlow()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Store = Config.filePath("comic-watermarks-v1.json");
        auto Original = Picture(Qt::white, {480, 720});
        for (int Y = 645; Y < 695; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Original.setPixelColor(X, Y, QColor(203, 203, 203));
        for (int I = 0; I < 7; ++I)
        {
            auto Page = Original.copy();
            Page.setPixelColor(300, 100 + I, Qt::black);
            QVERIFY(Page.save(Root.filePath(QString::number(I) + ".png")));
        }
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(940, 630);
        View.SetPrivate(true);
        View.Load(Book.Value(), Original);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 0);
        const auto Before = View.CurrentImage();
        const auto Pos = View.State()["relative"].toDouble();
        QVERIFY(View.RunCommand("image.watermarkReview"));
        auto *Panel = View.findChild<QDialog *>("watermarkReview");
        QVERIFY(Panel);
        QVERIFY(!Panel->findChild<QCheckBox *>("watermarkSave")->isEnabled());
        int I = 0;
        for (int V : {8, 642, 68, 56})
            Panel->findChild<QSpinBox *>("watermarkCoord" + QString::number(I++))->setValue(V);
        auto *Apply = Panel->findChild<QPushButton *>("watermarkApply");
        QTRY_VERIFY(Apply->isEnabled());
        auto *Compare = Panel->findChild<QPushButton *>("watermarkCompare");
        QTest::mousePress(Compare, Qt::LeftButton);
        QTest::mouseRelease(Compare, Qt::LeftButton);
        QCOMPARE(View.State()["relative"].toDouble(), Pos);
        Apply->click();
        QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
        QCOMPARE(View.CurrentImage(), Before);
        QVERIFY(View.RunCommand("image.watermarkToggle"));
        QVERIFY(View.WatermarkLabel().contains("중지"));
        QVERIFY(View.RunCommand("image.watermarkToggle"));
        QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
        QVERIFY(View.RunCommand("image.watermarkExclude"));
        QVERIFY(!View.WatermarkLabel().contains("적용"));
        View.RunCommand("image.watermarkUndo");
        QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
        QVERIFY(!QFile::exists(Store));
        View.SetPrivate(false);
        QVERIFY(!View.WatermarkLabel().contains("적용"));
        View.SetMode(ImageReadingView::Comic);
        View.SetCover(false);
        View.SetRightToLeft(true);
        QTRY_COMPARE(View.State()["presentedLastPage"].toInt(), 1);
        std::unique_ptr<QMenu> Left(View.CreateContextMenu(nullptr, QPoint(200, 240)));
        auto *Region = Left->findChild<QAction *>("watermark.region");
        QVERIFY(Region && Region->isEnabled());
        Region->trigger();
        QTRY_VERIFY(View.findChild<QDialog *>("watermarkReview"));
        auto *Other = View.findChild<QDialog *>("watermarkReview");
        QVERIFY(Other->windowTitle().contains("2장"));
        Other->reject();
        std::unique_ptr<QMenu> Gap(View.CreateContextMenu(nullptr, QPoint(0, 0)));
        QVERIFY(!Gap->findChild<QAction *>("watermark.region")->isEnabled());
        View.GoTo(4);
        Region->trigger();
        QTRY_COMPARE(View.State()["presentedPage"].toInt(), 4);
        QVERIFY(!View.findChild<QDialog *>("watermarkReview"));
        View.SetMode(ImageReadingView::Webtoon);
        QTRY_VERIFY(View.HasPresentationImage() && View.State()["presentedPage"].toInt(-1) == View.State()["page"].toInt());
        View.RunCommand("image.watermarkReview");
        QTRY_VERIFY(View.findChild<QDialog *>("watermarkReview"));
        View.Cancel();
        QTRY_VERIFY(!View.findChild<QDialog *>("watermarkReview"));
    }
    void watermarkChapterScope_data()
    {
        QTest::addColumn<int>("Policy");
        QTest::addColumn<bool>("Multiple");
        QTest::newRow("manual") << 0 << true;
        QTest::newRow("suggest") << 1 << true;
        QTest::newRow("single") << 1 << false;
    }
    void watermarkChapterScope()
    {
        QFETCH(int, Policy);
        QFETCH(bool, Multiple);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", Policy);
        Settings.sync();
        const auto Blank = Picture(Qt::white, {480, 720});
        auto Source = Blank.copy();
        for (int Y = 645; Y < 695; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Source.setPixel(X, Y, qRgb(203, 203, 203));
        for (int I = 0; I < 30; ++I)
            QVERIFY((I == 19 ? Blank : Source).save(Root.filePath(QString("%1.png").arg(I, 2, 10, QChar('0')))));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        Book.Value()->chapterStarts_ = {0, 23};
        ImageReadingView View;
        View.resize(620, 760);
        View.Load(Book.Value(), Source, 2);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 2);
        std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
        auto *Region = Menu->findChild<QAction *>("watermark.region");
        QVERIFY(Region && Region->isEnabled());
        Region->trigger();
        QTRY_VERIFY(View.findChild<QDialog *>("watermarkReview"));
        auto *Panel = View.findChild<QDialog *>("watermarkReview");
        QVERIFY(Panel);
        auto *Scope = Panel->findChild<QCheckBox *>("watermarkScope");
        QVERIFY(Scope && Scope->isChecked());
        Scope->setChecked(Multiple);
        int I = 0;
        for (int V : {8, 642, 68, 56})
            Panel->findChild<QSpinBox *>("watermarkCoord" + QString::number(I++))->setValue(V);
        auto *Apply = Panel->findChild<QPushButton *>("watermarkApply");
        QTRY_VERIFY(Apply->isEnabled());
        Apply->click();
        QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
        // Beyond the review panel's twelve-page sampling radius.
        View.GoTo(18);
        QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 18);
        if (Multiple)
        {
            QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
            QVERIFY(View.WatermarkStatus().contains("이번 화"));
            View.GoTo(19);
            QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 19);
            QTRY_VERIFY(View.WatermarkStatus().contains(" · "));
            QVERIFY(!View.WatermarkLabel().contains("적용"));
            View.GoTo(26);
            QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 26);
            if (Policy)
                QTRY_VERIFY(View.WatermarkStatus().contains(" · "));
            QVERIFY(!View.WatermarkLabel().contains("적용"));
            View.GoTo(18);
            QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
            QVERIFY(View.RunCommand("image.watermarkUndo"));
            QVERIFY(!View.WatermarkLabel().contains("적용"));
            View.GoTo(20);
            QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 20);
            if (Policy)
                QTRY_VERIFY(View.WatermarkStatus().contains(" · "));
        }
        else
            QTRY_VERIFY(View.WatermarkStatus().contains(" · "));
        QVERIFY(!View.WatermarkLabel().contains("적용"));
    }
    void watermarkRoundBadge()
    {
        using namespace watermark;
        const auto Page = BadgePage(0);
        const auto Peer = BadgePage(1);
        const auto Other = BadgePage(2);
        const auto Blank = Picture(Qt::white, Page.size());
        auto Rule = LearnStamp({Page, Peer, Other});
        QVERIFY(Rule.badge_);
        QVERIFY(Check(Page, Rule).safe_);
        QVERIFY(!LearnStamp({Page, Peer, Peer}).badge_);
        QVERIFY(!LearnStamp({Blank, Peer, Other}).badge_);
        QVERIFY(!Check(Blank, Rule).safe_);
        QVERIFY(!Check(BadgePage(0, true, false), Rule).safe_);
        QVERIFY(!Check(BadgePage(0, false, true), Rule).safe_);
        QVERIFY(!Check(Page.flipped(Qt::Horizontal), Rule).safe_);
        std::stop_source Stop;
        Stop.request_stop();
        QVERIFY(!LearnStamp({Page, Peer, Other}, Stop.get_token()).badge_);
        Rule.strength_ = 100;
        Rule.id_ = "round";
        Rule.name_ = "Round";
        Rule = Pattern::Decode(Rule.Encode());
        QVERIFY(Rule.badge_);
        const auto Out = Display(Page, Rule);
        QCOMPARE(Out.pixel(590, 946), Page.pixel(590, 946));
        QCOMPARE(Out.pixelColor(710, 990), QColor(Qt::white));
        QCOMPARE(Out.pixelColor(588, 1014), QColor(Qt::white));
        QCOMPARE(Out.pixelColor(615, 1014), QColor(Qt::black));
        QCOMPARE(Out.pixel(100, 100), Page.pixel(100, 100));
        Rule.protect_ = QRect(700, 986, 20, 24);
        QCOMPARE(Display(Page, Rule).copy(Rule.protect_), Page.copy(Rule.protect_));
    }
    void watermarkLettering()
    {
        using namespace watermark;
        const auto Source = LetteringPage(0);
        const auto Left = LetteringPage(1, true, false);
        const auto Blank = LetteringPage(2, false, false);
        auto Rule = LearnLettering({Source, Left, LetteringPage(3)});
        QVERIFY(Rule.ungas_);
        const auto Small = Left.scaledToWidth(536, Qt::SmoothTransformation);
        const auto Next = LetteringPage(4).scaledToWidth(620, Qt::SmoothTransformation);
        QVERIFY(LearnLettering({Source, Small, Next}).ungas_);
        QVERIFY(Check(Small, Rule).safe_);
        QVERIFY(!LearnLettering({Source, Source, Source}).ungas_);
        QVERIFY(!LearnLettering({Blank, Source, Left}).ungas_);
        QVERIFY(!Check(Blank, Rule).safe_);
        QVERIFY(!Check(Picture(Qt::black, Source.size()), Rule).safe_);
        QVERIFY(!Check(Source.flipped(Qt::Horizontal), Rule).safe_);
        Rule.strength_ = 100;
        Rule.id_ = "letters";
        Rule.name_ = "letters";
        QVERIFY(Pattern::Decode(Rule.Encode()).ungas_);
        const auto Out = Display(Source, Rule);
        QCOMPARE(Out.pixelColor(5, 7), QColor(Qt::white));
        QCOMPARE(Out.pixelColor(718, 94), QColor(Qt::white));
        QCOMPARE(Out.pixel(120, 52), Source.pixel(120, 52));
        Rule.protect_ = QRect(4, 5, 5, 10);
        QCOMPARE(Display(Source, Rule).pixel(5, 7), Source.pixel(5, 7));
        auto Line = Left.copy();
        Line.setPixelColor(718, 94, Qt::black);
        QCOMPARE(Display(Line, Rule).pixel(718, 94), Line.pixel(718, 94));
        auto Mixed = Source.copy();
        Mixed.setPixelColor(718, 94, Qt::black);
        QCOMPARE(Display(Mixed, Rule).pixel(718, 94), Mixed.pixel(718, 94));
    }
    void watermarkStudiedBook()
    {
        // 책을 다 배웠으면 가까운 몇 장에서 어림한 로고로는 고치지 않는다.
        const QList<QImage> Samples{StampPage(2), StampPage(0), StampPage(1), StampPage(3)};
        for (const bool Studied : {false, true})
        {
            watermark::RepairTask Task;
            Task.image_ = Samples.first();
            Task.original_ = Task.image_.size();
            Task.scan_ = true;
            Task.policy_ = 3;
            Task.studied_ = Studied;
            Task.samples_ = Samples;
            const auto Out = watermark::RepairPage(Task, {});
            QCOMPARE(Out.rule_.transmission_ != 0, !Studied);
            QCOMPARE(Out.display_.isNull(), Studied);
        }
    }
    void watermarkBuiltInLogo()
    {
        // 배운 표식이 없어도 이름을 아는 로고는 한 장만 보고 고친다. 사용자가 끄면 그대로 둔다.
        const auto &Data = Sites[0];
        const auto Ink = QImage::fromData(QByteArray::fromBase64(Data.pattern_));
        const auto Clean = ReaderPage(3, ReaderMark(false), false).scaled(900, 1200);
        auto Page = Clean;
        const QPoint At(qRound(Data.x_ - Ink.width() / 2.), qRound(1200 - (1286 - Data.y_) - Ink.height() / 2.));
        QPainter(&Page).drawImage(At, Ink);
        const auto Area = QRect(At, Ink.size()).intersected(Page.rect());
        watermark::RepairTask Task;
        Task.image_ = Page;
        Task.original_ = Page.size();
        Task.scan_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Page};
        Task.Use({}, {});
        const auto Out = watermark::RepairPage(Task, {});
        QVERIFY(!Out.display_.isNull());
        QCOMPARE(Out.recognized_.size(), 1);
        const auto Before = MarkError(Page, Clean, Area), After = MarkError(Out.display_, Clean, Area);
        QVERIFY2(Before > 10 && After < .35 * Before, qPrintable(QString("%1 -> %2").arg(Before).arg(After)));
        Task.Use({}, {{Out.recognized_.first(), false}});
        QVERIFY(watermark::RepairPage(Task, {}).display_.isNull());
        Task.Use({}, {});
        Task.policy_ = 2;
        QVERIFY(watermark::RepairPage(Task, {}).display_.isNull());
    }
    void watermarkRepeatedStamp()
    {
        using namespace watermark;
        const auto Target = StampPage(2);
        const auto Original = StampPage(2, false);
        const QList<QImage> Samples{Target, StampPage(0), StampPage(1), StampPage(3)};
        auto Rule = LearnStamp(Samples);
        QCOMPARE(Rule.transmission_, 209);
        QCOMPARE(Rule.area_, QRect(0, 620, 100, 100));
        QVERIFY(Check(Target, Rule).safe_);
        QVERIFY(!Check(Original, Rule).safe_);
        QVERIFY(!Check(Picture(Qt::white, Target.size()), Rule).safe_);
        QVERIFY(!Check(Picture(Qt::black, Target.size()), Rule).safe_);
        QVERIFY(!LearnStamp({Target, Samples[1], Samples[1]}).transmission_);
        std::stop_source Stop;
        Stop.request_stop();
        QVERIFY(!LearnStamp(Samples, Stop.get_token()).transmission_);
        Rule.strength_ = 100;
        const auto Corrected = Display(Target, Rule);
        for (int Y = 620; Y < 720; ++Y)
            for (int X = 0; X < 100; ++X)
                QVERIFY(qAbs(qGreen(Corrected.pixel(X, Y)) - qGreen(Original.pixel(X, Y))) <= 1);
        QCOMPARE(Corrected.pixel(100, 630), Target.pixel(100, 630));
        Rule.protect_ = QRect(10, 622, 20, 20);
        QCOMPARE(Display(Target, Rule).copy(Rule.protect_), Target.copy(Rule.protect_).convertToFormat(QImage::Format_ARGB32));
        Rule.id_ = "repeat";
        Rule.name_ = "Repeat";
        QCOMPARE(Pattern::Decode(Rule.Encode()).transmission_, 209);
    }
    void watermarkStampModes_data()
    {
        QTest::addColumn<int>("Policy");
        QTest::addColumn<int>("Kind");
        QTest::newRow("suggest") << 1 << 0;
        QTest::newRow("profiles-only") << 2 << 0;
        QTest::newRow("repeated") << 3 << 0;
        QTest::newRow("letters-suggest") << 1 << 1;
        QTest::newRow("letters-profiles-only") << 2 << 1;
        QTest::newRow("letters-repeated") << 3 << 1;
        QTest::newRow("badge-suggest") << 1 << 2;
        QTest::newRow("badge-profiles-only") << 2 << 2;
        QTest::newRow("badge-repeated") << 3 << 2;
    }
    void watermarkStampModes()
    {
        QFETCH(int, Policy);
        QFETCH(int, Kind);
        const bool Letters = Kind == 1;
        const auto Frame = [=](int I) { return Kind == 2 ? BadgePage(I) : Letters ? LetteringPage(I) : StampPage(I); };
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", Policy);
        Settings.sync();
        for (int I = 0; I < 8; ++I)
            QVERIFY(Frame(I).save(Root.filePath(QString::number(I) + ".png")));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        const auto Source = Frame(2);
        if (Letters)
        {
            const auto A = ReadImagePage(Book.Value(), 1, {}, {}, {}, {620, 760});
            const auto B = ReadImagePage(Book.Value(), 3, {}, {}, {}, {620, 760});
            QVERIFY(A.HasValue() && B.HasValue());
            QVERIFY2(watermark::LearnLettering({Source, A.Value().image_, B.Value().image_}).ungas_,
                     qPrintable(QString("Preview width %1").arg(A.Value().image_.width())));
        }
        ImageReadingView View;
        View.watermarks_->ready_ = [] { return true; };
        View.watermarks_->filler_ = QuickFiller();
        View.resize(620, 760);
        View.Load(Book.Value(), Source, 2);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 2);
        if (Policy == 3)
        {
            // 이름을 아는 글자는 AI 로 채우므로 문구가 다르다.
            const auto Applied = [&] {
                const auto Text = View.WatermarkLabel();
                return View.watermarks_->Version(2) && (Text.contains("적용") || (Letters && Text.contains("AI로 채움")));
            };
            QTRY_VERIFY(Applied());
            View.RunCommand("image.watermarkExclude");
            QVERIFY(!View.watermarks_->Version(2) && !View.WatermarkLabel().contains("적용"));
            View.RunCommand("image.watermarkUndo");
            QTRY_VERIFY(Applied());
            View.SetPrivate(true);
            QVERIFY(!View.watermarks_->Version(2) && !View.WatermarkLabel().contains("적용"));
        }
        else
        {
            QTRY_VERIFY(View.WatermarkLabel().contains("확인"));
            QVERIFY(!View.WatermarkLabel().contains("적용"));
        }
        QCOMPARE(View.CurrentImage(), Source);
    }
    void watermarkLearnedFirst()
    {
        // 기존 방식이 스스로 찾은 로고와 배운 표식이 겹치면 책 전체에서 배운 쪽만 쓴다.
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        for (int I = 0; I < 8; ++I) QVERIFY(BadgePage(I).save(Root.filePath(QString::number(I) + ".png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        const auto Source = BadgePage(2), Original = BadgePage(2, false, false);
        QVERIFY(watermark::LearnStamp({Source, BadgePage(0), BadgePage(1), BadgePage(3)}).badge_);
        ImageReadingView View;
        auto *Controller = View.watermarks_;
        View.resize(620, 760);
        View.Load(Book.Value(), Source, 2);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!Controller->marks_.isEmpty() && !Controller->learning_, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(View.WatermarkStatus().contains("배운 표식이 같은 자리를 되살림"), 10000);
        QVERIFY(Controller->Version(2) && !Controller->state_.automatic_.contains(2) && !Controller->proposals_.contains(2));
        const auto Shown = Controller->Source(2, Source);
        qint64 Before = 0, After = 0;
        for (int Y = 944; Y < 1078; ++Y)
            for (int X = 600; X < 748; ++X)
            {
                Before += qAbs(qGray(Source.pixel(X, Y)) - qGray(Original.pixel(X, Y)));
                After += qAbs(qGray(Shown.pixel(X, Y)) - qGray(Original.pixel(X, Y)));
            }
        QVERIFY2(After * 5 < Before, qPrintable(QString("%1 -> %2").arg(Before).arg(After)));
    }
    void watermarkVolumePolicy()
    {
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto First = Root.filePath("Series 12권"), Second = Root.filePath("Series 13권");
        for (const auto &Dir : {First, Second})
        {
            QVERIFY(QDir().mkpath(Dir));
            for (int I = 0; I < 8; ++I)
            {
                auto Page = Picture(Qt::white, {I % 2 ? 840 : 827, 1200});
                QPainter Draw(&Page);
                Draw.drawImage(0, 0, LetteringPage(I));
                Draw.end();
                QVERIFY(Page.save(Dir + QString("/%1.png").arg(I)));
            }
        }
        const auto Book = OpenImageBook(First);
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.watermarks_->ready_ = [] { return true; };
        View.watermarks_->filler_ = QuickFiller();
        View.resize(1450, 910);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Comic);
        View.SetRightToLeft(true);
        View.SetCover(false);
        View.GoTo(2);
        View.show();
        QTRY_COMPARE(View.State()["presentedLastPage"].toInt(), 3);
        const auto Policy = [&](int Id, bool Select = false) {
            std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
            auto *Action = Menu->findChild<QAction *>("watermark.policy." + QString::number(Id));
            if (!Action || !Action->isEnabled())
                return false;
            if (Select)
                Action->trigger();
            return Action->isChecked();
        };
        const auto Applied = [&] { return int(View.watermarks_->Version(2) != 0) + int(View.watermarks_->Version(3) != 0); };
        QVERIFY(Policy(3));
        QTRY_COMPARE(Applied(), 2);
        View.RunCommand("image.watermarkExclude");
        QTRY_COMPARE(Applied(), 1);
        View.OpenVolume(1);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["book"].toString(), Second, 20000);
        View.SetMode(ImageReadingView::Comic);
        View.SetRightToLeft(true);
        View.GoTo(2);
        QTRY_COMPARE(View.State()["presentedLastPage"].toInt(), 3);
        QVERIFY(Policy(3));
        QTRY_COMPARE(Applied(), 2);
        QVERIFY(Policy(0, true));
        View.OpenVolume(-1);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["book"].toString(), First, 20000);
        QVERIFY(Policy(0));
        View.Load(Book.Value());
        QVERIFY(Policy(3));
        AppSettings Settings;
        QCOMPARE(Settings.value("imageView/watermark/policy").toInt(), 3);
        Settings.setValue("imageView/watermark/policy", 1);
        Settings.sync();
        View.Load(Book.Value());
        QVERIFY(Policy(1));
    }
    void toonFooterFindsItsPlace_data()
    {
        QTest::addColumn<int>("Layout"); QTest::addColumn<QPointF>("Shift"); QTest::addColumn<double>("Size"); QTest::addColumn<int>("Width");
        QTest::newRow("home") << 0 << QPointF() << 1. << 700;
        QTest::newRow("moved") << 1 << QPointF(1.4, -.9) << .993 << 700;
        QTest::newRow("far") << 2 << QPointF(-3.5, 1.5) << .99 << 700;
        QTest::newRow("large") << 1 << QPointF(-1.3, 1.2) << 1.006 << 1100;
    }
    void toonFooterFindsItsPlace()
    {
        // 같은 바닥글이라도 책마다 조금 옮겨지고 크기가 다르다. 정해진 자리에서 빼면 글자 윤곽이 돋을새김처럼 남는다.
        QFETCH(int, Layout); QFETCH(QPointF, Shift); QFETCH(double, Size); QFETCH(int, Width);
        const int Height = Width * 10 / 7;
        QList<QImage> Clean, Marked;
        QRect Area;
        for (int I = 0; I < 3; ++I)
        {
            QImage Page(Width, Height, QImage::Format_RGB32);
            Page.fill(Qt::white);
            QPainter Pen(&Page);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.fillRect(Width / 2, Height * 3 / 4, Width / 5, Height / 5, QColor(70, 70, 70));
            Pen.setPen(QPen(Qt::black, 2));
            for (int N = 0; N < 6; ++N) Pen.drawLine(30 + N * Width / 7, Height / 2 + I * 20, 90 + N * Width / 8 + I * 13, Height - 4);
            Pen.end();
            Clean << Page;
            Area = toon::Stamp(Page, Layout, Shift, Size);
            Marked << Page;
        }
        auto Rule = watermark::LearnLettering(Marked);
        QVERIFY(Rule.toon_);
        QVERIFY(!watermark::LearnLettering(Clean).toon_);
        Rule.strength_ = 100;
        for (int I = 0; I < 3; ++I)
        {
            QVERIFY(watermark::Check(Marked[I], Rule).safe_);
            const auto Out = watermark::Display(Marked[I], Rule).convertToFormat(QImage::Format_RGB32);
            const auto Before = toon::Error(Marked[I], Clean[I], Area), After = toon::Error(Out, Clean[I], Area);
            QVERIFY2(Before > 20 && After < 3, qPrintable(QString("%1 -> %2").arg(Before).arg(After)));
            QCOMPARE(Out.copy(0, 0, Width, Area.top() - 8), Marked[I].copy(0, 0, Width, Area.top() - 8));
        }
    }
    void toonFooterKnowsItsVeil()
    {
        // 문구 뒤의 옅은 흰 띠는 흰 쪽에서 배운 표식으로는 알 수 없다. 색이 있거나 검은 쪽에서도 내장 문구로 자국 없이 지운다.
        const auto Art = [](int I, QColor Paper) {
            QImage Page(700, 1000, QImage::Format_RGB32);
            Page.fill(Paper);
            QPainter Pen(&Page);
            Pen.setRenderHint(QPainter::Antialiasing);
            Pen.setPen(QPen(QColor(40, 40, 40), 3));
            Pen.drawRect(40, 60, 620, 700);
            Pen.drawLine(60, 120 + I * 23, 640, 180 + I * 31);
            Pen.drawEllipse(QPoint(120 + I * 37 % 460, 300 + I * 53 % 300), 60, 40);
            Pen.end();
            return Page;
        };
        QList<watermark::MarkSample> Book;
        for (int I = 0; I < 16; ++I)
        {
            auto Page = Art(I, Qt::white);
            toon::Stamp(Page, 1, QPointF(1.4, -.9), .993);
            Book.append({I, Page, Page.size()});
        }
        const auto Marks = watermark::LearnMarks(Book, {}, {});
        QVERIFY(!Marks.isEmpty());
        for (const QColor Paper : {QColor(Qt::white), QColor(246, 173, 0), QColor(20, 18, 18)})
        {
            const auto Clean = Art(3, Paper);
            auto Page = Clean;
            const auto Area = toon::Stamp(Page, 1, QPointF(1.4, -.9), .993);
            for (const bool Neighbours : {false, true})
            {
                watermark::RepairTask Task;
                Task.image_ = Page;
                Task.original_ = Page.size();
                Task.scan_ = true;
                Task.policy_ = 3;
                Task.samples_ = {Page};
                if (Neighbours) Task.samples_ << Book[5].image_ << Book[6].image_;
                Task.Use(Marks, {});
                const auto Out = watermark::RepairPage(Task, {});
                const auto Name = QString("%1 %2 %3").arg(Paper.name()).arg(Neighbours).arg(Out.reason_);
                // 검은 바탕에서는 배운 표식이 이 쪽에서 확인되지 않을 수 있다. 그때는 곁의 쪽이 있어야 되풀이를 안다.
                if (!Neighbours && Out.recognized_.isEmpty()) continue;
                QVERIFY2(Out.rule_.toon_ && Out.automatic_ && Out.holes_.isEmpty() && !Out.display_.isNull(), qPrintable(Name));
                const auto After = toon::Error(Out.display_, Clean, Area);
                QVERIFY2(toon::Error(Page, Clean, Area) > 15 && After < 5, qPrintable(Name + QString(" %1").arg(After)));
                // 띠가 끝나는 줄에 밝거나 어두운 선이 남지 않는다.
                const auto Rim = toon::Rim(Out.display_, Clean, Area);
                QVERIFY2(Rim < 16, qPrintable(Name + QString(" rim %1").arg(Rim)));
            }
        }
        // 문구가 없는 쪽은 그대로 둔다.
        watermark::RepairTask Task;
        Task.image_ = Art(3, Qt::white);
        Task.original_ = Task.image_.size();
        Task.scan_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Task.image_, Book[5].image_, Book[6].image_};
        Task.Use(Marks, {});
        QVERIFY(watermark::RepairPage(Task, {}).display_.isNull());
    }
    void toonFooterOnOnePage_data()
    {
        QTest::addColumn<QColor>("Paper"); QTest::addColumn<double>("Depth");
        QTest::newRow("white") << QColor(Qt::white) << 1.;
        QTest::newRow("pale") << QColor(Qt::white) << .92;
        QTest::newRow("deep") << QColor(Qt::white) << 1.2;
        QTest::newRow("beige strip") << QColor(226, 214, 190) << 1.1;
        QTest::newRow("gray strip") << QColor(188, 188, 188) << .9;
    }
    void toonFooterOnOnePage()
    {
        // 아직 배운 것이 없는 책의 첫 쪽에서도 지운다. 책마다 짙기가 다르고, 색 띠 위에서는 어두운 자국도 밝은 자국도 남기지 않는다.
        QFETCH(QColor, Paper); QFETCH(double, Depth);
        QImage Clean(700, 1000, QImage::Format_RGB32);
        Clean.fill(Qt::white);
        QPainter Pen(&Clean);
        Pen.setRenderHint(QPainter::Antialiasing);
        Pen.fillRect(0, 930, 700, 70, Paper);
        Pen.setPen(QPen(QColor(40, 40, 40), 3));
        Pen.drawRect(40, 60, 620, 700);
        Pen.drawEllipse(QPoint(300, 400), 160, 110);
        Pen.end();
        auto Page = Clean;
        const auto Area = toon::Stamp(Page, 1, QPointF(1.4, -.9), .993);
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
            for (int X = Area.left(); X <= Area.right(); ++X) {
                const auto A = Clean.pixel(X, Y), B = Page.pixel(X, Y);
                const auto Mix = [&](int From, int To) { return qBound(0, qRound(From + (To - From) * Depth), 255); };
                Page.setPixel(X, Y, qRgb(Mix(qRed(A), qRed(B)), Mix(qGreen(A), qGreen(B)), Mix(qBlue(A), qBlue(B))));
            }
        watermark::RepairTask Task;
        Task.image_ = Page;
        Task.original_ = Page.size();
        Task.scan_ = Task.first_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Page};
        const auto Out = watermark::RepairPage(Task, {});
        QVERIFY2(Out.rule_.toon_ && Out.automatic_ && Out.holes_.isEmpty() && !Out.display_.isNull(), qPrintable(Out.reason_));
        int Dark = 0, Light = 0;
        for (int Y = Area.top() - 2; Y <= qMin(999, Area.bottom() + 2); ++Y)
            for (int X = Area.left() - 2; X <= Area.right() + 2; ++X) {
                const int D = qGreen(Out.display_.pixel(X, Y)) - qGreen(Clean.pixel(X, Y));
                Dark = qMax(Dark, -D);
                Light = qMax(Light, D);
            }
        QVERIFY2(Dark <= 6 && Light <= 6, qPrintable(QString("dark %1 light %2").arg(Dark).arg(Light)));
        // 문구가 없는 쪽은 한 화소도 바꾸지 않는다.
        Task.image_ = Clean;
        Task.samples_ = {Clean};
        QVERIFY(watermark::RepairPage(Task, {}).display_.isNull());
    }
    void toonFooterOnNoisyPaper()
    {
        // 훑은 종이를 JPEG 으로 담으면 고른 바탕도 조금씩 흔들리고, 문구를 빼는 동안 그 흔들림이 커진다.
        // 고른 종이로 알아보고 획을 남기지 않는다.
        QImage Clean(700, 1000, QImage::Format_RGB32);
        Clean.fill(QColor(228, 228, 228));
        auto Page = Clean;
        const auto Area = toon::Stamp(Page, 1, QPointF(1.4, -.9), .993);
        quint32 Seed = 7;
        for (int Y = 0; Y < Page.height(); ++Y)
            for (int X = 0; X < Page.width(); ++X) {
                Seed = Seed * 1664525 + 1013904223;
                const int G = qGreen(Page.pixel(X, Y)) + int(Seed >> 24) % 5 - 2;
                Page.setPixel(X, Y, qRgb(G, G, G));
            }
        QByteArray Bytes;
        QBuffer Buffer(&Bytes);
        QVERIFY(Buffer.open(QIODevice::WriteOnly) && Page.save(&Buffer, "JPEG", 92));
        Page = QImage::fromData(Bytes, "JPEG").convertToFormat(QImage::Format_RGB32);
        QVERIFY(!Page.isNull());
        watermark::RepairTask Task;
        Task.image_ = Page;
        Task.original_ = Page.size();
        Task.scan_ = Task.first_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Page};
        const auto Out = watermark::RepairPage(Task, {});
        QVERIFY2(Out.rule_.toon_ && !Out.display_.isNull(), qPrintable(Out.reason_));
        int Left = 0;
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
            for (int X = Area.left(); X <= Area.right(); ++X) Left += std::abs(qGreen(Out.display_.pixel(X, Y)) - 228) > 12;
        QVERIFY2(Left < 12, qPrintable(QString::number(Left)));
    }
    void widerLearnedPlate()
    {
        // 색 로고의 견본에 없는 검은 원판이 이 책에는 함께 찍힌다. 배운 판이 더 넓으면 원판까지 덮는다.
        const auto& D = plates::LogoTable[10];
        QImage Page(QSize(900,1286),QImage::Format_RGB32);
        Page.fill(Qt::white);
        const double Unit = D.unit_*Page.width();
        const QPointF At(200,400), Center = At+QPointF(D.discX_+.5,D.discY_+.5)*Unit;
        const double R = D.radius_*Unit*1.7;
        const QRect Box = QRectF(Center-QPointF(R,R),QSizeF(2*R,2*R)).united(QRectF(At,QSizeF(D.width_,D.height_)*Unit)).toAlignedRect();
        QImage Plate(Box.size(),QImage::Format_ARGB32_Premultiplied);
        Plate.fill(Qt::transparent);
        QPainter Pen(&Plate);
        Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        Pen.translate(-Box.topLeft());
        Pen.setPen(Qt::NoPen);
        Pen.setBrush(QColor(30,30,30));
        Pen.drawEllipse(Center,R,R);
        Pen.drawImage(QRectF(At,QSizeF(D.width_,D.height_)*Unit),plates::Emblem(D));
        Pen.end();
        Pen.begin(&Page);
        Pen.drawImage(Box.topLeft(),Plate);
        Pen.end();
        watermark::Mark M;
        M.id_ = QStringLiteral("learned");
        M.page_ = Page.size();
        M.center_ = QRectF(Box).center();
        M.pattern_ = Plate.convertToFormat(QImage::Format_RGBA8888);
        M.mask_ = M.pattern_.convertToFormat(QImage::Format_Alpha8).copy();
        M.mask_.reinterpretAsFormat(QImage::Format_Grayscale8);
        M.hole_ = M.mask_;
        M.kind_ = watermark::Mark::Kind::Opaque;
        M.solid_ = true;
        M.samples_ = M.pages_ = 8;
        watermark::RepairTask Task;
        Task.image_ = Page;
        Task.original_ = Page.size();
        Task.scan_ = Task.first_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Page};
        const QPoint Edge = (Center+QPointF(-R*.93,0)).toPoint();
        const auto Covers = [&](const watermark::RepairOutcome& Out) {
            return std::any_of(Out.holes_.cbegin(),Out.holes_.cend(),[&](const auto& Hole) {
                const auto P = Edge-Hole.area_.topLeft();
                return Hole.mask_.rect().contains(P) && Hole.mask_.constScanLine(P.y())[P.x()];
            });
        };
        const auto Alone = watermark::RepairPage(Task,{});
        QVERIFY(std::any_of(Alone.items_.cbegin(),Alone.items_.cend(),[&](const auto& Item) { return Item.mark_ == QStringLiteral("logo:")+QString::fromUtf8(D.name_); }));
        QVERIFY(!Covers(Alone));
        Task.known_ = {M};
        Task.enabled_ = {M.id_};
        QVERIFY(Covers(watermark::RepairPage(Task,{})));
    }
    void markAwayFromColorLogo()
    {
        // 색 로고가 있는 장의 다른 구석에 배운 분홍 글자가 반 화소 어긋나 찍혀 있다. 색 로고에 가리지 않은 표식은 색 로고가 없는 장에서와 똑같이 다듬는다.
        const auto& D = plates::LogoTable[10];
        QImage Ink(130,34,QImage::Format_RGBA8888), Shifted(Ink.size(),Ink.format());
        Ink.fill(Qt::transparent);
        for (int X = 4; X < 122; X += 13)
            for (int Y = 6; Y < 28; ++Y)
                for (int U = 0; U < (Y < 24 ? 4 : 9); ++U) Ink.setPixelColor(X+U,Y,QColor(230,60,60,110));
        Shifted.fill(Qt::transparent);
        for (int Y = 0; Y < Ink.height(); ++Y)
            for (int X = 1; X < Ink.width(); ++X)
                if (const int A = (Ink.pixelColor(X-1,Y).alpha()+Ink.pixelColor(X,Y).alpha())/2) Shifted.setPixelColor(X,Y,QColor(230,60,60,A));
        const QPoint At(700,1180);
        const QRect Area(At,Ink.size());
        const auto Repair = [&](bool Logo) {
            QImage Page(QSize(900,1286),QImage::Format_RGB32);
            Page.fill(Qt::white);
            for (int Y = 1100; Y < 1286; ++Y)
                for (int X = 500; X < 900; ++X) if ((X+Y)%9 < 3) Page.setPixel(X,Y,qRgb(120,120,120));
            QPainter Pen(&Page);
            Pen.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            if (Logo) Pen.drawImage(QRectF(QPointF(200,400),QSizeF(D.width_,D.height_)*D.unit_*Page.width()),plates::Emblem(D));
            Pen.drawImage(At,Shifted);
            Pen.end();
            watermark::Mark M;
            M.id_ = QStringLiteral("learned");
            M.page_ = Page.size();
            M.center_ = QRectF(Area).center();
            M.pattern_ = Ink;
            M.mask_ = QImage(Ink.size(),QImage::Format_Grayscale8);
            M.mask_.fill(255);
            M.hole_ = M.mask_;
            M.samples_ = M.pages_ = 8;
            watermark::RepairTask Task;
            Task.image_ = Page;
            Task.original_ = Page.size();
            Task.scan_ = Task.first_ = true;
            Task.policy_ = 3;
            Task.samples_ = {Page};
            Task.known_ = {M};
            Task.enabled_ = {M.id_};
            return watermark::RepairPage(Task,{});
        };
        const auto Alone = Repair(false), Both = Repair(true);
        QVERIFY(std::any_of(Both.items_.cbegin(),Both.items_.cend(),[&](const auto& Item) { return Item.mark_ == QStringLiteral("logo:")+QString::fromUtf8(D.name_); }));
        QVERIFY(!Alone.display_.isNull() && !Both.display_.isNull());
        int Other = 0;
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
            for (int X = Area.left(); X <= Area.right(); ++X) {
                const auto A = Alone.display_.pixel(X,Y), B = Both.display_.pixel(X,Y);
                Other += std::max({std::abs(qRed(A)-qRed(B)),std::abs(qGreen(A)-qGreen(B)),std::abs(qBlue(A)-qBlue(B))}) > 2;
            }
        QVERIFY2(Other == 0,qPrintable(QString::number(Other)));
    }
    void toonFooterOnHalftone()
    {
        // 망점 위에서는 점의 윤곽이 글자의 윤곽을 덮는다. 한 장만 보고도 알아보되, 문구가 없는 망점은 건드리지 않는다.
        QImage Clean(700, 1000, QImage::Format_RGB32);
        Clean.fill(Qt::white);
        for (int Y = 700; Y < 1000; ++Y)
            for (int X = 0; X < 700; ++X) {
                const auto Wave = [](int V) { return std::cos(V * 3.14159265 / 2 / 1.41421356); };
                const int G = qRound(160 + 40 * std::clamp(.5 + 1.2 * Wave(X + Y) * Wave(X - Y), 0., 1.));
                Clean.setPixel(X, Y, qRgb(G, G, G));
            }
        auto Page = Clean;
        const auto Area = toon::Stamp(Page, 1, QPointF(1.4, -.9), .993);
        watermark::RepairTask Task;
        Task.image_ = Page;
        Task.original_ = Page.size();
        Task.scan_ = Task.first_ = true;
        Task.policy_ = 3;
        Task.samples_ = {Page};
        const auto Out = watermark::RepairPage(Task, {});
        QVERIFY2(Out.rule_.toon_ && !Out.display_.isNull(), qPrintable(Out.reason_));
        QVERIFY2(toon::Error(Out.display_, Clean, Area) < toon::Error(Page, Clean, Area) / 3, qPrintable(QString::number(toon::Error(Out.display_, Clean, Area))));
        Task.image_ = Clean;
        Task.samples_ = {Clean};
        QVERIFY(watermark::RepairPage(Task, {}).display_.isNull());
    }
    void optionalToonStrip()
    {
        const auto Path = qEnvironmentVariable("HC_TOON_BOOK");
        if (Path.isEmpty())
            QSKIP("Set HC_TOON_BOOK to a CBZ with the 11toon footer");
        QTemporaryDir Config;
        QVERIFY(Config.isValid());
        const auto Before = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Before); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", 3);
        Settings.sync();
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        QList<QImage> Samples;
        for (int Page : {13, 12, 11, 10, 9})
        {
            const auto Result = ReadImagePage(Book.Value(), Page);
            QVERIFY(Result.HasValue());
            Samples << Result.Value().image_.convertToFormat(QImage::Format_ARGB32);
        }
        const auto Page = Samples.front();
        auto Rule = watermark::LearnLettering(Samples);
        QVERIFY(Rule.toon_);
        QVERIFY(!watermark::LearnLettering({Page, Page, Page}).toon_);
        QVERIFY(!watermark::Check(Page.flipped(Qt::Horizontal), Rule).safe_);
        Rule.name_ = "11toon";
        Rule.id_ = "footer";
        Rule = watermark::Pattern::Decode(Rule.Encode());
        QVERIFY(Rule.toon_);
        for (const auto &Sample : Samples)
        {
            QVERIFY(watermark::Check(Sample, Rule).safe_);
            const auto Out = watermark::Display(Sample, Rule);
            QVERIFY(Out != Sample);
            QCOMPARE(Out.copy(0, 0, Sample.width(), Rule.area_.top()),
                     Sample.copy(0, 0, Sample.width(), Rule.area_.top()));
        }
        Rule.protect_ = Rule.area_;
        QCOMPARE(watermark::Display(Page, Rule), Page);
        for (int Height : {1100, 760})
        {
            ImageReadingView View;
            View.resize(1600, Height);
            View.Load(Book.Value(), {}, 12);
            View.SetMode(ImageReadingView::Comic);
            View.SetCover(false);
            View.SetFit(1);
            View.show();
            QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedLastPage"].toInt(-1), 13, 15000);
            QTRY_VERIFY_WITH_TIMEOUT(View.WatermarkLabel().contains("2/2"), 10000);
        }
    }
    void optionalBadgeSpread()
    {
        const auto Path = qEnvironmentVariable("HC_BADGE_BOOK");
        const int Start = qEnvironmentVariableIntValue("HC_BADGE_PAGE");
        if (Path.isEmpty() || Start < 1)
            QSKIP("Set HC_BADGE_BOOK and HC_BADGE_PAGE to test a known two-page spread");
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", 3);
        Settings.sync();
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        QList<QImage> Samples;
        for (int I : {Start, Start + 1, Start - 1, Start + 2, Start - 2, Start + 3})
        {
            const auto Page = ReadImagePage(Book.Value(), I);
            QVERIFY(Page.HasValue());
            Samples << Page.Value().image_.convertToFormat(QImage::Format_ARGB32);
        }
        for (int I = 0; I < 2; ++I)
        {
            const auto Rule = watermark::LearnStamp(Samples);
            const auto Page = Samples.front();
            QVERIFY(Rule.badge_);
            QVERIFY(!watermark::Check(Page.flipped(Qt::Horizontal), Rule).safe_);
            const auto Out = watermark::Display(Page, Rule);
            int Dark = 0, Kept = 0, Lightened = 0;
            for (int Y = Rule.area_.top(); Y <= Rule.area_.bottom(); ++Y)
                for (int X = Rule.area_.left(); X <= Rule.area_.right(); ++X)
                {
                    const int V = qGreen(Page.pixel(X, Y));
                    if (V < 70)
                    {
                        ++Dark;
                        Kept += Out.pixel(X, Y) == Page.pixel(X, Y);
                    }
                    Lightened += qGreen(Out.pixel(X, Y)) > V + 15;
                }
            qInfo() << "Badge page / lifted / dark / kept" << Start + I << Lightened << Dark << Kept;
            QCOMPARE(Kept, Dark);
            QVERIFY(Lightened > 3000);
            Samples.swapItemsAt(0, 1);
        }
        const auto Size = Samples.front().size();
        QCOMPARE(Size, Samples[1].size());
        bool Complete = true;
        for (int Height : {1133, 920, 760})
        {
            ImageReadingView View;
            View.resize(1840, Height);
            View.Load(Book.Value(), {}, Start);
            View.SetMode(ImageReadingView::Comic);
            View.SetRightToLeft(false);
            View.SetCover(false);
            View.SetFit(1);
            View.show();
            QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedLastPage"].toInt(-1), Start + 1, 15000);
            QTRY_VERIFY_WITH_TIMEOUT(View.State()["sourceReads"].toInt() >= 4, 10000);
            QTRY_VERIFY_WITH_TIMEOUT(View.WatermarkLabel().contains("2/2") &&
                                         !View.State()["transitioning"].toBool(), 10000);
            const auto Frame = View.viewport()->grab().toImage();
            const auto Scale = qMin(Frame.width() / (2. * Size.width()), double(Frame.height()) / Size.height());
            for (int Side = 0; Side < 2; ++Side)
            {
                const int X0 = qRound(Frame.width() / 2. + Side * Size.width() * Scale);
                const int Y0 = qRound((Frame.height() + Size.height() * Scale) / 2.);
                int Gray = 0, Total = 0;
                for (int Y = 7; Y < 130 * Scale; ++Y)
                    for (int X = 4; X < 160 * Scale; ++X)
                    {
                        const int V = qGreen(Frame.pixel(X0 - X, Y0 - Y));
                        Gray += V >= 100 && V < 231;
                        ++Total;
                    }
                qInfo() << "Badge height / side / residual percent" << Height << Side << 100 * Gray / Total << View.WatermarkLabel();
                Complete &= Gray * 100 < Total * 20;
            }
        }
        QVERIFY(Complete);
    }
    void optionalGrayProfiledSpread()
    {
        // A read-only book of gray JPEGs with a gray ICC profile whose pages the
        // repeated-stamp policy patches. Patched pages used to vanish from the
        // spread with "image-render-allocation-or-color".
        const auto Path = qEnvironmentVariable("HC_GRAY_SPREAD_BOOK");
        const int Start = qEnvironmentVariableIntValue("HC_GRAY_SPREAD_PAGE");
        if (Path.isEmpty() || Start < 1)
            QSKIP("Set HC_GRAY_SPREAD_BOOK and HC_GRAY_SPREAD_PAGE (zero-based first page of a spread)");
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", 3);
        Settings.sync();
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        // A width-limited spread resamples each page from its decoded size (a
        // height-limited one copies it 1:1) and, wider than one 1024 px tile,
        // reaches the failing bottom right tiles. HC_GRAY_SPREAD_VIEW=WxH.
        const auto ViewSize = qEnvironmentVariable("HC_GRAY_SPREAD_VIEW", "2400x2000").split('x');
        QCOMPARE(ViewSize.size(), 2);
        View.resize(ViewSize[0].toInt(), ViewSize[1].toInt());
        // Detection samples only pages the reader already holds: read up to
        // the spread as a reader would instead of opening it cold.
        const int From = qEnvironmentVariableIsSet("HC_GRAY_SPREAD_FROM") ? qEnvironmentVariableIntValue("HC_GRAY_SPREAD_FROM")
                                                                           : qMax(0, Start - 8);
        View.Load(Book.Value(), {}, From);
        View.SetMode(ImageReadingView::Comic);
        View.SetRightToLeft(true);
        View.SetCover(false);
        View.SetFit(1);
        View.show();
        int Patched = 0, Spreads = 0;
        for (int Index = From; Index <= Start + 4 && Index < Book.Value()->pages_.size(); ++Spreads)
        {
            QTRY_VERIFY_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1) == Index &&
                                         View.State()["presentedLastPage"].toInt(-1) >= Index, 20000);
            // Not every spread carries a stamp; the patch arrives after first paint.
            const bool Settled = QTest::qWaitFor([&] {
                return View.WatermarkLabel().contains(QStringLiteral("적용")) || View.State()["failedPages"].toInt() > 0;
            }, 4000);
            QTest::qWait(800);
            const auto State = View.State();
            qInfo() << "Gray spread" << Index << State["presentedLastPage"] << Settled << View.WatermarkLabel()
                    << State["failedPages"] << State["pageError"];
            Patched += View.WatermarkLabel().contains(QStringLiteral("적용"));
            QCOMPARE(State["failedPages"].toInt(), 0);
            Index = State["presentedLastPage"].toInt() + 1;
            View.GoTo(Index);
        }
        QVERIFY(Patched > 0);
    }
    void optionalLetteringSpread()
    {
        const auto Path = qEnvironmentVariable("HC_LETTERING_BOOK");
        const int Start = qEnvironmentVariableIntValue("HC_LETTERING_SPREAD");
        if (Path.isEmpty() || Start < 1)
            QSKIP("Set HC_LETTERING_BOOK and HC_LETTERING_SPREAD for a known pair of marked pages");
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", 3);
        Settings.sync();
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        const auto First = ReadImagePage(Book.Value(), Start);
        const auto Second = ReadImagePage(Book.Value(), Start + 1);
        QVERIFY(First.HasValue() && Second.HasValue());
        const auto Left = Second.Value().image_.size(), Right = First.Value().image_.size();
        QCOMPARE(Left.height(), Right.height());
        bool Complete = true;
        for (int Height : {1115, 1135, 920, 760})
        {
            ImageReadingView View;
            View.resize(1840, Height);
            View.Load(Book.Value(), {}, Start);
            View.SetMode(ImageReadingView::Comic);
            View.SetRightToLeft(true);
            View.SetCover(false);
            View.SetFit(1);
            View.show();
            QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedLastPage"].toInt(-1), Start+1, 15000);
            QTRY_VERIFY_WITH_TIMEOUT(View.State()["sourceReads"].toInt() >= 4, 10000);
            QTest::qWait(600);
            const auto Image = View.viewport()->grab().toImage();
            const auto Width = Left.width() + Right.width();
            const auto Scale = qMin(double(Image.width()) / Width, double(Image.height()) / Left.height());
            Complete &= View.WatermarkLabel().contains("2/2");
            for (int Half = 0; Half < 2; ++Half)
            {
                const int X0 = qRound((Image.width() - Width * Scale) / 2. + Half * Left.width() * Scale);
                const int Y0 = qRound((Image.height() - Left.height() * Scale) / 2.);
                int Dark = 0;
                for (int Y=Y0+1; Y < Y0+21*Scale; ++Y)
                    for (int X=X0+1; X < X0+60*Scale; ++X)
                        Dark += qGreen(Image.pixel(X, Y)) < 150;
                Complete &= Dark < 20;
                qInfo() << "Spread" << Start << Image.size() << Half << Dark << View.WatermarkLabel() << View.WatermarkStatus();
            }
        }
        QVERIFY(Complete);
    }
    void optionalLetteringBook()
    {
        const auto Path = qEnvironmentVariable("HC_LETTERING_BOOK");
        if (Path.isEmpty())
            QSKIP("Set HC_LETTERING_BOOK to a read-only lettering test book");
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        QList<QImage> Recent;
        int Left = 0, Right = 0, Both = 0, Controls = 0, Detected = 0, Tested = 0, Spread = -1;
        bool LastBoth = false;
        const QRect Black(4, 5, 53, 15), Pale(718, 93, 56, 16);
        for (int I = 0; I < Book.Value()->pages_.size(); ++I)
        {
            const auto Data = ReadImagePage(Book.Value(), I);
            QVERIFY(Data.HasValue());
            const auto Image = Data.Value().image_.convertToFormat(QImage::Format_ARGB32);
            if (Image.width() < 780 || Image.width() > 850)
                continue;
            Recent.prepend(Image);
            if (Recent.size() > 8)
                Recent.removeLast();
            if (Recent.size() < 3)
                continue;
            ++Tested;
            auto Rule = watermark::LearnLettering(Recent);
            if (!Rule.ungas_)
            {
                LastBoth = false;
                continue;
            }
            ++Detected;
            const auto Out = watermark::Display(Image, Rule);
            const bool A = Out.copy(Black) != Image.copy(Black), B = Out.copy(Pale) != Image.copy(Pale);
            Left += A;
            Right += B;
            Both += A && B;
            if (A && B && LastBoth && (I % 2))
                Spread = I - 1;
            LastBoth = A && B;
            Controls += watermark::Check(Image.flipped(Qt::Vertical), Rule).safe_;
            QVERIFY(A || B);
            if (I == 50 || I == 170 || I == 171)
                qInfo() << "Lettering sample" << I << A << B << Out.pixelColor(5, 7) << Out.pixelColor(718, 94);
        }
        qInfo() << "Lettering tested / matched / left / right / both / controls" << Tested << Detected << Left << Right << Both << Controls;
        QVERIFY(Both > 0 && Spread > 0);
        QCOMPARE(Controls, 0);
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", 3);
        Settings.sync();
        ImageReadingView View;
        View.resize(1600, 1140);
        const auto Start = ReadImagePage(Book.Value(), Spread);
        QVERIFY(Start.HasValue());
        View.Load(Book.Value(), Start.Value().image_, Spread);
        View.SetMode(ImageReadingView::Comic);
        View.SetCover(false);
        View.show();
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1), Spread, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedLastPage"].toInt(-1), Spread + 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(View.WatermarkLabel().contains("적용"), 15000);
        QVERIFY(View.WatermarkStatus().contains("ungas"));
        QCOMPARE(View.CurrentImage(), Start.Value().image_);
        qInfo() << "Lettering spread" << Spread << View.WatermarkStatus();
    }
    void optionalRepeatWatermarkBook()
    {
        const auto Path = qEnvironmentVariable("HC_REPEAT_BOOK");
        if (Path.isEmpty())
            QSKIP("Set HC_REPEAT_BOOK to a read-only test book with a repeated stamp");
        auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        auto Starts = Book.Value()->chapterStarts_;
        if (Starts.isEmpty())
            Starts.append(0);
        Starts.append(int(Book.Value()->pages_.size()));
        int Tested = 0, Matched = 0, Overlap = 0, Controls = 0;
        for (int C = 0; C + 1 < Starts.size() && C < 5; ++C)
        {
            QList<QImage> Pages;
            for (int I = Starts[C]; I < Starts[C + 1] && Pages.size() < 12; ++I)
            {
                auto Page = ReadImagePage(Book.Value(), I);
                QVERIFY(Page.HasValue());
                Pages << Page.Value().image_;
            }
            watermark::Pattern Previous;
            for (int I = 1; I < Pages.size(); ++I)
            {
                QList<QImage> Samples{Pages[I]};
                for (int D = 1; D <= 8 && Samples.size() < 8; ++D)
                    for (int J : {I + D, I - D})
                        if (J >= 0 && J < Pages.size() && Samples.size() < 8)
                            Samples << Pages[J];
                ++Tested;
                if (!watermark::Check(Pages[I], Previous).safe_)
                    Previous = watermark::LearnStamp(Samples);
                if (!Previous.transmission_)
                    continue;
                ++Matched;
                const auto Area = Previous.Map(Previous.area_, Pages[I].size());
                const auto Display = watermark::Display(Pages[I], Previous);
                QVERIFY(Display != Pages[I]);
                int Dark = 0;
                for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
                    for (int X = Area.left(); X <= Area.right(); ++X)
                        Dark += qGreen(Pages[I].pixel(X, Y)) < 100;
                Overlap += Dark > Area.width() * Area.height() / 100;
                Controls += watermark::Check(Pages[I].flipped(Qt::Horizontal), Previous).safe_;
            }
            qInfo() << "Repeat sample" << C << Pages.size() << Previous.area_ << Previous.transmission_ << Matched << Tested;
        }
        qInfo() << "Repeat totals" << Tested << Matched << Overlap << Controls;
        QVERIFY(Matched > 0);
        QCOMPARE(Controls, 0);
    }
    void watermarkAutomatic_data()
    {
        QTest::addColumn<int>("Policy");
        QTest::addColumn<bool>("Allowed");
        QTest::newRow("suggest") << 1 << true;
        QTest::newRow("unapproved") << 2 << false;
        QTest::newRow("approved") << 2 << true;
    }
    void watermarkAutomatic()
    {
        QFETCH(int, Policy);
        QFETCH(bool, Allowed);
        QTemporaryDir Root, Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Store = Config.filePath("comic-watermarks-v1.json");
        AppSettings Settings;
        Settings.setValue("imageView/watermark/policy", Policy);
        Settings.sync();
        auto Original = Picture(Qt::white, {480, 720});
        for (int Y = 645; Y < 695; ++Y)
            for (int X = 10; X < 72; ++X)
                if ((X / 3 + Y / 4) % 2)
                    Original.setPixelColor(X, Y, QColor(203, 203, 203));
        auto Rule = watermark::Sample(Original, QRect(8, 642, 68, 56));
        Rule.allowed_ = Allowed;
        Rule.name_ = "Local";
        Rule.id_ = "fixture";
        QVERIFY(watermark::Write(
            Store, {}, QJsonObject{{"version", 1}, {"books", QJsonObject{}}, {"profiles", QJsonArray{Rule.Encode()}}}));
        for (int I = 0; I < 7; ++I)
        {
            auto Page = Original.copy();
            Page.setPixelColor(210, 90 + I, Qt::black);
            QVERIFY(Page.save(Root.filePath(QString::number(I) + ".png")));
        }
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(620, 760);
        View.Load(Book.Value(), Original, 2);
        View.SetMode(ImageReadingView::Single);
        View.show();
        QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 2);
        QTRY_VERIFY(View.State()["sourceReads"].toInt() >= 2);
        if (Allowed && Policy == 2)
        {
            QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
            View.RunCommand("image.watermarkExclude");
            View.Load(Book.Value(), Original, 2);
            QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), 2);
            std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
            QVERIFY(Menu->findChild<QAction *>("readingContext.watermarkExclude"));
            View.RunCommand("image.watermarkExclude");
            QTRY_VERIFY(View.WatermarkLabel().contains("적용"));
            View.SetPrivate(true);
            QVERIFY(!View.WatermarkLabel().contains("적용"));
        }
        else
        {
            QTRY_VERIFY(View.WatermarkLabel().contains("확인"));
            QVERIFY(!View.WatermarkLabel().contains("적용"));
        }
        QCOMPARE(View.CurrentImage(), Original);
    }
    void optionalLearnedMarks()
    {
        const auto Path = qEnvironmentVariable("HC_MARK_BOOK");
        const QDir Out(qEnvironmentVariable("HC_MARK_OUT"));
        if (Path.isEmpty() || !Out.exists() || Out.path() == ".")
            QSKIP("Set HC_MARK_BOOK to a read-only book with a repeated mark and HC_MARK_OUT to a folder for the pictures");
        // 다른 시험은 그래픽 장치를 끄고 돈다. 여기서는 HC_MARK_CPU 가 없으면 실제 장치로 채운다.
        const auto Device = qgetenv("HC_IMAGE_UPSCALE_DEVICE");
        if (!qEnvironmentVariableIsSet("HC_MARK_CPU")) qunsetenv("HC_IMAGE_UPSCALE_DEVICE");
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        ImageUpscaleSettings::Instance().Reload();
        const auto Restore = qScopeGuard([&] {
            qputenv("HC_IMAGE_UPSCALE_DEVICE", Device);
            qApp->setProperty("documentViewsConfigDir", Previous);
            ImageUpscaleSettings::Instance().Reload();
        });
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        const auto Drain = qScopeGuard([] { ImageUpscaler::Shared()->Pool()->waitForDone(); });
        QElapsedTimer Timer;
        Timer.start();
        ImageReadingView View;
        auto *Controller = View.watermarks_;
        View.resize(1100, 1500);
        View.Load(Book.Value());
        // HC_MARK_SPREAD 가 있으면 두 쪽 보기로 연다. 곁의 쪽이 표본이 되어 한 쪽 보기와 다른 길로 고친다.
        const bool Spread = qEnvironmentVariableIsSet("HC_MARK_SPREAD");
        View.SetMode(Spread ? ImageReadingView::Comic : ImageReadingView::Single);
        if (Spread)
        {
            View.resize(2000, 1400);
            View.SetCover(false);
            View.SetFit(1);
        }
        View.show();
        QTRY_VERIFY_WITH_TIMEOUT(Controller->learnedCount_ > 0 && !Controller->learning_, 60000);
        qInfo() << "Marks / learned pages / ms / filler ready" << Controller->marks_.size() << Controller->learnedCount_
                << Timer.elapsed() << Controller->fillReady();
        QVERIFY(!Controller->marks_.isEmpty());
        if (Controller->whole_)
        {
            // 서버의 책은 여섯 장을 읽은 뒤에야 책 전체에서 배우므로 몇 장 넘겨 준다.
            for (int Page = 0; Controller->learnedCount_ < 20 && Page < qMin(12, int(Book.Value()->pages_.size())); ++Page)
            {
                View.GoTo(Page);
                QTRY_COMPARE_WITH_TIMEOUT(View.presentedPage_, Page, 20000);
                QTRY_VERIFY_WITH_TIMEOUT(!Controller->learning_, 60000);
            }
            QTRY_VERIFY_WITH_TIMEOUT(Controller->surveyed_ && !Controller->surveying_, 60000);
            qInfo() << "Marks after the whole book / ms" << Controller->marks_.size() << Timer.elapsed();
        }
        for (const auto &Text : qEnvironmentVariable("HC_MARK_PAGES", "0").split(','))
        {
            const int Page = Text.toInt();
            if (Page < 0 || Page >= Book.Value()->pages_.size()) continue;
            Timer.restart();
            View.GoTo(Page);
            QTRY_COMPARE_WITH_TIMEOUT(View.presentedPage_, Page, 20000);
            QTRY_VERIFY_WITH_TIMEOUT(Controller->checked_.contains(Page), 20000);
            QTRY_VERIFY_WITH_TIMEOUT(!Controller->busy_, 20000);
            const auto Elapsed = Timer.elapsed();
            const auto Original = View.CurrentImage();
            const auto *Patch = Controller->patches_.object(Page);
            qInfo().noquote() << "Page" << Page << Elapsed << "ms" << View.WatermarkLabel() << "|" << View.WatermarkStatus()
                              << "| filled" << (Patch ? Patch->filled_.size() : 0)
                              << "tile ms" << (Controller->filler_ ? Controller->filler_->TileMilliseconds() : 0);
            QVERIFY(Original.save(Out.filePath(QString("%1-before.png").arg(Page))));
            QVERIFY(Controller->Source(Page, Original).save(Out.filePath(QString("%1-after.png").arg(Page))));
            QVERIFY(View.grab().save(Out.filePath(QString("%1-view.png").arg(Page))));
        }
    }
    void optionalExportBook()
    {
        // 실제 책과 실제 모델로 저장 창을 띄우고 저장한다. HC_IMAGE_UPSCALE_RUNTIME_DIR 에 엔진과 LaMa 모델이 있어야 채운다.
        const auto Path = qEnvironmentVariable("HC_MARK_BOOK");
        const QDir Out(qEnvironmentVariable("HC_MARK_OUT"));
        if (Path.isEmpty() || !Out.exists() || Out.path() == ".")
            QSKIP("Set HC_MARK_BOOK to a read-only book with a repeated mark and HC_MARK_OUT to a folder for the pictures");
        const auto Device = qgetenv("HC_IMAGE_UPSCALE_DEVICE");
        qunsetenv("HC_IMAGE_UPSCALE_DEVICE");
        QTemporaryDir Config;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config.path());
        ImageUpscaleSettings::Instance().Reload();
        const auto Restore = qScopeGuard([&] {
            qputenv("HC_IMAGE_UPSCALE_DEVICE", Device);
            qApp->setProperty("documentViewsConfigDir", Previous);
            ImageUpscaleSettings::Instance().Reload();
        });
        const auto Drain = qScopeGuard([] { ImageUpscaler::Shared()->Pool()->waitForDone(); });
        ImageUpscaleRuntime::EnsureAll(true);
        const auto Book = OpenImageBook(Path, {}, false);
        QVERIFY(Book.HasValue());
        const bool Filling = ImageFillEngineStatus().isEmpty();
        auto Options = ImageExportOptions::FromJson({{"model", qEnvironmentVariable("HC_EXPORT_MODEL", "waifu2x")}, {"scale", 3}, {"size", "original"},
            {"watermark", true}, {"aiFill", Filling}});
        Options.Store();
        qInfo() << "Fill ready" << Filling << "pages" << Book.Value()->pages_.size();
        ImageWatermarkCleaner::Rules Rules;
        Rules.learn_ = true;
        const auto Cleaner = std::make_shared<ImageWatermarkCleaner>(Book.Value(), Rules);
        QList<ImageExportSource> Items;
        QElapsedTimer Timer;
        for (const auto &Text : qEnvironmentVariable("HC_MARK_PAGES", "0").split(','))
        {
            const int Page = Text.toInt();
            if (Page < 0 || Page >= Book.Value()->pages_.size()) continue;
            ImageExportInput Input;
            Input.book_ = true;
            Input.title_ = "book";
            Input.pages_ = Book.Value();
            Input.current_ = Page;
            Input.now_ = {ImageBookExportSource(Book.Value(), Page)};
            Input.folder_ = Out.path();
            Input.cleaner_ = Cleaner;
            Items << Input.now_;
            Timer.start();
            ImageExportDialog Dialog(Input, nullptr);
            Dialog.show();
            auto *Facts = Dialog.findChild<QLabel *>("imageExport.facts");
            auto *Preview = Dialog.findChild<QWidget *>("imageExport.preview");
            QTRY_VERIFY_WITH_TIMEOUT(Facts->text().contains("워터마크 · ") && !Facts->text().contains("채우는 중"), 60000);
            const auto Repaired = Timer.elapsed();
            QTest::qWait(50);
            QTRY_VERIFY_WITH_TIMEOUT(!Preview->property("busy").toBool() && Facts->text().contains("잰 값"), 60000);
            QTest::qWait(200);
            qInfo().noquote() << "Page" << Page << "repaired" << Repaired << "ms, shown" << Timer.elapsed() << "ms |" << Facts->text().replace('\n', " | ");
            QVERIFY(Dialog.grab().save(Out.filePath(QString("%1-dialog.png").arg(Page))));
            QVERIFY(ReadImagePage(Book.Value(), Page).Value().image_.save(Out.filePath(QString("%1-before.png").arg(Page))));
        }
        Options.folder_ = Out.path();
        Options.name_ = "{번호}-saved";
        Options.conflict_ = "overwrite";
        Timer.restart();
        ImageExportJob Job(Items, Options, {}, "book", Cleaner);
        QVERIFY(RunExport(Job));
        qInfo() << "Saved" << Job.Report().saved_ << "warnings" << Job.Report().warnings_.size() << "failures" << Job.Report().failures_.size() << Timer.elapsed() << "ms";
        QCOMPARE(Job.Report().saved_, int(Items.size()));
    }
    void optionalWatermarkBenchmark()
    {
        const auto Path = qEnvironmentVariable("HC_WATERMARK_BENCH");
        if (Path.isEmpty())
            QSKIP("Set HC_WATERMARK_BENCH to synthetic or a read-only comic path");
        QTemporaryDir Root;
        auto Original = Picture(Qt::white, {850, 1200});
        for (int Y = 1080; Y < 1190; ++Y)
            for (int X = 5; X < 120; ++X)
                if ((X / 4 + Y / 6) % 2)
                    Original.setPixelColor(X, Y, QColor(218, 218, 218));
        if (Path == "synthetic")
            for (int I = 0; I < 20; ++I)
            {
                QImage Frame = Original;
                QPainter Draw(&Frame);
                Draw.setPen(QPen(Qt::black, 3));
                Draw.drawRect(30, 30, 790, 950);
                Draw.drawEllipse(QPoint(420, 450), 190 + I, 180);
                Draw.end();
                QVERIFY(Frame.save(Root.filePath(QString::number(I) + ".png")));
            }
        const auto Previous = qApp->property("documentViewsConfigDir");
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        for (int Policy : {0, 1, 2})
        {
            QTemporaryDir Config;
            qApp->setProperty("documentViewsConfigDir", Config.path());
            AppSettings Settings;
            Settings.setValue("imageView/watermark/policy", Policy);
            Settings.sync();
            auto Rule = watermark::Sample(Original, QRect(0, 1070, 125, 125));
            Rule.allowed_ = true;
            Rule.id_ = "benchmark";
            Rule.name_ = "Synthetic";
            QVERIFY(watermark::Write(
                Config.filePath("comic-watermarks-v1.json"), {},
                QJsonObject{{"version", 1}, {"books", QJsonObject{}}, {"profiles", QJsonArray{Rule.Encode()}}}));
            ImageReadingView View;
            View.resize(800, 900);
            View.show();
            if (Path=="synthetic") QVERIFY(watermark::Check(Original,Rule).safe_);
            QElapsedTimer Watch;
            Watch.start();
            auto Book = OpenImageBook(Path == "synthetic" ? Root.path() : Path, {}, false);
            QVERIFY(Book.HasValue());
            const int Last = qMin(16, int(Book.Value()->pages_.size() - 1));
            QVERIFY(Last >= 4);
            View.Load(Book.Value());
            View.SetMode(ImageReadingView::Single);
            if (Path=="synthetic") View.SetFit(0);
            const auto Wait = [&](int Page) {
                while (Watch.elapsed() < 20000)
                {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 3);
                    const auto State = View.State();
                    if (State["presentedPage"].toInt(-1) == Page && !State["transitioning"].toBool())
                        return true;
                    QThread::msleep(1);
                }
                return false;
            };
            QVERIFY(Wait(0));
            const auto OpenMs = Watch.elapsed();
            for (int Pass : {0, 1})
            {
                const auto Before = View.State()["sourceReads"].toInt();
                QList<double> Times;
                int Applied = 0;
                for (int I = 1; I <= Last; ++I)
                {
                    const int Page = Pass ? Last - I : I;
                    Watch.restart();
                    View.GoTo(Page);
                    QVERIFY(Wait(Page));
                    Times.append(Watch.nsecsElapsed() / 1e6);
                    QTest::qWait(80);
                    if (View.WatermarkLabel().contains("적용"))
                        ++Applied;
                }
                std::sort(Times.begin(), Times.end());
                if (Path=="synthetic" && Policy==2) QVERIFY2(Applied>0, qPrintable(View.WatermarkStatus()));
                if (Policy!=2) QCOMPARE(Applied,0);
                qInfo() << "P5Measure policy" << Policy << "warm" << Pass << "firstMs" << OpenMs << "n" << Last
                        << "medianMs" << Times[Last / 2] << "p95Ms" << Times[qCeil(Last * .95) - 1] << "sourceReads"
                        << View.State()["sourceReads"].toInt() - Before << "applied" << Applied;
            }
            View.Cancel();
        }
    }
    void contentModeDistributionsAndShortCuts()
    {
        QList<ImageReadingSample> Mixed,Scan;
        for(int I=0;I<35;++I){Mixed.append({I,{600,I<15?2300:900},{}});Scan.append({I,{1280,986},{}});}
        QCOMPARE(ImageReadingClassifier::Classify(Mixed).mode_,2);QCOMPARE(ImageReadingClassifier::Classify(Scan).mode_,1);
        QList<ImageReadingSample> Cuts,White,Repeating;
        for(int I=0;I<10;++I){
            QImage Image(128,180,QImage::Format_RGB32),Pattern(128,180,QImage::Format_RGB32);Pattern.fill(Qt::white);
            for(int Y=0;Y<180;++Y)for(int X=0;X<128;++X){
                const int Value=qRound(127+110*std::sin(X*.12+(I*180+Y)*.007));Image.setPixelColor(X,Y,QColor(Value,Value,Value));
                Pattern.setPixelColor(X,Y,X%16<8?Qt::black:Qt::white);
            }
            Cuts.append({I,{512,720},Image});White.append({I,{512,720},Picture(Qt::white,{128,180})});Repeating.append({I,{512,720},Pattern});
        }
        const auto Joined=ImageReadingClassifier::Classify(Cuts);QCOMPARE(Joined.mode_,2);QCOMPARE(Joined.reason_,QString("continuous-image-edges"));
        QCOMPARE(ImageReadingClassifier::Classify(White).mode_,1);QCOMPARE(ImageReadingClassifier::Classify(Repeating).mode_,1);
        QCOMPARE(ImageReadingClassifier::Classify(Cuts.mid(0,3)).mode_,-1);
        QList<ImageReadingSample> Variable;
        for(int I=0;I<35;++I)Variable.append({I,{512,I==5 || I==15 || I==25?5120:720},{}});
        QVERIFY(ImageReadingClassifier::Classify(Variable).mode_!=2);
        Variable[20].preview_=Cuts[2].preview_;Variable[21].preview_=Cuts[3].preview_;
        const auto Combined=ImageReadingClassifier::Classify(Variable);QCOMPARE(Combined.mode_,2);QCOMPARE(Combined.reason_,QString("mixed-long-and-cut-pages"));
    }
    void preparationNetworkBook()
    {
        const auto Path=qEnvironmentVariable("HC_PREPARATION_BOOK");if(Path.isEmpty())QSKIP("Optional read-only reported archive");
        const QFileInfo Before(Path);QVERIFY(Before.isFile());const auto Size=Before.size();const auto Modified=Before.lastModified();
        int Listing=0,Measured=0;hc::storage::OperationContext Context;
        Context.deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(90);
        Context.reportProgress_=[&](const hc::storage::OperationContext::Progress& P){
            if(P.itemsTotal_){++Measured;QVERIFY(P.itemsDone_<=P.itemsTotal_);}else ++Listing;
        };
        auto Book=OpenImageBook(Path,Context,false);QVERIFY2(Book.HasValue(),Book.HasValue()?"":Book.Failure().code_.c_str());
        QVERIFY(Listing>0);AnalyzeImageBook(Book.Value(),Context);
        qInfo()<<"Reported archive pages"<<Book.Value()->pages_.size()<<"listing updates"<<Listing<<"analysis updates"<<Measured;
        QVERIFY(!Book.Value()->pages_.isEmpty());QVERIFY(Measured>0);
        QCOMPARE(QFileInfo(Path).size(),Size);QCOMPARE(QFileInfo(Path).lastModified(),Modified);
    }
    void preparationProgress()
    {
        QTemporaryDir Root;QVERIFY(Root.isValid());const auto Path=Root.filePath("progress.zip");
        {QZipWriter Zip(Path);for(int I=0;I<16;++I){QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);Picture(Qt::white,{200,600}).save(&Buffer,"PNG");Zip.addFile(QString("%1.png").arg(I,3,10,QChar('0')),Bytes);}Zip.close();}
        int ListingReports=0,MeasuredReports=0;std::uint64_t LastDone=0;
        hc::storage::OperationContext Context;
        Context.reportProgress_=[&](const hc::storage::OperationContext::Progress& Progress){
            if(!Progress.itemsTotal_)++ListingReports;
            else {++MeasuredReports;QVERIFY(Progress.itemsDone_<=Progress.itemsTotal_);LastDone=qMax(LastDone,Progress.itemsDone_);}
        };
        auto Book=OpenImageBook(Path,Context,false);QVERIFY(Book.HasValue());QCOMPARE(Book.Value()->pages_.size(),16);
        QVERIFY(ListingReports>0);AnalyzeImageBook(Book.Value(),Context);
        QVERIFY(MeasuredReports>1);QVERIFY(LastDone>0);
    }
    void contentModeOpeningAndHistory_data()
    {
        QTest::addColumn<bool>("Hosted");QTest::newRow("editor")<<false;QTest::newRow("viewer")<<true;
    }
    void contentModeOpeningAndHistory()
    {
        QFETCH(bool,Hosted);QTemporaryDir Root;const auto Old=qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir",Root.path());const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",Old);});
        const auto Path=Root.filePath("no-tag.zip");
        {QZipWriter Zip(Path);for(int I=0;I<16;++I){QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);Picture(Qt::white,{200,600}).save(&Buffer,"PNG");Zip.addFile(QString("%1.png").arg(I,3,10,QChar('0')),Bytes);}Zip.close();}
        auto Book=OpenImageBook(Path);QVERIFY(Book.HasValue());
        const QJsonObject Legacy{{Path,QJsonObject{{"revision",Book.Value()->revision_},{"pageId",Book.Value()->pages_[1].id_},{"mode",1}}}};
        {QFile File(Root.filePath("HyperViewer-reading.json"));QVERIFY(File.open(QIODevice::WriteOnly));File.write(QJsonDocument(Legacy).toJson());}
        {
            DocumentWorkspaceWidget W(Root.filePath("recovery"),Hosted);W.resize(800,600);W.Handle({{"action","open"},{"path",Path}});
            QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
            auto* Pane=W.findChild<DocumentViewPane*>();QVERIFY(Pane);auto* Reader=Pane->findChild<ImageReadingView*>();QVERIFY(Reader);
            // A hidden viewer must reach the document-ready state without sampling the book.
            QCOMPARE(Reader->State()["readingAnalysis"].toObject()["mode"].toInt(-1), -1);
            W.show();
            QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["mode"].toInt(),2,20000);
            QCOMPARE(Pane->findChild<QComboBox*>("imageReadingMode")->currentIndex(),2);
            QCOMPARE(Reader->State()["modeOrigin"].toString(),QString("auto"));QCOMPARE(Reader->State()["page"].toInt(),1);
            QVERIFY(!Pane->Execute({{"action","reading.mode"},{"mode",1}}).contains("error"));
            QCOMPARE(Reader->State()["modeOrigin"].toString(),QString("user"));QTRY_VERIFY_WITH_TIMEOUT(W.RequestClose(),20000);
        }
        {
            DocumentWorkspaceWidget W(Root.filePath("recovery"),Hosted);W.show();W.Handle({{"action","open"},{"path",Path}});
            QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);auto* Reader=W.findChild<ImageReadingView*>();QVERIFY(Reader);
            QCOMPARE(Reader->State()["mode"].toInt(),1);QCOMPARE(Reader->State()["modeOrigin"].toString(),QString("user"));
            QVERIFY(Reader->State()["readingAnalysis"].toObject()["cached"].toBool());QTRY_VERIFY_WITH_TIMEOUT(W.RequestClose(),20000);
        }
        // No filename tag is consulted, including an intentionally misleading one.
        const auto Scans=Root.filePath(QString::fromUtf8("[웹툰] scan"));Fixture(Scans,12);
        auto Pages=OpenImageBook(Scans);QVERIFY(Pages.HasValue());AnalyzeImageBook(Pages.Value());QVERIFY(Pages.Value()->readingAnalysis_.mode_!=2);
        auto Fresh=OpenImageBook(Path);QVERIFY(Fresh.HasValue());std::stop_source Stop;Stop.request_stop();hc::storage::OperationContext Context;Context.stopToken_=Stop.get_token();
        AnalyzeImageBook(Fresh.Value(),Context);QCOMPARE(Fresh.Value()->readingAnalysis_.mode_,-1);
        {QFile File(Path);QVERIFY(File.open(QIODevice::Append));File.write("cache revision change");}
        auto Changed=OpenImageBook(Path);QVERIFY(Changed.HasValue());AnalyzeImageBook(Changed.Value());QVERIFY(!Changed.Value()->readingAnalysis_.cached_);QCOMPARE(Changed.Value()->readingAnalysis_.mode_,2);
    }
    void contentModeNetworkCorpus()
    {
        const auto Root=qEnvironmentVariable("HC_WEBTOON_CORPUS");if(Root.isEmpty())QSKIP("Optional read-only comic corpus");
        const auto Old=qApp->property("documentViewsConfigDir");QTemporaryDir Config;qApp->setProperty("documentViewsConfigDir",Config.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",Old);});int Tested=0;bool All=true;
        for(const auto& File:QDir(Root).entryInfoList({"*.zip"},QDir::Files)){
            int Expected=-1;
            for(const auto* Name:{"유치원의 하루","쌉니다 천리마마트","쓰레기 머학생","열무와 알타리","선천적 얼간이들"})if(File.fileName().contains(QString::fromUtf8(Name)))Expected=2;
            for(const auto* Name:{"우리들이 있었다","연기와 꿀","판도라 하츠","더 페이블 2부"})if(File.fileName().contains(QString::fromUtf8(Name)))Expected=1;
            if(Expected<0)continue;auto Book=OpenImageBook(File.absoluteFilePath(),{},false);QVERIFY(Book.HasValue());AnalyzeImageBook(Book.Value());
            const auto A=Book.Value()->readingAnalysis_;qInfo().noquote()<<File.fileName()<<QJsonDocument(A.Json()).toJson(QJsonDocument::Compact);
            All &= A.mode_==Expected;QVERIFY(A.bytes_<=8*1024*1024);++Tested;
        }
        QCOMPARE(Tested,9);QVERIFY(All);
    }
    void addedKernelsAndIdentity()
    {
        const auto Filters = ImageFilterRegistry::Filters();
        QCOMPARE(Filters.size(), size_t(10));
        const std::pair<QString, int> Splines[] = {{"spline16", 2}, {"spline36", 3}, {"spline64", 4}};
        for (const auto &[Name, Radius] : Splines)
        {
            const auto F = ImageFilterRegistry::Resolve(Name, {});
            QVERIFY(F.kernel_);
            QCOMPARE(F.support_, double(Radius));
            QCOMPARE(F.kernel_(0), 1.);
            QCOMPARE(F.kernel_(Radius), 0.);
            QVERIFY(F.kernel_(1.5) < 0);
            QCOMPARE(F.kernel_(-.25), F.kernel_(.25));
        }
        const auto Sharp = ImageFilterRegistry::Resolve("ewaRobidouxSharp", {});
        QVERIFY(Sharp.elliptical_);
        QCOMPARE(Sharp.support_, 2.);
        auto Input = Picture(QColor(70, 110, 150, 80));
        for (const auto &F : Filters)
        {
            ImageRenderRequest R;
            R.source_ = Input;
            R.outputSize_ = Input.size();
            R.filter_ = F.id_;
            QCOMPARE(ResampleImage(R).image_, Input);
            R.outputSize_ = QSize(47, 91);
            R.sourceToOutput_.scale(47. / 80, 91. / 120);
            auto Out = ResampleImage(R);
            QVERIFY2(Out.error_.isEmpty(), qPrintable(Out.error_));
            QCOMPARE(Out.image_.pixelColor(20, 30), Input.pixelColor(0, 0));
        }
    }
    void archiveBrokerStreamsOrderedPageBatch()
    {
        QTemporaryDir Root;const auto Path=Root.filePath("batch.cbz");
        {QZipWriter Zip(Path);for(int I=0;I<3;++I)Zip.addFile(QString::number(I)+".png",Png(I==1?Qt::green:Qt::red));Zip.close();}
        auto Started=hc::plugins::ImageArchiveBroker::Start();QVERIFY(Started.HasValue());auto Broker=std::move(Started.Value());
        Broker->Allow(Path);Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        auto Client=hc::plugins::MakeImageArchiveClient(Broker->Endpoint());
        auto Stream=Client->OpenReadSession(Path.toStdString(),{0,1,2},{});QVERIFY(Stream.HasValue());
        for(std::uint32_t I=0;I<3;++I){QByteArray Bytes;bool End=false;while(!End){auto Chunk=Stream.Value()->Read(I,192*1024,{});QVERIFY(Chunk.HasValue());
            Bytes.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()),qsizetype(Chunk.Value().bytes_.size()));End=Chunk.Value().eof_;}
            QCOMPARE(Bytes,Png(I==1?Qt::green:Qt::red));}
        QVERIFY(!Client->OpenReadSession(Path.toStdString(),{2,1},{}).HasValue());
    }
    void archiveBrokerAuthenticatesAndReclaimsCancelledReplies()
    {
        QTemporaryDir Root, Outside;
        const auto Path = Root.filePath("comic.cbz");
        {
            QZipWriter Zip(Path);
            Zip.addFile("1.png", Png(Qt::green));
            Zip.close();
        }
        auto Started = hc::plugins::ImageArchiveBroker::Start();
        QVERIFY(Started.HasValue());
        auto Broker = std::move(Started.Value());
        Broker->Allow(Path);
        Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        const auto Endpoint = Broker->Endpoint();
        auto Client = hc::plugins::MakeImageArchiveClient(Endpoint);
        {
            QZipWriter Zip(Outside.filePath("other.cbz"));
            Zip.addFile("1.png", Png());
            Zip.close();
        }
        // A name alone opens nothing. A client that can read the file itself shows it and is served.
        const auto Other = Outside.filePath("other.cbz");
        for (const auto& Op : {"open", "stream", "extract"}) {
            const auto Named = hc::plugins::CallImageArchive(Endpoint, {{"op", Op}, {"path", Other}, {"ordinals", QJsonArray{"0"}}}, {});
            QVERIFY(!Named.HasValue());
            QCOMPARE(Named.Failure().code_, std::string("image-archive-source-denied"));
        }
        QVERIFY(Client->Enumerate(Other.toStdString(), false, {}).HasValue());
        auto Forged = Endpoint;
        Forged["token"] = "wrong";
        hc::storage::OperationContext Short;
        Short.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        QVERIFY(!hc::plugins::CallImageArchive(Forged, {{"op", "open"}, {"path", Path}}, Short).HasValue());
        for (int Attempt = 0; Attempt < 40; ++Attempt)
        {
            QLocalSocket Socket;
            Socket.connectToServer(Endpoint["address"].toString());
            QVERIFY(Socket.waitForConnected(1000));
            const auto Json = QJsonDocument(QJsonObject{{"op", "open"}, {"path", Path}, {"token", Endpoint["token"]}})
                                  .toJson(QJsonDocument::Compact);
            QByteArray Packet(4, Qt::Uninitialized);
            qToLittleEndian<quint32>(quint32(Json.size()), Packet.data());
            Packet += Json;
            QCOMPARE(Socket.write(Packet), Packet.size());
            Socket.waitForBytesWritten(1000);
            QVERIFY(Socket.waitForReadyRead(5000));
            Socket.abort();
        }
        auto Listing = Client->Enumerate(Path.toStdString(), false, {});
        QVERIFY(Listing.HasValue());
        auto Page = Listing.Value()->Next(128, {});
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().entries_.size(), size_t(1));
        auto Stream = Client->OpenReadSession(Path.toStdString(), {0}, {});
        QVERIFY(Stream.HasValue());
        auto Data = Stream.Value()->Read(0, 192 * 1024, {});
        QVERIFY(Data.HasValue());
        QVERIFY(Data.Value().eof_);
        QCOMPARE(QByteArray(reinterpret_cast<const char *>(Data.Value().bytes_.data()),
                            qsizetype(Data.Value().bytes_.size())),
                 Png(Qt::green));
        QVERIFY(!Client->Update({}, {}).HasValue());
        Stream.Value().reset();
        Listing.Value().reset();
        Broker.reset();
    }
    void nativeCatalogNaturalOrderAndFormats()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        Fixture(Root.path(), 2);
        Picture(Qt::blue).save(Root.filePath("10.png"));
        Picture().save(Root.filePath(".hidden.png"));
        QDir().mkdir(Root.filePath("__MACOSX"));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        QCOMPARE(Book.Value()->pages_.size(), 3);
        QCOMPARE(Book.Value()->pages_[1].name_, QString("2.png"));
        QCOMPARE(Book.Value()->pages_[2].name_, QString("10.png"));
        auto Page = ReadImagePage(Book.Value(), 2);
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().image_.pixelColor(0, 0), QColor(Qt::blue));
        QVERIFY(ImageExtensions().contains("xpm"));
        QVERIFY(ImageExtensions().contains("ppm"));
        QVERIFY(!ImageExtensions().contains("pdf"));
        std::stop_source Stop;
        Stop.request_stop();
        hc::storage::OperationContext Context;
        Context.stopToken_ = Stop.get_token();
        QVERIFY(!OpenImageBook(Root.path(), Context).HasValue());
    }
    void modernCodecLoadingAndFixtures()
    {
        const auto Formats = QImageReader::supportedImageFormats();
        for (const auto &Extension : ImageExtensions())
        {
            bool Listed = false;
            for (const auto Known : ImageDocumentExtensions)
                Listed |= Extension == QString::fromUtf8(Known.data(), qsizetype(Known.size()));
            QVERIFY2(Listed, qPrintable(Extension));
        }
        const auto Artifacts = qEnvironmentVariable("HC_IMAGE_TEST_ARTIFACTS");
        if (!Artifacts.isEmpty())
        {
            QFile Report(Artifacts + "/codec-report.json");
            QVERIFY(Report.open(QIODevice::WriteOnly));
            Report.write(QJsonDocument(QJsonObject{{"qt", qVersion()},
                                                   {"formats", QJsonArray::fromStringList(ImageExtensions())},
                                                   {"heic", "libheif/libde265 read-only"},
                                                   {"avif", "libavif/dav1d read-only, animated first frame"}})
                             .toJson());
        }
        QVERIFY(Formats.contains("heic"));
        QVERIFY(Formats.contains("avif"));
        const QString Sources = qEnvironmentVariable("HC_IMAGE_CODEC_TEST_SOURCES",QStringLiteral(HC_IMAGE_CODEC_SOURCES));
        const QStringList Files = {Sources + "/libheif-1.23.6/examples/example.heic",
                                   Sources + "/libheif-1.23.6/examples/example.avif",
                                   Sources + "/libavif-1.4.2/tests/data/white_1x1.avif",
                                   Sources + "/libavif-1.4.2/tests/data/paris_icc_exif_xmp.avif",
                                   Sources + "/libavif-1.4.2/tests/data/colors-animated-12bpc-keyframes-0-2-3.avif"};
        for (const auto &Path : Files)
        {
            QVERIFY2(QFile::exists(Path), qPrintable(Path));
            QImageReader Reader(Path);
            Reader.setAutoTransform(true);
            const auto Image = Reader.read();
            QVERIFY2(!Image.isNull(), qPrintable(Path + ": " + Reader.errorString()));
            if (Path.endsWith("white_1x1.avif"))
            {
                QCOMPARE(Image.size(), QSize(1, 1));
                QVERIFY(Image.pixelColor(0, 0).red() > 250);
            }
            if (Path.contains("12bpc"))
            {
                QCOMPARE(Image.format(), QImage::Format_RGBA64);
                QVERIFY(!Image.text("ImagePreview").isEmpty());
            }
        }
        const QByteArray Invalid("\0\0\0\x18"
                                 "ftypavif\0\0\0\0avifmif1",
                                 24);
        QBuffer B;
        B.setData(Invalid);
        B.open(QIODevice::ReadOnly);
        QImageReader Bad(&B);
        QVERIFY(Bad.read().isNull());
    }
    void jpeg2000OpensAsImage_data()
    {
        QTest::addColumn<QString>("Suffix");
        QTest::newRow("jp2") << QStringLiteral("JP2");
        QTest::newRow("j2k") << QStringLiteral("j2k");
        QTest::newRow("jpf") << QStringLiteral("jpf");
    }
    void jpeg2000OpensAsImage()
    {
        QFETCH(QString, Suffix);
        // Lossless 16×16 red JP2 encoded with FFmpeg's JPEG 2000 encoder.
        const auto Jp2 = QByteArray::fromHex(
            "0000000c6a5020200d0a870a00000014667479706a703220000000006a7032200000002d6a7032680000001669686472"
            "00000010000000100003080700000000000f636f6c7201000000000010000000a36a703263ff4fff51002f000000000010"
            "000000100000000000000000000001000000010000000000000000000003070101070101070101ff52000c000000010006"
            "02020001ff5c00162040484850484850484850484850484850484850ff64001100014c61766336322e32382e313032ff9000"
            "0a00000000002d0001ff93df6810008fff000807ff000807000000000000000000000000000000000000ffd9");
        const QByteArray CodestreamMarker("\xff\x4f\xff\x51", 4);
        const auto Codestream = Jp2.indexOf(CodestreamMarker);
        QVERIFY(Codestream >= 0);
        const auto Bytes = Suffix == "j2k" ? Jp2.mid(Codestream) : Jp2;
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Name = "scan." + Suffix;
        const auto Path = Root.filePath(Name);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();

        QVERIFY(IsImageFile(Path));
        QImage Preview;
        const auto Document = ReadDocumentFile(Path, {}, false, [&](QImage Image) { Preview = std::move(Image); });
        QVERIFY(Document.HasValue());
        QCOMPARE(Document.Value().viewId_, QStringLiteral("image"));
        QCOMPARE(Document.Value().image_.size(), QSize(16, 16));
        QVERIFY(Document.Value().image_.pixelColor(0, 0).red() >= 250);
        QCOMPARE(Preview, Document.Value().image_);

        const auto ArchivePath = Root.filePath("scans.cbz");
        QZipWriter Writer(ArchivePath);
        Writer.addFile(Name, Bytes);
        Writer.close();
        QCOMPARE(Writer.status(), QZipWriter::NoError);
        const auto Book = OpenImageBook(ArchivePath);
        QVERIFY(Book.HasValue());
        const auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().image_, Document.Value().image_);
    }
    void jpeg2000ScaledPreviewUsesReducedResolution()
    {
        QImage Source(3073, 2049, QImage::Format_RGB32);
        QVERIFY(!Source.isNull());
        Source.fill(qRgb(192, 48, 24));
        QByteArray Bytes;
        QBuffer Output(&Bytes);
        QVERIFY(Output.open(QIODevice::WriteOnly));
        QImageWriter Writer(&Output, "jp2");
        Writer.setQuality(100);
        QVERIFY2(Writer.write(Source), qPrintable(Writer.errorString()));
        Output.close();

        QList<qint64> ScaledTimes, FullTimes;
        for (auto Run = 0; Run < 3; ++Run) {
            QElapsedTimer Timer;
            Timer.start();
            const auto Preview = ImagePartialDecoder::DecodeCompletePreview(Bytes, QSize(800, 600));
            ScaledTimes.append(Timer.nsecsElapsed() / 1000000);
            QVERIFY(!Preview.isNull());
            QCOMPARE(Preview.size(), QSize(800, 533));
            QCOMPARE(Preview.pixelColor(400, 200), Source.pixelColor(400, 200));
            QBuffer Input(&Bytes);
            QVERIFY(Input.open(QIODevice::ReadOnly));
            QImageReader Reader(&Input, "jp2");
            Timer.restart();
            const auto Full = Reader.read();
            FullTimes.append(Timer.nsecsElapsed() / 1000000);
            QCOMPARE(Full.size(), Source.size());
        }
        std::sort(ScaledTimes.begin(), ScaledTimes.end());
        std::sort(FullTimes.begin(), FullTimes.end());
        qInfo() << "JP2 3073x2049 decode median ms, scaled" << ScaledTimes[1] << "full" << FullTimes[1];
    }
    void jpegxlProgressivePreviewBeforeEndOfInput()
    {
        constexpr int Width = 1024, Height = 1024;
        std::unique_ptr<JxlEncoder, decltype(&JxlEncoderDestroy)> Encoder(JxlEncoderCreate(nullptr), JxlEncoderDestroy);
        QVERIFY(Encoder);
        JxlBasicInfo Info;
        JxlEncoderInitBasicInfo(&Info);
        Info.xsize = Width;
        Info.ysize = Height;
        Info.bits_per_sample = 8;
        Info.num_color_channels = 3;
        QCOMPARE(JxlEncoderSetBasicInfo(Encoder.get(), &Info), JXL_ENC_SUCCESS);
        JxlColorEncoding Color;
        JxlColorEncodingSetToSRGB(&Color, JXL_FALSE);
        QCOMPARE(JxlEncoderSetColorEncoding(Encoder.get(), &Color), JXL_ENC_SUCCESS);
        auto* Frame = JxlEncoderFrameSettingsCreate(Encoder.get(), nullptr);
        QVERIFY(Frame);
        QCOMPARE(JxlEncoderFrameSettingsSetOption(Frame, JXL_ENC_FRAME_SETTING_EFFORT, 3), JXL_ENC_SUCCESS);
        QCOMPARE(JxlEncoderFrameSettingsSetOption(Frame, JXL_ENC_FRAME_SETTING_PROGRESSIVE_AC, 1), JXL_ENC_SUCCESS);
        QCOMPARE(JxlEncoderFrameSettingsSetOption(Frame, JXL_ENC_FRAME_SETTING_PROGRESSIVE_DC, 1), JXL_ENC_SUCCESS);
        QCOMPARE(JxlEncoderSetFrameDistance(Frame, 1.0f), JXL_ENC_SUCCESS);
        const JxlPixelFormat Format{3, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
        QByteArray Pixels(Width * Height * 3, Qt::Uninitialized);
        QRandomGenerator Random(1234);
        for (auto& Pixel : Pixels) Pixel = char(Random.generate() & 255);
        QCOMPARE(JxlEncoderAddImageFrame(Frame, &Format, Pixels.constData(), Pixels.size()), JXL_ENC_SUCCESS);
        JxlEncoderCloseInput(Encoder.get());
        QByteArray Bytes(Pixels.size() * 2, Qt::Uninitialized);
        auto* Next = reinterpret_cast<uint8_t*>(Bytes.data());
        size_t Available = Bytes.size();
        QCOMPARE(JxlEncoderProcessOutput(Encoder.get(), &Next, &Available), JXL_ENC_SUCCESS);
        Bytes.chop(qsizetype(Available));
        QVERIFY(Bytes.size() > 768 * 1024);

        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Path = Root.filePath("progressive.JXL");
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        QVERIFY(IsImageFile(Path));

        hc::storage::OperationContext Context;
        quint64 Read = 0;
        int Chunks = 0;
        Context.reportProgress_ = [&](const hc::storage::OperationContext::Progress& Progress) {
            Read = Progress.bytesDone_;
            if (++Chunks == 2) QThread::msleep(125);
        };
        QImage Interim;
        const auto Result = ReadDocumentFile(Path, Context, false, [&](QImage Image) {
            if (Read < quint64(Bytes.size()) && Interim.isNull()) Interim = std::move(Image);
        }, QSize(300, 300));
        QVERIFY(Result.HasValue());
        QCOMPARE(Result.Value().viewId_, QStringLiteral("image"));
        QCOMPARE(Result.Value().image_.size(), QSize(Width, Height));
        QVERIFY(!Interim.isNull());
        QCOMPARE(Interim.size(), QSize(256, 256));
        QVERIFY(Interim.pixelColor(128, 128).alpha() > 0);
        auto WireFrame = EncodeLoadingImageFrame(Interim);
        QCOMPARE(DecodeLoadingImageFrame(WireFrame).size(), QSize(192, 192));
        WireFrame["height"] = 2;
        QVERIFY(DecodeLoadingImageFrame(WireFrame).isNull());

        QZipWriter Writer(Root.filePath("scans.cbz"));
        Writer.addFile("progressive.jxl", Bytes);
        Writer.close();
        QCOMPARE(Writer.status(), QZipWriter::NoError);
        const auto Book = OpenImageBook(Root.filePath("scans.cbz"));
        QVERIFY(Book.HasValue());
        const auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().image_, Result.Value().image_);
    }

private:
    static QByteArray photoshopFixture(bool Large, quint16 Compression, bool Merged = true)
    {
        QByteArray Resources;
        if (!Merged) {
            QDataStream Block(&Resources, QIODevice::WriteOnly);
            Block.writeRawData("8BIM", 4);
            Block << quint16(1057) << quint16(0) << quint32(5) << quint32(1) << quint8(0) << quint8(0);
        }
        QByteArray Bytes;
        QDataStream Stream(&Bytes, QIODevice::WriteOnly);
        Stream.writeRawData("8BPS", 4);
        Stream << quint16(Large ? 2 : 1) << quint32(0) << quint16(0) << quint16(3)
            << quint32(1) << quint32(2) << quint16(8) << quint16(3);
        Stream << quint32(0) << quint32(Resources.size());
        Stream.writeRawData(Resources.constData(), Resources.size());
        if (Large) Stream << quint64(0); else Stream << quint32(0);
        Stream << Compression;
        if (Compression == 1) {
            for (auto Channel = 0; Channel < 3; ++Channel) {
                if (Large) Stream << quint32(3); else Stream << quint16(3);
            }
            Stream.writeRawData("\x01\xa0\x0f\x01\x28\xa0\x01\x46\x55", 9);
        } else {
            Stream.writeRawData("\xa0\x0f\x28\xa0\x46\x55", 6);
        }
        return Bytes;
    }

private slots:
    void additionalImageFormatsOpenAsImages_data()
    {
        QTest::addColumn<QString>("Suffix");
        QTest::addColumn<QByteArray>("Bytes");
        QTest::addColumn<QColor>("FirstPixel");
        const QColor Opaque(160, 40, 70);
        QTest::newRow("qoi") << QStringLiteral("QOI")
            << QByteArray::fromHex("716f696600000002000000010400ffa0284678ff0fa055ff0000000000000001")
            << QColor(160, 40, 70, 120);

        QByteArray Dds;
        QDataStream DdsHeader(&Dds, QIODevice::WriteOnly);
        DdsHeader.setByteOrder(QDataStream::LittleEndian);
        DdsHeader.writeRawData("DDS ", 4);
        DdsHeader << quint32(124) << quint32(0x100f) << quint32(1) << quint32(2) << quint32(8) << quint32(0) << quint32(0);
        for (auto I = 0; I < 11; ++I) DdsHeader << quint32(0);
        DdsHeader << quint32(32) << quint32(0x41) << quint32(0) << quint32(32)
            << quint32(0x00ff0000) << quint32(0x0000ff00) << quint32(0x000000ff) << quint32(0xff000000)
            << quint32(0x1000) << quint32(0) << quint32(0) << quint32(0) << quint32(0);
        DdsHeader.writeRawData("\x46\x28\xa0\xff\x55\xa0\x0f\xff", 8);
        QTest::newRow("dds") << QStringLiteral("dds") << Dds << Opaque;

        QByteArray Pcx(128, '\0');
        Pcx[0] = 10; Pcx[1] = 5; Pcx[2] = 1; Pcx[3] = 8;
        Pcx[8] = 1; Pcx[65] = 3; Pcx[66] = 2; Pcx[68] = 1;
        Pcx.append("\xa0\x0f\x28\xa0\x46\x55", 6);
        QTest::newRow("pcx") << QStringLiteral("pcx") << Pcx << Opaque;
        QTest::newRow("psd-raw") << QStringLiteral("psd") << photoshopFixture(false, 0) << Opaque;
        QTest::newRow("psd-rle") << QStringLiteral("psd") << photoshopFixture(false, 1) << Opaque;
        QTest::newRow("psb-raw") << QStringLiteral("psb") << photoshopFixture(true, 0) << Opaque;
        QTest::newRow("psb-rle") << QStringLiteral("psb") << photoshopFixture(true, 1) << Opaque;
    }

    void additionalImageFormatsOpenAsImages()
    {
        QFETCH(QString, Suffix);
        QFETCH(QByteArray, Bytes);
        QFETCH(QColor, FirstPixel);
        QTemporaryDir Directory;
        QVERIFY(Directory.isValid());
        const auto Name = QStringLiteral("image.") + Suffix;
        const auto Path = Directory.filePath(Name);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        QVERIFY(IsImageFile(Path));
        const auto Open = ReadDocumentFile(Path);
        QVERIFY2(Open.HasValue(), Open.HasValue() ? "" : Open.Failure().code_.c_str());
        QCOMPARE(Open.Value().viewId_, QStringLiteral("image"));
        QCOMPARE(Open.Value().image_.size(), QSize(2, 1));
        QCOMPARE(Open.Value().image_.pixelColor(0, 0), FirstPixel);
        QCOMPARE(Open.Value().image_.pixelColor(1, 0), QColor(15, 160, 85));

        const auto ArchivePath = Directory.filePath("images.cbz");
        QZipWriter Archive(ArchivePath);
        Archive.addFile(Name, Bytes);
        Archive.close();
        QCOMPARE(Archive.status(), QZipWriter::NoError);
        const auto Book = OpenImageBook(ArchivePath);
        QVERIFY(Book.HasValue());
        const auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().image_, Open.Value().image_);

        if (Suffix == "dds" || Suffix == "psd" || Suffix == "psb") {
            DocumentWorkspaceWidget Workspace(Directory.filePath("recovery"), false);
            Workspace.Handle({{"action", "open"}, {"path", Path}});
            const auto State = [&] { return Workspace.Snapshot()["documents"].toArray().first().toObject(); };
            QTRY_COMPARE(State()["lifecycle"].toString(), QStringLiteral("ready"));
            QVERIFY(!State()["canSave"].toBool());
            QVERIFY(State()["canSaveAs"].toBool());
        }
    }

    void photoshopCompositeErrors_data()
    {
        QTest::addColumn<QByteArray>("Bytes");
        QTest::addColumn<QString>("Code");
        QTest::newRow("absent") << photoshopFixture(false, 0, false) << QStringLiteral("photoshop-composite-absent");
        QTest::newRow("zip") << photoshopFixture(true, 2) << QStringLiteral("photoshop-composite-zip");
        QTest::newRow("zip-prediction") << photoshopFixture(true, 3) << QStringLiteral("photoshop-composite-zip");
    }

    void photoshopCompositeErrors()
    {
        QFETCH(QByteArray, Bytes);
        QFETCH(QString, Code);
        QTemporaryDir Directory;
        const auto Path = Directory.filePath("composite.psd");
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        const auto Open = ReadDocumentFile(Path);
        QVERIFY(!Open.HasValue());
        QCOMPARE(QString::fromStdString(Open.Failure().code_), Code);

        const auto ArchivePath = Directory.filePath("images.cbz");
        QZipWriter Archive(ArchivePath);
        Archive.addFile("composite.psd", Bytes);
        Archive.close();
        QCOMPARE(Archive.status(), QZipWriter::NoError);
        const auto Book = OpenImageBook(ArchivePath);
        QVERIFY(Book.HasValue());
        const auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(!Page.HasValue());
        QCOMPARE(QString::fromStdString(Page.Failure().code_), Code);
    }
    void animatedFramesDoNotBlockOrModify()
    {
        const auto Bytes =
            QByteArray::fromHex("47494638396101000100800000ff000000ff0021ff0b4e45545343415045322e30030100000021f904000a"
                                "0000002c000000000100010000020244010021f904000a0000002c00000000010001000002024c01003b");
        ImageFramePlayer Player;
        QSignalSpy Frames(&Player, &ImageFramePlayer::Frame);
        Player.Load(Bytes);
        QTRY_COMPARE(Frames.count(), 1);
        QVERIFY(Player.Supported());
        const auto First = qvariant_cast<QImage>(Frames.at(0).at(0));
        Player.Step(1);
        QTRY_COMPARE(Frames.count(), 2);
        const auto Second = qvariant_cast<QImage>(Frames.at(1).at(0));
        QVERIFY(First != Second);
        Player.Play(true);
        QTRY_VERIFY(Frames.count() > 2);
        Player.Play(false);
        QVERIFY(!Player.Playing());
    }
    void animatedWebpFramePlayback()
    {
        QFile File(QFINDTESTDATA("fixtures/animated-colors.webp"));
        QVERIFY(File.open(QIODevice::ReadOnly));ImageFramePlayer Player;QSignalSpy Frames(&Player,&ImageFramePlayer::Frame);
        Player.Load(File.readAll());QTRY_COMPARE(Frames.count(),1);QVERIFY(Player.Supported());
        const auto First=qvariant_cast<QImage>(Frames.at(0).at(0));Player.Step(1);QTRY_COMPARE(Frames.count(),2);
        const auto Second=qvariant_cast<QImage>(Frames.at(1).at(0));QVERIFY(First!=Second);
        QVERIFY(First.pixelColor(0,0).red()>200);QVERIFY(Second.pixelColor(0,0).green()>200);
        Player.Play(true);QTRY_VERIFY(Frames.count()>2);Player.Clear();QVERIFY(!Player.Playing());
    }
    void archiveCatalogReadsSortedOrdinals()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("book 01권.cbz");
        {
            QZipWriter Zip(Path);
            Zip.addFile("10.png", Png(Qt::blue));
            Zip.addFile("2.png", Png(Qt::green));
            Zip.addFile("1.png", Png(Qt::red));
            Zip.addFile("__MACOSX/ignored.png", Png());
            Zip.close();
        }
        auto Book = OpenImageBook(Path);
        QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
        auto Index = [&](QString Name)
        {
            for (int I = 0; I < Book.Value()->pages_.size(); ++I)
                if (Book.Value()->pages_[I].name_ == Name)
                    return I;
            return -1;
        };
        QVERIFY(Index("__MACOSX/ignored.png") == -1);
        auto Last = ReadImagePage(Book.Value(), Index("10.png"));
        QVERIFY2(Last.HasValue(), Last.HasValue() ? "" : Last.Failure().code_.c_str());
        QCOMPARE(Last.Value().image_.pixelColor(0, 0), QColor(Qt::blue));
        auto Previous = ReadImagePage(Book.Value(), Index("1.png"));
        QVERIFY(Previous.HasValue());
        QCOMPARE(Previous.Value().image_.pixelColor(0, 0), QColor(Qt::red));
        QVERIFY(!QFile::exists(Root.filePath("escape.png")));
    }
    void numberedImageChapterDetection()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        for (const auto& Folder : {"2026", "여행 2026", "작품 1권", "작품 2회", "작품 vol.3"}) {
            const auto Path = Root.filePath(QString::fromUtf8(Folder));
            Fixture(Path);
            const bool Expected = QString::fromUtf8(Folder).startsWith("작품");
            for (int I = 1; I <= 3; ++I) {
                auto Book = DetectImageChapter(Path + QString("/%1.png").arg(I), {});
                QCOMPARE(bool(Book), Expected);
                if (Book) QCOMPARE(Book->selectedPage_, I - 1);
            }
            for (const auto& Name : {"cover.png", "9.png", "10.png"}) {
                const auto File = QDir(Path).filePath(Name);
                QVERIFY(Picture().save(File));
                QVERIFY(!DetectImageChapter(File, {}));
            }
        }
    }
    void numberedImageChapterOpening_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::addColumn<bool>("Quick");
        QTest::newRow("viewer") << true << false;
        QTest::newRow("editor") << false << false;
        QTest::newRow("quick-preview") << true << true;
    }
    void numberedImageChapterOpening()
    {
        QFETCH(bool, Hosted);
        QFETCH(bool, Quick);
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Pattern = QStringLiteral("[연재 작품 %1화]");
        const auto First = Root.filePath(Pattern.arg(9));
        const auto Last = Root.filePath(Pattern.arg(10));
        for (const auto& Folder : {First, Last, Root.filePath("[다른 작품 10화]"), Root.filePath("[연재 작품 10권]")}) {
            QVERIFY(QDir().mkpath(Folder));
            for (int I = 0; I < 5; ++I)
                QVERIFY(Picture(I == 1 ? Qt::blue : Qt::red).save(Folder + QString("/%1.jpg").arg(I, 4, 10, QChar('0'))));
        }
        {
            auto Book = OpenImageBook(First);
            QVERIFY(Book.HasValue());
            ImageReadingView Previous;
            Previous.Load(Book.Value());
            Previous.GoTo(4);
            Previous.SavePosition();
        }
        const auto File = First + "/0001.jpg";
        DocumentWorkspaceWidget W(Root.filePath("recovery"), Hosted);
        W.setProperty("hc.quickPreview", Quick);
        W.resize(800, 600);
        W.show();
        W.Handle({{"action", Hosted ? "openHost" : "open"}, {"path", File}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto* Pane = W.findChild<DocumentViewPane*>();
        QVERIFY(Pane);
        QCOMPARE(Document(W)["path"].toString(), File);
        if (Quick) {
            QCOMPARE(Pane->Kind(), DocumentViewKind::Image);
            QTRY_VERIFY_WITH_TIMEOUT(W.RequestClose(), 20000);
            return;
        }
        auto* Reader = Pane->findChild<ImageReadingView*>();
        QVERIFY(Reader);
        QCOMPARE(Pane->Kind(), DocumentViewKind::Comic);
        QCOMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Comic));
        QCOMPARE(Reader->State()["book"].toString(), First);
        QCOMPARE(Reader->State()["pageCount"].toInt(), 5);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedName"].toString(), QString("0001.jpg"), 20000);
        QVERIFY(Reader->CurrentImage().pixelColor(0, 0).blue() > 240);
        if (Hosted) {
            Pane->SetReadingSource(QDir::toNativeSeparators(File), {});
            QVERIFY(!Reader->State()["openingVolume"].toBool());
        }
        const auto Id = Document(W)["documentId"].toString();
        Pane->Focus();
        QTest::keyClick(Reader, Qt::Key_BracketRight);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(), Last, 20000);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedName"].toString(), QString("0000.jpg"), 20000);
        QTest::keyClick(Reader, Qt::Key_BracketLeft);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(), First, 20000);
        QCOMPARE(Reader->State()["page"].toInt(), 0);
        Reader->SetAutomaticNext(true);
        Reader->GoTo(4);
        Reader->Move(1, true);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(), Last, 20000);
        QCOMPARE(Document(W)["documentId"].toString(), Id);
        QTRY_VERIFY_WITH_TIMEOUT(W.RequestClose(), 20000);
    }
    void nextVolumeConservativeMatching()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("1984 01권"));
        Fixture(Root.filePath("1984 02권"));
        Fixture(Root.filePath("1984 04권"));
        Fixture(Root.filePath("1984 02화"));
        QCOMPARE(NextImageBooks(Root.filePath("1984 01권")), QStringList{Root.filePath("1984 02권")});
        QVERIFY(NextImageBooks(Root.filePath("1984 02권")).isEmpty());
        QFile Z(Root.filePath("1984 02권.cbz"));
        QVERIFY(Z.open(QIODevice::WriteOnly));
        Z.close();
        QCOMPARE(NextImageBooks(Root.filePath("1984 01권")).size(), 2);
    }
    void numberedZipVolumeNavigation_data()
    {
        QTest::addColumn<QString>("Pattern");
        QTest::addColumn<QStringList>("Numbers");
        const auto Sequential = [](int Count) {
            QStringList Numbers;
            for (int Number = 1; Number <= Count; ++Number)
                Numbers << QStringLiteral("%1").arg(Number, 2, 10, QLatin1Char('0'));
            return Numbers;
        };
        QTest::newRow("last-with-unit") << QStringLiteral("황천의 츠가이 %1.zip") << QStringList{"10", "11", "12권"};
        QTest::newRow("numbers") << QStringLiteral("%1.zip") << Sequential(16);
        QTest::newRow("attached-number") << QStringLiteral("코믹%1.zip") << Sequential(12);
        QTest::newRow("dot-number") << QStringLiteral("Aa.%1.zip") << Sequential(12);
        QTest::newRow("series-part") << QStringLiteral("쿵후보이 친미 3부 레전드 %1권.zip") << Sequential(28);
        QTest::newRow("years-and-title-digit") << QStringLiteral("1992-1999 H2 %1.ZIP") << Sequential(34);
        QTest::newRow("marker-in-title") << QStringLiteral("제1화의 비밀 %1권.zip") << Sequential(3);
        QTest::newRow("dot-separated-ebook") << QStringLiteral("의룡.v%1.(eBook).zip") << Sequential(25);
        QTest::newRow("ebook-fractions") << QStringLiteral("의룡.v%1.(ebook).zip")
                                        << QStringList{"01", "01.1", "02", "03.0"};
    }
    void numberedZipVolumeNavigation()
    {
        QFETCH(QString, Pattern);
        QFETCH(QStringList, Numbers);
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        QStringList Volumes;
        for (const auto &Number : Numbers) {
            const auto Path = Root.filePath(Pattern.arg(Number));
            QFile File(Path);
            QVERIFY(File.open(QIODevice::WriteOnly));
            Volumes << Path;
        }
        for (const auto* Name : {"other 10.zip", "10.txt", "notes.zip", "쿵후보이 친미 2부 레전드 10권.zip",
                                 "1992-1999 H1 10.ZIP", "1991-1999 H2 10.ZIP",
                                 "의룡.v02.(Scan).zip", "다른 작품.v02.(eBook).zip"}) {
            QFile File(Root.filePath(Name));
            QVERIFY(File.open(QIODevice::WriteOnly));
        }
        QVERIFY(NextImageBooks(Volumes.first(), -1).isEmpty());
        for (qsizetype Index = 1; Index < Volumes.size(); ++Index) {
            QCOMPARE(NextImageBooks(Volumes[Index - 1]), QStringList{Volumes[Index]});
            QCOMPARE(NextImageBooks(Volumes[Index], -1), QStringList{Volumes[Index - 1]});
        }
        QVERIFY(NextImageBooks(Volumes.last()).isEmpty());
        QVERIFY(NextImageBooks(Root.filePath("notes.zip")).isEmpty());
    }
    void pairedZipVolumeNavigation()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto First = Root.filePath("쇼트 프로그램 전권.zip");
        const auto Last = Root.filePath("쇼트 프로그램 후권 (완결).zip");
        for (const auto& Path : {First, Last, Root.filePath("[Cover].jpg"), Root.filePath("다른 작품 후권.zip"),
                                 Root.filePath("쇼트 프로그램 02권.zip")}) {
            QFile File(Path);
            QVERIFY(File.open(QIODevice::WriteOnly));
        }
        QCOMPARE(NextImageBooks(First), QStringList{Last});
        QCOMPARE(NextImageBooks(Last, -1), QStringList{First});
        QVERIFY(NextImageBooks(First, -1).isEmpty());
        QVERIFY(NextImageBooks(Last).isEmpty());
    }
    void archiveChapterNavigation_data()
    {
        QTest::addColumn<QStringList>("Chapters");
        QTest::newRow("volumes-and-extra") << QStringList{"[Quo Vadis 01권]", "[Quo Vadis 02권]",
            "[Quo Vadis 10권]", "[Quo Vadis 20권]", "[Quo Vadis 외전 칠흑의 옥좌 정적의 회랑]"};
        QTest::newRow("fraction-and-next-series") << QStringList{"철야의 노래 35화", "철야의 노래 35.5화",
            "철야의 노래 36화", "철야의 노래 200화", "철야의 노래 200.1화", "철야의 노래 낙원편 1화", "철야의 노래 낙원편 2화"};
        QTest::newRow("unnumbered-extras") << QStringList{"다이쇼시대 소녀 전래동화 33화", "다이쇼시대 소녀 전래동화 33.5화",
            "다이쇼시대 소녀 전래동화 34화", "다이쇼시대 소녀 전래동화 에필로그", "다이쇼시대 소녀 전래동화 특별편",
            "다이쇼시대 소녀 전래동화 특별편 2화", "다이쇼시대 소녀 전래동화 특별편 3화", "다이쇼시대 소녀 전래동화 헤이세이시대 소녀 전래동화"};
        QTest::newRow("split-volumes") << QStringList{"1-1권", "1-2권"};
        QTest::newRow("split-episodes") << QStringList{"[1-1화]", "[1-2화]", "[2-1화]", "[2-2화]", "[14화]",
            "[15화]", "[15-2화]", "[16화]", "[16-2화]", "[16-3화]", "[16-4화]", "[23화]", "[24화]", "[24-2화]", "[25화]"};
    }
    void archiveChapterNavigation()
    {
        QFETCH(QStringList, Chapters);
        QTemporaryDir Root;
        const auto Path = Root.filePath("작품.zip");
        QZipWriter Zip(Path);
        const auto Bytes = Png();
        // Both archive order and page-name lexical order differ from reading order.
        for (auto Folder = Chapters.crbegin(); Folder != Chapters.crend(); ++Folder) {
            for (const auto* Name : {"10.png", "2.png"})
                Zip.addFile("wrapper/" + *Folder + "/scans/" + Name, Bytes);
        }
        Zip.close();
        QCOMPARE(Zip.status(), QZipWriter::NoError);
        auto Book = OpenImageBook(Path);
        QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
        QCOMPARE(Book.Value()->chapterStarts_.size(), Chapters.size());
        for (const auto Mode : {ImageReadingView::Comic, ImageReadingView::Webtoon}) {
            ImageReadingView View;
            View.Load(Book.Value());
            View.SetMode(Mode);
            View.GoTo(0);
            for (int I = 0; I < Chapters.size(); ++I) {
                QCOMPARE(View.CurrentName(), "wrapper/" + Chapters[I] + "/scans/2.png");
                View.GoTo(2 * I + 1);
                QCOMPARE(View.CurrentName(), "wrapper/" + Chapters[I] + "/scans/10.png");
                if (I + 1 < Chapters.size()) View.OpenVolume(1);
            }
            for (int I = Chapters.size() - 2; I >= 0; --I) {
                View.OpenVolume(-1);
                QCOMPARE(View.CurrentName(), "wrapper/" + Chapters[I] + "/scans/2.png");
            }
        }
    }
    void splitEpisodeVolumeNavigation()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        QStringList Episodes{"1-1화", "1-2화", "1-3", "2-1", "2-2", "3-1", "3-2화",
                             "4-1화", "4-2화", "5-1화", "5-2화"};
        for (int Issue = 6; Issue <= 25; ++Issue)
            Episodes << QStringLiteral("%1화").arg(Issue);
        Episodes << QStringLiteral("26화 완결");
        QStringList Paths;
        for (const auto &Episode : Episodes)
            Paths << Root.filePath(QStringLiteral("메이의 메이든 %1.zip").arg(Episode));
        const auto Page = Png();
        for (const auto &Path : Paths)
        {
            QZipWriter Zip(Path);
            Zip.addFile("1.png", Page);
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
        }
        for (const auto &Name : {"다른 작품 1-2화.zip", "메이의 메이든 1-2권.zip",
                                 "메이의 메이든 1-2화 특별판.zip", "메이의 메이든 1-2화.txt"})
        {
            QFile Other(Root.filePath(Name));
            QVERIFY(Other.open(QIODevice::WriteOnly));
        }
        QVERIFY(NextImageBooks(Paths.first(), -1).isEmpty());
        for (qsizetype Index = 1; Index < Paths.size(); ++Index)
        {
            QCOMPARE(NextImageBooks(Paths[Index - 1]), QStringList{Paths[Index]});
            QCOMPARE(NextImageBooks(Paths[Index], -1), QStringList{Paths[Index - 1]});
        }
        QVERIFY(NextImageBooks(Paths.last()).isEmpty());

        auto Book = OpenImageBook(Paths[2]);
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.Load(Book.Value(), Picture());
        View.SetAutomaticNext(true);
        View.Move(1, true);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["book"].toString(), Paths[3], 20000);
        View.OpenVolume(-1);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["book"].toString(), Paths[2], 20000);
    }
    void virtualScrollModeAndPosition()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 12);
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(400, 500);
        View.Load(Book.Value(), Picture());
        View.SetMode(ImageReadingView::Webtoon);
        View.SetFit(2);
        View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(), 20000);
        View.GoTo(7, .25);
        QCOMPARE(View.State()["page"].toInt(), 7);
        View.SavePosition();
        QVERIFY(View.verticalScrollBar()->maximum() > 0);
        View.SetFilter("spline36");
        View.resize(520, 600);
        QCOMPARE(View.State()["page"].toInt(), 7);
        View.Move(1, true);
        QCOMPARE(View.State()["page"].toInt(), 8);
        View.SetRightToLeft(true);
        View.SetMode(ImageReadingView::Comic);
        QCOMPARE(View.State()["page"].toInt(), 8);
        View.Cancel();
    }
    void imagePresentationDoesNotWaitForRefinement()
    {
        DocumentViewPane Pane;Pane.resize(900,600);
        TextInput Input;Input.viewId_="image";Input.path_="presentation.png";
        Input.image_=Picture(Qt::blue,QSize(3500,2400));
        QVERIFY(Pane.Load(Input,false,false));
        QVERIFY(Pane.IsBusy());
        Pane.ShowLoadingPreview(Picture(Qt::red));
        QVERIFY(Pane.HasLoadingPreview());QVERIFY(Pane.ImagePresentationReady());QVERIFY(Pane.IsBusy());
        Pane.ShowLoadingPreview({});QVERIFY(!Pane.HasLoadingPreview());
        // The host keeps the pane hidden until this state is published.
        QTRY_VERIFY_WITH_TIMEOUT(Pane.ImagePresentationReady(),10000);
        QCOMPARE(Pane.findChild<QImageView*>()->Content(),Input.image_);
    }
    void failedInitialSizeRetriesAfterResize()
    {
        QImageView View;View.resize(30,30);
        auto* Scroll=View.findChild<QScrollArea*>();QVERIFY(Scroll);
        // Keep the initial physical target tiny at every desktop DPR.
        Scroll->viewport()->setFixedSize(1,1);
        View.LoadContent(Picture(Qt::blue,QSize(5000,7000)),"large.png",false);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),10000);
        QCOMPARE(View.RenderError(),QString("image-render-footprint-budget"));
        Scroll->viewport()->setMinimumSize(0,0);
        Scroll->viewport()->setMaximumSize(QWIDGETSIZE_MAX,QWIDGETSIZE_MAX);
        View.resize(1000,700);View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering() && View.RenderError().isEmpty(),10000);
        QVERIFY(View.HasDisplayImage());
    }
    void commonCodecPreviewPreservesFullInput_data()
    {
        QTest::addColumn<QByteArray>("Format");
        for(const auto& Format:QList<QByteArray>{"PNG","JPEG","BMP","TIFF","WEBP"})
            QTest::newRow(Format.constData())<<Format;
    }
    void commonCodecPreviewPreservesFullInput()
    {
        QFETCH(QByteArray,Format);QTemporaryDir Root;
        const auto Path=Root.filePath("image."+QString::fromLatin1(Format).toLower());
        QImage Original=Picture(Qt::cyan,QSize(2400,1800));
        if(!Original.save(Path,Format.constData()))QSKIP("Optional codec writer unavailable");
        QFile File(Path);QVERIFY(File.open(QIODevice::ReadOnly));const auto Bytes=File.readAll();File.close();
        ImageDecodeCache::Clear();int Previews=0;
        const auto Input=ReadDocumentFile(Path,{},false,[&](QImage Image){
            ++Previews;QVERIFY(!Image.isNull());QVERIFY(Image.width()<=1024*DisplayDecodeReserve);QVERIFY(Image.height()<=1024*DisplayDecodeReserve);
        });
        QVERIFY(Input.HasValue());QVERIFY(Previews>0);QCOMPARE(Input.Value().image_.size(),Original.size());
        QCOMPARE(Input.Value().bytes_,Bytes);QCOMPARE(Input.Value().hash_,QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256));
        ImageDecodeCache::Clear();std::stop_source Stop;hc::storage::OperationContext Context;Context.stopToken_=Stop.get_token();
        const auto Cancelled=ReadDocumentFile(Path,Context,false,[&](QImage){Stop.request_stop();});
        QVERIFY(!Cancelled.HasValue());QCOMPARE(Cancelled.Failure().category_,hc::storage::ErrorCategory::Cancelled);
        QVERIFY(!ImageDecodeCache::Find(Path).has_value());
    }
    void jpegPublishesBoundedPreviewBeforeCompletion()
    {
        QTemporaryDir Root;QImage Image(1400,1400,QImage::Format_RGB32);quint32 Seed=1;
        for(int Y=0;Y<Image.height();++Y){auto* Row=reinterpret_cast<QRgb*>(Image.scanLine(Y));
            for(int X=0;X<Image.width();++X){Seed=Seed*1664525U+1013904223U;Row[X]=0xff000000U|(Seed>>8);}}
        const auto Path=Root.filePath("large.jpg");QVERIFY(Image.save(Path,"JPEG",98));QVERIFY(QFileInfo(Path).size()>1024*1024);
        QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly));
        ImagePartialDecoder Decoder({600, 400}); QImage Early;
        const auto Publish = [&](QImage Frame) { Early = std::move(Frame); };
        auto Bytes = File.read(4096); Decoder.Update(Bytes, Publish);
        QTest::qWait(35);
        Bytes += File.read(768 * 1024); QVERIFY(!File.atEnd());
        Decoder.Update(Bytes, Publish); QVERIFY(!Early.isNull());
        QVERIFY(Early.width() <= 600 && Early.height() <= 400);
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());int Count=0;QSize PreviewSize;
        auto Page=ReadImagePage(Book.Value(),0,{},[&](QImage Preview){++Count;PreviewSize=Preview.size();});
        QVERIFY(Page.HasValue());QVERIFY(Count>0);QVERIFY(PreviewSize.width()<=1024&&PreviewSize.height()<=1024);
        QCOMPARE(Page.Value().image_.size(),Image.size());QVERIFY(Page.Value().warning_.isEmpty());
        ImageDecodeCache::Clear();int StandalonePreviews=0;
        auto Single=ReadDocumentFile(Path,{},false,[&](QImage Preview){++StandalonePreviews;QVERIFY(Preview.width()<=1024);});
        QVERIFY(Single.HasValue());QVERIFY(StandalonePreviews>0);QCOMPARE(Single.Value().image_.size(),Image.size());
        ImageDecodeCache::Clear();std::stop_source Stop;hc::storage::OperationContext Context;Context.stopToken_=Stop.get_token();
        auto Cancelled=ReadDocumentFile(Path,Context,false,[&](QImage){Stop.request_stop();});
        QVERIFY(!Cancelled.HasValue());QCOMPARE(Cancelled.Failure().category_,hc::storage::ErrorCategory::Cancelled);
    }
    void partialPngAndWebpPreserveAvailableRows_data(){QTest::addColumn<QByteArray>("Format");QTest::newRow("png")<<QByteArray("PNG");QTest::newRow("webp")<<QByteArray("WEBP");}
    void partialPngAndWebpPreserveAvailableRows()
    {
        QFETCH(QByteArray,Format);QImage Original(320,360,QImage::Format_RGBA8888);quint32 Seed=31;
        for(int Y=0;Y<Original.height();++Y)for(int X=0;X<Original.width();++X){Seed=Seed*1664525U+1013904223U;Original.setPixelColor(X,Y,QColor(Seed&255,(Seed>>8)&255,(Seed>>16)&255));}
        QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);QVERIFY(Original.save(&Buffer,Format.constData(),95));Buffer.close();
        const auto Prefix=Bytes.left(Bytes.size()/2);auto Preview=ImagePartialDecoder::Decode(Prefix);
        QVERIFY2(!Preview.isNull(),Format.constData());const int Rows=Preview.text("PreviewRows").toInt();QVERIFY(Rows>0&&Rows<Original.height());
        QVERIFY(Preview.width()<=1024&&Preview.height()<=1024);QVERIFY(Preview.pixelColor(0,0).alpha()>0);QCOMPARE(Preview.pixelColor(0,Preview.height()-1).alpha(),0);
        QTemporaryDir Root;const auto Path=Root.filePath("partial."+QString::fromLatin1(Format).toLower());QFile File(Path);QVERIFY(File.open(QIODevice::WriteOnly));File.write(Prefix);File.close();
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());auto Page=ReadImagePage(Book.Value(),0);QVERIFY(Page.HasValue());QCOMPARE(Page.Value().warning_,QString("image-page-partial-preview"));
        QImage Standalone;auto Single=ReadDocumentFile(Path,{},false,[&](QImage Image){Standalone=std::move(Image);});QVERIFY(!Single.HasValue());QVERIFY(!Standalone.isNull());
        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));Workspace.resize(600,500);Workspace.show();
        QVERIFY(!Workspace.Handle({{"action","open"},{"path",Path}}).contains("error"));QTRY_VERIFY(Workspace.IsIdle());
        const auto State=Workspace.Snapshot()["documents"].toArray().first().toObject();QVERIFY(!State["error"].toString().isEmpty());QVERIFY(!State["canSave"].toBool());QVERIFY(!State["canSaveAs"].toBool());
        auto* Overlay=Workspace.findChild<QWidget*>("documentLoadingPreview");QVERIFY(Overlay);QVERIFY(Overlay->property("partialImage").toBool());QVERIFY(!Overlay->isHidden());
        Workspace.RequestClose(); QTRY_VERIFY(Workspace.IsIdle()); QVERIFY(Workspace.RequestClose());
        QVERIFY(ImagePartialDecoder::Decode(Prefix.left(25)).isNull());
    }
    void archiveDamageRetainsPixelsButAuthorityFailureDoesNot()
    {
        QTemporaryDir Root;Fixture(Root.path(),1);auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());
        auto Engine=std::make_shared<InterruptedArchive>();Engine->bytes_=Png(Qt::red);Engine->bytes_.chop(12);
        Book.Value()->archive_=Engine;Book.Value()->pages_[0].entry_.encrypted_=true;
        auto Partial=ReadImagePage(Book.Value(),0);QVERIFY(Partial.HasValue());QVERIFY(!Partial.Value().warning_.isEmpty());QVERIFY(!Partial.Value().image_.isNull());
        Engine->failure_=st::ErrorCategory::AccessDenied;auto Denied=ReadImagePage(Book.Value(),0);QVERIFY(!Denied.HasValue());QCOMPARE(Denied.Failure().category_,st::ErrorCategory::AccessDenied);
        Engine->failure_=st::ErrorCategory::Cancelled;auto Cancelled=ReadImagePage(Book.Value(),0);QVERIFY(!Cancelled.HasValue());QCOMPARE(Cancelled.Failure().category_,st::ErrorCategory::Cancelled);
    }
    void gridAvifPreviewUsesDecodedRows()
    {
        // libavif 1.4.2 BSD test corpus; copyright retained beside the fixture.
        QFile File(QFINDTESTDATA("fixtures/libavif/sofa_grid1x5_420.avif"));QVERIFY(File.open(QIODevice::ReadOnly));const auto Bytes=File.readAll();
        auto Complete=ImagePartialDecoder::Decode(Bytes);QVERIFY(!Complete.isNull());bool Found=false;
        for(int Part=2;Part<10;++Part){auto Preview=ImagePartialDecoder::Decode(Bytes.left(Bytes.size()*Part/10));
            if(!Preview.isNull()&&Preview.pixelColor(0,Preview.height()-1).alpha()==0){QVERIFY(Preview.text("PreviewRows").toInt()>0);Found=true;break;}}
        QVERIFY2(Found,"grid AVIF must expose completed rows before the remaining tiles arrive");
        ImagePartialDecoder Stream({320,240});int LastRows=0;bool Partial=false;
        const auto Publish=[&](QImage Frame){const int Rows=Frame.text("PreviewRows").toInt();
            QVERIFY(Rows>LastRows);LastRows=Rows;Partial|=Frame.pixelColor(0,Frame.height()-1).alpha()==0;};
        Stream.Update(Bytes.left(64),Publish);
        for(int I=2;I<=10;++I){QTest::qSleep(105);Stream.Update(Bytes.left(Bytes.size()*I/10),Publish);}
        QVERIFY(Partial);QCOMPARE(LastRows,Complete.text("PreviewRows").toInt());
    }
    void jpegTrailingPayloadRemainsComplete_data()
    {
        QTest::addColumn<int>("TrailingBytes");
        QTest::newRow("plain") << 0;
        QTest::newRow("camera-footer") << 256;
        QTest::newRow("motion-payload") << 1024 * 1024;
    }
    void jpegTrailingPayloadRemainsComplete()
    {
        QFETCH(int, TrailingBytes);
        QTemporaryDir Root; QImage Image(120, 160, QImage::Format_RGB32); Image.fill(Qt::red);
        QByteArray Bytes; QBuffer Buffer(&Bytes); Buffer.open(QIODevice::WriteOnly); QVERIFY(Image.save(&Buffer, "JPEG")); Buffer.close();
        Bytes.insert(2, QByteArray::fromHex("ffe1000641ffd942"));
        Bytes.append(QByteArray(TrailingBytes, 'p'));
        QFile File(Root.filePath("page.jpg")); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(Bytes), Bytes.size()); File.close();
        auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue()); auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().image_.size(), Image.size()); QVERIFY(Page.Value().warning_.isEmpty());
        auto Single = ReadDocumentFile(File.fileName()); QVERIFY(Single.HasValue());
        QCOMPARE(Single.Value().image_.size(), Image.size()); QCOMPARE(Single.Value().bytes_, Bytes);
    }
    void damagedJpegScanRemainsViewable()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("damaged.jpg");
        QImage Image(640, 480, QImage::Format_RGB32);
        Image.fill(Qt::red);
        QVERIFY(Image.save(Path, "JPEG"));
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadWrite));
        auto Bytes = File.readAll();
        Bytes.insert(Bytes.size() / 2, QByteArray::fromHex("ff5bff21ffd8"));
        QVERIFY(File.seek(0));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        auto Display = ReadDocumentFile(Path, {}, true, {}, {128, 128}, {}, {}, true);
        QVERIFY(Display.HasValue());
        QVERIFY(Display.Value().partialImage_);
        QCOMPARE(Display.Value().bytes_, Bytes);
        QCOMPARE(Display.Value().image_.size(), Image.size());
        QVERIFY(Display.Value().image_.pixelColor(10, 10).red() > 240);
        QVERIFY(!ReadDocumentFile(Path).HasValue());
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        auto Page = ReadImagePage(Book.Value(), 0);
        QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().warning_, QString("image-jpeg-incomplete"));
    }
    void reportedDamagedJpeg()
    {
        const auto Path = qEnvironmentVariable("HC_DAMAGED_JPEG");
        if (Path.isEmpty()) QSKIP("Optional read-only damaged JPEG");
        auto Display = ReadDocumentFile(Path, {}, true, {}, {512, 512}, {}, {}, true);
        QVERIFY(Display.HasValue());
        QVERIFY(Display.Value().partialImage_);
        QCOMPARE(Display.Value().image_.size(), QSize(1600, 1107));
        const auto& Image = Display.Value().image_;
        for (int Y : {20, 1050}) {
            QSet<QRgb> Colors;
            for (int X = 0; X < Image.width(); ++X) Colors.insert(Image.pixel(X, Y));
            qInfo() << Y << Colors.size();
            QVERIFY(Colors.size() > 1);
        }
    }
    void truncatedJpegRemainsViewableWithWarning()
    {
        QTemporaryDir Root;QImage Image(120,160,QImage::Format_RGB32);Image.fill(Qt::red);
        QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);QVERIFY(Image.save(&Buffer,"JPEG"));
        QVERIFY(Bytes.endsWith(QByteArray("\xff\xd9",2)));Bytes.chop(2);
        Bytes.insert(2, QByteArray::fromHex("ffe1000641ffd942"));
        QFile File(Root.filePath("page.jpg"));QVERIFY(File.open(QIODevice::WriteOnly));File.write(Bytes);File.close();
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());auto Page=ReadImagePage(Book.Value(),0);
        QVERIFY(Page.HasValue());QVERIFY(!Page.Value().image_.isNull());QCOMPARE(Page.Value().warning_,QString("image-jpeg-incomplete"));
        QCOMPARE(QFileInfo(File).size(),qint64(Bytes.size()));
        auto Display = ReadDocumentFile(File.fileName(), {}, true, {}, {32, 32}, {}, {}, true);
        QVERIFY(Display.HasValue());
        QVERIFY(Display.Value().partialImage_);
        QCOMPARE(Display.Value().image_.size(), Image.size());
        auto Single=ReadDocumentFile(File.fileName());QVERIFY(!Single.HasValue());
        QCOMPARE(Single.Failure().code_,std::string("document-image-incomplete"));
    }
    void zip64AndDescriptorRecovery_data()
    {
        QTest::addColumn<bool>("Deflate");QTest::addColumn<bool>("Wide");QTest::addColumn<bool>("Signature");QTest::addColumn<bool>("Descriptor");
        for(bool D:{false,true})for(bool W:{false,true})for(bool S:{false,true})
            QTest::newRow(qPrintable(QString("descriptor-%1-%2-%3").arg(D).arg(W).arg(S)))<<D<<W<<S<<true;
        QTest::newRow("zip64-local-size")<<true<<true<<false<<false;
    }
    void zip64AndDescriptorRecovery()
    {
        QFETCH(bool,Deflate);QFETCH(bool,Wide);QFETCH(bool,Signature);QFETCH(bool,Descriptor);
        const auto Image=Png(Qt::red);auto Packed=Image;
        if(Deflate){const auto Z=qCompress(Image,6);Packed=Z.mid(6,Z.size()-10);}
        const auto Crc=quint32(crc32(0,reinterpret_cast<const Bytef*>(Image.constData()),uInt(Image.size())));
        const auto Number=[](quint64 V,int N){QByteArray Out;for(int I=0;I<N;++I)Out+=char(V>>(8*I));return Out;};
        QByteArray Extra;if(Wide)Extra=Number(1,2)+Number(16,2)+Number(Descriptor?0:Image.size(),8)+Number(Descriptor?0:Packed.size(),8);
        QByteArray Bytes("PK\x03\x04",4);Bytes+=Number(Wide?45:20,2)+Number(Descriptor?8:0,2)+Number(Deflate?8:0,2)+Number(0,4);
        Bytes+=Number(Descriptor?0:Crc,4)+Number(Wide?UINT32_MAX:Descriptor?0:Packed.size(),4)+Number(Wide?UINT32_MAX:Descriptor?0:Image.size(),4);
        Bytes+=Number(5,2)+Number(Extra.size(),2)+"1.png"+Extra+Packed;
        if(Descriptor){if(Signature)Bytes+=QByteArray("PK\x07\x08",4);Bytes+=Number(Crc,4)+Number(Packed.size(),Wide?8:4)+Number(Image.size(),Wide?8:4);}
        QTemporaryDir Root;QFile File(Root.filePath("broken.cbz"));QVERIFY(File.open(QIODevice::WriteOnly));File.write(Bytes);File.close();
        auto Entries=zipRecovery::Scan(File.fileName(),{});QVERIFY2(Entries.HasValue(),Entries.HasValue()?"":Entries.Failure().code_.c_str());QCOMPARE(Entries.Value().size(),1);
        auto Recovered=zipRecovery::Read(File.fileName(),Entries.Value().first(),{});QVERIFY(Recovered.HasValue());QCOMPARE(Recovered.Value().bytes_,Image);QVERIFY(Recovered.Value().warning_.isEmpty());
        QVERIFY(File.open(QIODevice::ReadOnly));QCOMPARE(File.readAll(),Bytes);File.close();
        Bytes[6]=char(quint8(Bytes[6])|1);QVERIFY(File.open(QIODevice::WriteOnly|QIODevice::Truncate));File.write(Bytes);File.close();
        QVERIFY(!zipRecovery::Scan(File.fileName(),{}).HasValue());
    }
    void damagedFirstZipHeaderRetainsReadablePages()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("damaged.zip");
        {
            QZipWriter Zip(Path);
            Zip.addFile("001.png", Png(Qt::red));
            Zip.addFile("002.png", Png(Qt::green));
            Zip.addFile("003.png", Png(Qt::blue));
            Zip.close();
        }
        // The signature and central directory survive, but the first local header and data are lost.
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadWrite));
        const auto Second = File.readAll().indexOf(QByteArray("PK\x03\x04", 4), 4);
        QVERIFY(Second > 37);
        QVERIFY(File.seek(4));
        QCOMPARE(File.write(QByteArray(Second - 4, '\0')), Second - 4);
        File.close();

        const auto Book = OpenImageBook(Path);
        QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
        QCOMPARE(Book.Value()->pages_.size(), 2);
        QCOMPARE(Book.Value()->pages_.first().name_, QString("002.png"));
        QCOMPARE(Book.Value()->pages_.first().ordinal_, 1u);
        QCOMPARE(Book.Value()->pages_.first().recoveredMethod_, -1);
        QVERIFY(!Book.Value()->listingWarning_.isEmpty());
        const auto First = ReadImagePage(Book.Value(), 0), Last = ReadImagePage(Book.Value(), 1);
        QVERIFY2(First.HasValue(), First.HasValue() ? "" : First.Failure().code_.c_str());
        QVERIFY(Last.HasValue());
        QCOMPARE(First.Value().image_.pixelColor(0, 0), QColor(Qt::green));
        QCOMPARE(Last.Value().image_.pixelColor(0, 0), QColor(Qt::blue));

        const auto Backend = Book.Value()->archive_;
        auto Test = Backend->Enumerate(Path.toStdString(), true, {});
        QVERIFY(!Test.HasValue() || !Test.Value()->Next(10, {}).HasValue());
        auto Bad = Backend->OpenReadSession(Path.toStdString(), {0}, {});
        QVERIFY(!Bad.HasValue() || !Bad.Value()->Read(0, 64, {}).HasValue());
    }
    void reportedDamagedComic()
    {
        const auto Path = qEnvironmentVariable("HC_TEST_DAMAGED_COMIC");
        if (Path.isEmpty()) QSKIP("Optional read-only ZIP with a lost first page");
        const auto Book = OpenImageBook(Path);
        QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
        const auto& Pages = Book.Value()->pages_;
        QCOMPARE(Pages.size(), 562);
        QCOMPARE(Pages.first().name_, QString("002.jpg"));
        QCOMPARE(Pages.first().ordinal_, 1u);
        QCOMPARE(Pages.last().ordinal_, 562u);
        QVERIFY(!Book.Value()->listingWarning_.isEmpty());
        for (const int Index : {0, 280, 561}) {
            const auto Page = ReadImagePage(Book.Value(), Index);
            QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            QVERIFY(!Page.Value().image_.isNull());
            QVERIFY(Page.Value().warning_.isEmpty());
        }
    }
    void missingZipDirectoryRetainsReadablePages()
    {
        QTemporaryDir Root;const auto Path=Root.filePath("damaged.cbz");
        {QZipWriter Zip(Path);Zip.addFile("1.png",Png(Qt::red));Zip.addFile("2.png",Png(Qt::green));Zip.close();}
        QFile File(Path);QVERIFY(File.open(QIODevice::ReadWrite));const auto Bytes=File.readAll();
        const auto Directory=Bytes.indexOf(QByteArray("PK\x01\x02",4));QVERIFY(Directory>0);
        QVERIFY(File.resize(Directory));File.close();
        auto Book=OpenImageBook(Path);QVERIFY2(Book.HasValue(),Book.HasValue()?"":Book.Failure().code_.c_str());
        QCOMPARE(Book.Value()->pages_.size(),2);
        auto First=ReadImagePage(Book.Value(),0),Second=ReadImagePage(Book.Value(),1);
        QVERIFY(First.HasValue());QVERIFY(Second.HasValue());
        QCOMPARE(First.Value().image_.pixelColor(0,0),QColor(Qt::red));
        QCOMPARE(Second.Value().image_.pixelColor(0,0),QColor(Qt::green));
        QCOMPARE(QFileInfo(Path).size(),qint64(Directory));
        QCOMPARE(Book.Value()->listingWarning_,QString("image-recovery-partial-directory"));
        // Said on the page the book opens at, never in a tooltip that follows the pointer.
        ImageReadingView View;View.SetPrivate(true);View.resize(900,700);View.Load(Book.Value());View.SetMode(ImageReadingView::Single);View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy() && !View.CurrentImage().isNull(),20000);
        const auto Notice=[&]{
            const auto Image=View.viewport()->grab(QRect(0,0,900,60)).toImage();int Count=0;
            for(int Y=0;Y<Image.height();++Y)for(int X=0;X<Image.width();++X)Count+=Image.pixelColor(X,Y).lightness()<70;
            return Count>2000;
        };
        if(qEnvironmentVariableIsSet("HC_NOTICE_CAPTURE"))View.grab().save(qEnvironmentVariable("HC_NOTICE_CAPTURE"));
        QVERIFY(Notice());QVERIFY(View.toolTip().isEmpty());
        View.GoTo(1);QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy() && View.State()["presentedPage"].toInt()==1,20000);
        QVERIFY(!Notice());QVERIFY(View.toolTip().isEmpty());
    }
    // A refusal or a lost connection of the archive broker says nothing about the archive.
    void brokerFailureIsNotDamage()
    {
        QTemporaryDir Root;
        QVERIFY(QDir(Root.path()).mkpath("shelf") && QDir(Root.path()).mkpath("other"));
        const auto Shelf = Root.filePath("shelf/1.zip"), Other = Root.filePath("other/2.zip");
        for (const auto& Path : {Shelf, Other}) {
            QZipWriter Zip(Path);
            Zip.addFile("1.png", Png(Qt::red));
            Zip.addFile("2.png", Png(Qt::green));
            Zip.close();
        }
        auto Started = plug::ImageArchiveBroker::Start();
        QVERIFY(Started.HasValue());
        auto Broker = std::move(Started.Value());
        Broker->Allow(Shelf);
        Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        const auto Endpoint = Broker->Endpoint();
        qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Endpoint).toJson(QJsonDocument::Compact).toBase64());
        const auto Restore = qScopeGuard([] { qunsetenv("HC_IMAGE_ARCHIVE_BROKER"); });
        const auto Opens = [](const QString& Path) {
            const auto Book = OpenImageBook(Path);
            QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
            QCOMPARE(Book.Value()->listingWarning_, QString());
            QCOMPARE(Book.Value()->pages_.size(), 2);
            const auto Page = ReadImagePage(Book.Value(), 1);
            QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            QCOMPARE(Page.Value().image_.pixelColor(0, 0), QColor(Qt::green));
        };
        Opens(Shelf);
        // Opened inside the viewer, from its recent documents or its explorer.
        Opens(Other);
        // The broker forgets its files whenever the viewer has no document.
        const auto Kept = OpenImageBook(Shelf);
        QVERIFY(Kept.HasValue());
        Broker->Clear();
        QVERIFY(ReadImagePage(Kept.Value(), 0).HasValue());
        Opens(Shelf);

        // Only a file that this process can read itself is served. A name alone is not enough.
        const auto Ask = [&](const QString& Path, const QString& Shown) {
            const auto Admitted = plug::CallImageArchive(Endpoint, {{"op", "admit"}, {"path", Path}, {"file", Shown}});
            QVERIFY(!Admitted.HasValue());
            const auto Opened = plug::CallImageArchive(Endpoint, {{"op", "open"}, {"path", Path}});
            QVERIFY(!Opened.HasValue());
            QCOMPARE(Opened.Failure().code_, std::string("image-archive-source-denied"));
            QCOMPARE(Opened.Failure().category_, hc::storage::ErrorCategory::AccessDenied);
        };
        Broker->Clear();
        QFile Foreign(Shelf);
        QVERIFY(Foreign.open(QIODevice::ReadOnly));
        const auto Handle = QString::number(quint64(_get_osfhandle(Foreign.handle())));
        Ask(Other, "0");
        Ask(Other, "not-a-handle");
        Ask(Other, Handle);

        Broker.reset();
        const auto Lost = OpenImageBook(Other);
        QVERIFY(!Lost.HasValue());
        QVERIFY(Lost.Failure().retryable_);
    }
    void tiffPagesAndChangedSources()
    {
        QTemporaryDir Root;
        QFile File(Root.filePath("1.tiff"));
        QVERIFY(File.open(QIODevice::WriteOnly));
        File.write(TwoPageTiff());
        File.close();
        auto Deferred=OpenImageBook(Root.path(),{},false);QVERIFY(Deferred.HasValue());
        QCOMPARE(Deferred.Value()->pages_.size(),1);QVERIFY(Deferred.Value()->subpagesPending_);
        ImageReadingView View;View.resize(350,400);View.Load(Deferred.Value());View.show();
        QTRY_VERIFY(!View.State()["discoveringPages"].toBool());
        QCOMPARE(View.State()["pageCount"].toInt(),2);
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        QCOMPARE(Book.Value()->pages_.size(), 2);
        QVERIFY(Book.Value()->pages_[0].id_ != Book.Value()->pages_[1].id_);
        auto First = ReadImagePage(Book.Value(), 0), Second = ReadImagePage(Book.Value(), 1);
        QVERIFY(First.HasValue());
        QVERIFY(Second.HasValue());
        QCOMPARE(First.Value().image_.pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(Second.Value().image_.pixelColor(0, 0), QColor(Qt::green));
        QVERIFY(File.open(QIODevice::Append));
        File.write("changed");
        File.close();
        QVERIFY(!ReadImagePage(Book.Value(), 0).HasValue());
    }
    void corruptPageDoesNotDisableBook()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 2);
        QFile Broken(Root.filePath("1.png"));
        QVERIFY(Broken.open(QIODevice::WriteOnly | QIODevice::Truncate));
        Broken.write("broken");
        Broken.close();
        auto Input = ReadDocumentFile(Root.path());
        QVERIFY(Input.HasValue());
        QVERIFY(Input.Value().book_);
        ImageReadingView View;
        View.resize(350, 400);
        View.Load(Input.Value().book_);
        View.show();
        QTest::qWait(100);
        View.GoTo(1);
        QTRY_VERIFY_WITH_TIMEOUT(!View.CurrentImage().isNull(), 20000);
        QCOMPARE(View.State()["page"].toInt(), 1);
        View.GoTo(0);
        QTRY_VERIFY(!View.State()["pageError"].toString().isEmpty());
        QVERIFY(Picture(Qt::blue).save(Root.filePath("1.png")));
        View.RetryPage();
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy() && !View.CurrentImage().isNull(),20000);
        QCOMPARE(View.CurrentImage().pixelColor(0,0),QColor(Qt::blue));
        QVERIFY(View.State()["pageError"].toString().isEmpty());
        View.OpenVolume(1);
        QTRY_VERIFY(!View.IsBusy());
        View.SetFilter("spline16");
        View.GoTo(1);
        QTRY_VERIFY(!View.CurrentImage().isNull());
    }
    void pageSurvivesTheEndOfAnEarlierSession()
    {
        QTemporaryDir Root;
        auto Archive = std::make_shared<MemoryArchive>();
        Archive->members_ = {{0, Png(Qt::red)}, {1, Png(Qt::green)}, {2, Png(Qt::blue)}};
        const auto Book = MemoryBook(Root.filePath("session.cbz"), Archive, {"1.png", "2.png", "3.png"});
        QVERIFY(ReadImagePage(Book, 0).HasValue());
        QCOMPARE(Archive->sessions_.load(), 1);
        // The session kept for the next page ends before that page is asked for.
        Archive->endedSessions_ = 1;
        const auto Second = ReadImagePage(Book, 1);
        QVERIFY2(Second.HasValue(), Second.HasValue() ? "" : Second.Failure().code_.c_str());
        QCOMPARE(Second.Value().image_.pixelColor(0, 0), QColor(Qt::green));
        QVERIFY(Second.Value().warning_.isEmpty());
        QCOMPARE(Archive->sessions_.load(), 2);
        // A page whose own session fails has failed. It is not asked for again and again.
        Archive->endedSessions_ = INT_MAX;
        const auto Third = ReadImagePage(Book, 2);
        QVERIFY(!Third.HasValue());
        QCOMPARE(Third.Failure().code_, std::string("deadline-exceeded"));
        QCOMPARE(Archive->sessions_.load(), 3);
    }
    void pageThatRanOutOfTimeIsReadOnReturn_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("single") << int(ImageReadingView::Single);
        QTest::newRow("webtoon") << int(ImageReadingView::Webtoon);
    }
    void pageThatRanOutOfTimeIsReadOnReturn()
    {
        QFETCH(int, Mode);
        QTemporaryDir Root;
        const auto Archive = std::make_shared<MemoryArchive>();
        Archive->members_ = {{0, Png(Qt::red)}, {1, Png(Qt::green)}, {2, Png(Qt::blue)}};
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(350, 400);
        View.show();
        const auto Error = [&] { return View.State()["pageError"].toString(); };
        const auto Failed = [&] { return View.State()["failedPages"].toInt(); };
        for (const bool Arrived : {false, true}) {
            Archive->late_ = 1;
            View.Load(MemoryBook(Root.filePath("late.cbz"), Archive, {"1.png", "2.png", "3.png"}));
            View.SetMode(ImageReadingView::Mode(Mode));
            // The page is read in advance while the first one is on screen.
            QTRY_COMPARE_WITH_TIMEOUT(Failed(), 1, 10000);
            QVERIFY(Error().isEmpty());
            if (Arrived) {
                View.GoTo(1);
                QTRY_COMPARE_WITH_TIMEOUT(Error(), QString("deadline-exceeded"), 10000);
                // It stays like that while the reader stays, without an attempt at every paint.
                QTest::qWait(100);
                const int Before = Archive->reads_;
                for (int I = 0; I < 5; ++I) { View.viewport()->update(); QTest::qWait(20); }
                QCOMPARE(Archive->reads_.load(), Before);
                QCOMPARE(Error(), QString("deadline-exceeded"));
                View.GoTo(0);
            }
            Archive->late_ = -1;
            View.GoTo(1);
            QTRY_VERIFY_WITH_TIMEOUT(!View.CurrentImage().isNull(), 10000);
            QCOMPARE(View.State()["page"].toInt(), 1);
            QCOMPARE(View.CurrentImage().pixelColor(0, 0), QColor(Qt::green));
            QCOMPARE(Failed(), 0);
        }
    }
    void nextVolumeSurvivesRenderChanges()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("Series 01권"));
        Fixture(Root.filePath("Series 02권"));
        auto Book = OpenImageBook(Root.filePath("Series 01권"));
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(400, 500);
        View.Load(Book.Value(), Picture());
        View.show();
        View.OpenVolume(1);
        View.resize(450, 550);
        View.SetFilter("spline36");
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["book"].toString(), Root.filePath("Series 02권"), 20000);
        QCOMPARE(View.State()["page"].toInt(), 0);
    }
    void horizontalPanAndPageLayout()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 2);
        QVERIFY(Picture(Qt::green, {400, 1400}).save(Root.filePath("2.png")));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.resize(400, 500);
        View.Load(Book.Value(), Picture());
        View.SetFit(0);
        View.show();
        View.GoTo(1);
        QTRY_COMPARE_WITH_TIMEOUT(View.CurrentImage().height(), 1400, 20000);
        QVERIFY(View.verticalScrollBar()->maximum() > 0);
        View.GoTo(0);
        QTRY_COMPARE(View.CurrentImage().height(), 120);
        QCOMPARE(View.verticalScrollBar()->maximum(), 0);
        View.Zoom(16);
        QVERIFY(View.horizontalScrollBar()->maximum() > 0);
        View.horizontalScrollBar()->setValue(View.horizontalScrollBar()->maximum());
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(), 20000);
        View.Bookmark();
        View.GoTo(1);
        View.OpenBookmark();
        QCOMPARE(View.State()["page"].toInt(), 0);
        View.SavePosition();
    }
    void tileHaloMatchesWholeRender()
    {
        auto Source = Picture(Qt::red, {57, 83});
        for (int Y = 0; Y < 83; ++Y)
            for (int X = 0; X < 57; ++X)
                Source.setPixelColor(X, Y, QColor(X * 4, Y * 3, (X + Y) % 256, (X * Y) % 256));
        for (const auto &Filter : ImageFilterRegistry::Filters())
        {
            ImageRenderRequest R;
            R.source_ = Source;
            R.outputSize_ = {91, 117};
            R.sourceToOutput_.translate(3, 7);
            R.sourceToOutput_.rotate(8);
            R.sourceToOutput_.scale(1.2, 1.1);
            R.filter_ = Filter.id_;
            const auto Whole = ResampleImage(R);
            QVERIFY(Whole.error_.isEmpty());
            R.tile_ = {13, 17, 43, 61};
            const auto Tile = ResampleImage(R);
            QVERIFY(Tile.error_.isEmpty());
            QCOMPARE(Tile.image_, Whole.image_.copy(R.tile_));
        }
    }
    void ordinaryImageViewportRendering()
    {
        QImageView View;View.resize(640,480);View.show();
        auto Source=Picture(Qt::red,{800,600});
        {QPainter Painter(&Source);Painter.fillRect(400,300,400,300,Qt::blue);}
        View.LoadContent(Source,QString(),false);
        View.setZoomLevel(400);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering()&&View.HasDisplayImage(),20000);
        auto* Scroll=View.findChild<QScrollArea*>("canvasScrollArea");QVERIFY(Scroll);
        auto* Canvas=qobject_cast<QLabel*>(Scroll->widget());QVERIFY(Canvas);
        const auto CheckBound=[&]{const auto Limit=Scroll->viewport()->size()*View.devicePixelRatioF()+QSize(128,128);
            return Canvas->pixmap().width()<=Limit.width()&&Canvas->pixmap().height()<=Limit.height();};
        QVERIFY(CheckBound());QCOMPARE(View.Content(),Source);
        Scroll->horizontalScrollBar()->setValue(Scroll->horizontalScrollBar()->maximum());
        Scroll->verticalScrollBar()->setValue(Scroll->verticalScrollBar()->maximum());
        QTRY_VERIFY_WITH_TIMEOUT(Canvas->pixmap().toImage().pixelColor(Canvas->pixmap().width()/2,Canvas->pixmap().height()/2).blue()>240,20000);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),20000);QVERIFY(CheckBound());
        const auto Capture=Scroll->viewport()->grab().toImage();
        QVERIFY(Capture.pixelColor(Capture.width()/2,Capture.height()/2).blue()>240);
        for(int Zoom=100;Zoom<=800;Zoom+=100)View.setZoomLevel(Zoom);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),20000);QVERIFY(CheckBound());
        QCOMPARE(View.Content(),Source);
        View.setFitMode(QImageView::FitToWindow);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),20000);
        QCOMPARE(View.Content(),Source);QVERIFY(View.RenderError().isEmpty());
        View.setZoomLevel(100);QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),20000);
        View.setEditTool(QImageView::Crop);QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),20000);
        QCOMPARE(Canvas->pixmap().size(),Source.size());QCOMPARE(View.Content(),Source);
    }
    void viewportDecodeKeepsOriginal()
    {
        QTemporaryDir Directory;QVERIFY(Directory.isValid());
        const auto Path=Directory.filePath("large.jpg");
        QVERIFY(Picture(Qt::green,{2400,1600}).save(Path,"JPEG"));
        QList<QImage> Previews;
        const auto Result=ReadDocumentFile(Path,{},false,[&](QImage Image){Previews.append(Image);},{600,400});
        QVERIFY(Result.HasValue());QCOMPARE(Result.Value().image_.size(),QSize(2400,1600));
        // Twice the display, so that the chosen filter does the last reduction.
        QCOMPARE(Previews.size(),1);QCOMPARE(Previews.front().size(),QSize(1200,800));
        QCOMPARE(Result.Value().image_,QImage(Path));
    }
    void inFlightPrefetchCanBeClaimed()
    {
        QTemporaryDir Root;const auto Path=Root.filePath("next.png");
        QVERIFY(Picture(Qt::green,{101,83}).save(Path));
        ImageDecodeCache::Clear();
        QThreadPool Pool;Pool.setMaxThreadCount(1);
        QSemaphore Entered,Release;
        Pool.start([&]{Entered.release();Release.acquire();});Entered.acquire();
        ImageDecodeCache::Prefetch({Path},{},&Pool);
        const auto Joined=ImageDecodeCache::JoinPrefetch(Path,{},std::chrono::steady_clock::now()+std::chrono::seconds(2));
        Release.release();Pool.waitForDone();
        QVERIFY(Joined.has_value());
        QCOMPARE(Joined->image_,QImage(Path));
        QVERIFY(Picture(Qt::red,{102,84}).save(Path));QVERIFY(!ImageDecodeCache::Find(Path));
    }
    void slowImageOpenAndCachedReopen()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        auto Path = Root.filePath("slow.jpg");
        QImage Source(2400, 1600, QImage::Format_RGB32);
        quint32 Seed = 42;
        for (int Y = 0; Y < Source.height(); ++Y) {
            auto* Line = reinterpret_cast<QRgb*>(Source.scanLine(Y));
            for (int X = 0; X < Source.width(); ++X) {
                Seed = 1664525 * Seed + 1013904223;
                Line[X] = 0xff000000u | (Seed >> 8);
            }
        }
        QVERIFY(Source.save(Path, "JPEG", 95));
        if (qEnvironmentVariableIsSet("HC_READER_LOOPBACK_UNC")) {
            QVERIFY(Path.size() > 3 && Path.at(1) == ':');
            Path = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
        }
        const auto Size = QFileInfo(Path).size();
        QVERIFY(Size > 1024 * 1024);
        ImageDecodeCache::Clear();
        hc::storage::OperationContext Context;
        qint64 Read = 0, First = 0, FirstMs = 0;
        QElapsedTimer Timer;
        Timer.start();
        Context.reportProgress_ = [&](const auto& Progress) {
            Read = qint64(Progress.bytesDone_);
            if (!First) QThread::msleep(20);
        };
        const auto Open = ReadDocumentFile(Path, Context, true, [&](QImage Image) {
            if (!First && !Image.isNull()) {
                First = Read;
                FirstMs = Timer.elapsed();
            }
        }, QSize(600, 400), {}, {}, true);
        QVERIFY(Open.HasValue());
        QVERIFY(First > 0 && First < Size);
        QCOMPARE(Read, Size);
        const auto TotalMs = Timer.restart();
        Read = 0;
        const auto Again = ReadDocumentFile(Path, Context, true, {}, QSize(600, 400), {}, {}, true);
        QVERIFY(Again.HasValue());
        QCOMPARE(Again.Value().hash_, Open.Value().hash_);
        QCOMPARE(Again.Value().image_, Open.Value().image_);
        QCOMPARE(Read, 0);
        qInfo() << "stream-ms first" << FirstMs << "bytes" << First << "complete" << TotalMs
                << "reopen" << Timer.elapsed();
    }
    void incrementalImageChunks_data()
    {
        QTest::addColumn<QByteArray>("Format");
        for(auto F:{"png","webp","jpeg"})QTest::newRow(F)<<QByteArray(F);
    }
    void incrementalImageChunks()
    {
        QFETCH(QByteArray,Format);
        QImage Source(1800,1100,QImage::Format_RGB32);
        quint32 Seed=42;
        for(int Y=0;Y<Source.height();++Y){
            auto* Row=reinterpret_cast<QRgb*>(Source.scanLine(Y));
            for(int X=0;X<Source.width();++X){Seed=1664525*Seed+1013904223;Row[X]=0xff000000u|(Seed>>8);}
        }
        QByteArray Bytes;QBuffer File(&Bytes);QVERIFY(File.open(QIODevice::WriteOnly));
        QVERIFY(Source.save(&File,Format.constData(),95));File.close();
        QVERIFY(Bytes.size()>768*1024);
        ImagePartialDecoder Decoder(QSize(450,275));QImage First,Last;
        const auto Publish=[&](QImage Frame){if(First.isNull())First=Frame;Last=std::move(Frame);};
        Decoder.Update(Bytes.left(100),Publish);
        for(int End=512*1024;End<Bytes.size() && End<4*1024*1024;End+=256*1024){
            QTest::qSleep(105);Decoder.Update(Bytes.left(End),Publish);
        }
        QVERIFY(!First.isNull());QVERIFY(!Last.isNull());QVERIFY(Last.width()<=450);QVERIFY(Last.height()<=275);
        QVERIFY(First.pixelColor(0,0).alpha()>0);
        QVERIFY(First.pixelColor(0,First.height()-1).alpha()==0);
    }
    void optionalScalarSimdTiming()
    {
        if(qEnvironmentVariableIsEmpty("HC_RESAMPLE_TIMING"))QSKIP("Set HC_RESAMPLE_TIMING");
        QImage Source(3072,2048,QImage::Format_RGB32);
        for(int Y=0;Y<Source.height();++Y){auto* Row=reinterpret_cast<QRgb*>(Source.scanLine(Y));
            for(int X=0;X<Source.width();++X)Row[X]=qRgb(X&255,Y&255,(X^Y)&255);}
        ImageRenderRequest R;R.source_=Source;R.filter_="lanczos3";R.outputSize_={1024,768};
        R.sourceToOutput_.scale(1024./3072,768./2048);
        QList<double> Scalar,Dispatched;
        for(int I=0;I<6;++I){
            QImage Reference;
            for(int J=0;J<2;++J){
                R.forceScalar_=bool((I+J)%2);QElapsedTimer Clock;Clock.start();
                const auto Result=ResampleImage(R);
                const auto Ms=Clock.nsecsElapsed()/1e6;QVERIFY(Result.error_.isEmpty());
                if(I)(R.forceScalar_?Scalar:Dispatched).append(Ms);
                if(J)QCOMPARE(Result.image_,Reference);else Reference=Result.image_;
            }
        }
        std::sort(Scalar.begin(),Scalar.end());std::sort(Dispatched.begin(),Dispatched.end());
        qInfo()<<"Lanczos3 3072x2048 -> 1024x768 scalar / dispatched p50 (ms)"<<Scalar[2]<<Dispatched[2]
               <<"AVX available"<<bool(IsProcessorFeaturePresent(PF_AVX_INSTRUCTIONS_AVAILABLE));
    }
    void optionalViewerDecodeTiming()
    {
        if(qEnvironmentVariableIsEmpty("HC_RESAMPLE_TIMING"))QSKIP("Set HC_RESAMPLE_TIMING");
        QTemporaryDir Root;const auto Path=Root.filePath("24mp.jpg");
        QImage Source(6000,4000,QImage::Format_RGB32);
        for(int Y=0;Y<Source.height();++Y){auto* Row=reinterpret_cast<QRgb*>(Source.scanLine(Y));
            for(int X=0;X<Source.width();++X)Row[X]=qRgb(X/8%256,Y/12%256,(X^Y)%256);}
        QVERIFY(Source.save(Path,"JPEG",90));Source={};
        QList<double> Viewer,Editor;
        for(int I=0;I<6;++I)for(int J=0;J<2;++J){
            const bool Deferred=(I+J)%2;ImageDecodeCache::Clear();QElapsedTimer Timer;Timer.start();
            const auto Result=ReadDocumentFile(Path,{},Deferred,[](QImage){},{1500,1000},{},{},Deferred);
            const double Ms=Timer.nsecsElapsed()/1e6;QVERIFY(Result.HasValue());
            QCOMPARE(Result.Value().image_.size(),Deferred?QSize(3000,2000):QSize(6000,4000));
            if(I)(Deferred?Viewer:Editor).append(Ms);
        }
        std::sort(Viewer.begin(),Viewer.end());std::sort(Editor.begin(),Editor.end());
        qInfo()<<"24MP JPEG 1500x1000 viewport, full / deferred open p50 (ms)"<<Editor[2]<<Viewer[2];
    }
    void deferredViewerUsesOriginalOnDemand()
    {
        QTemporaryDir Root;
        const auto Path=Root.filePath("large.jpg");
        QVERIFY(Picture(Qt::green,{2400,1600}).save(Path,"JPEG"));
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());
        const auto Page=ReadImagePage(Book.Value(),0,{},{},{},QSize(600,400));
        QVERIFY(Page.HasValue());QVERIFY(Page.Value().warning_.isEmpty());
        QCOMPARE(Page.Value().image_.size(),QSize(1200,800));QCOMPARE(Page.Value().SourceSize(),QSize(2400,1600));
        ImageDecodeCache::Clear();
        QThreadPool Pool;ImageDecodeCache::Prefetch({Path},{},&Pool,QSize(600,400));Pool.waitForDone();
        auto Result=ReadDocumentFile(Path,{},true,{},QSize(600,400),{},{},true);
        QVERIFY(Result.HasValue());
        const auto& Input=Result.Value();
        QCOMPARE(Input.image_.size(),QSize(1200,800));
        QCOMPARE(Input.deferredOriginalSize_,QSize(2400,1600));
        QImageView View;
        View.LoadContent(Input.image_,Path,false);
        View.SetDeferredOriginal(Input.bytes_,Input.deferredOriginalSize_);
        QCOMPARE(View.ContentSize(),QSize(2400,1600));
        const auto Original=QImage(Path);
        QImage EditorPreview;
        auto Editor=ReadDocumentFile(Path,{},false,[&](QImage Image){EditorPreview=std::move(Image);});
        QVERIFY(Editor.HasValue());QCOMPARE(Editor.Value().image_,Original);QCOMPARE(EditorPreview,Input.image_);
        QCOMPARE(DecodeCapturedOriginal(Page.Value().bytes_,Page.Value().originalSize_),Original);
        QVERIFY(QFile::remove(Path)); // promotion uses the captured revision.
        QCOMPARE(View.Content(),Original);
        QVERIFY(View.ApplyCrop(QRect(1200,800,17,13)));
        QCOMPARE(View.Content(),Original.copy(1200,800,17,13));
    }
    void sourceRectMatchesCopiedCrop()
    {
        auto Source=Picture(Qt::transparent,{167,113});
        for(int Y=0;Y<Source.height();++Y)
            for(int X=0;X<Source.width();++X)Source.setPixelColor(X,Y,QColor(X,Y,X^Y,(X+Y)%256));
        for(const auto& Filter:ImageFilterRegistry::Filters()){
            ImageRenderRequest R;R.source_=Source;R.sourceRect_=QRect(83,5,84,108);
            R.outputSize_=QSize(37,51);R.filter_=Filter.id_;R.tile_=QRect(2,1,35,50);
            R.sourceToOutput_.scale(37./84,51./108);
            const auto Actual=ResampleImage(R);QVERIFY(Actual.error_.isEmpty());
            R.source_=Source.copy(R.sourceRect_);R.sourceRect_={};
            const auto Expected=ResampleImage(R);QVERIFY(Expected.error_.isEmpty());
            QCOMPARE(Actual.image_,Expected.image_);
        }
    }
    void separableBandsMatchTiles()
    {
        auto Source=Picture(Qt::red,{193,277});
        for(int Y=0;Y<Source.height();++Y)for(int X=0;X<Source.width();++X)
            Source.setPixelColor(X,Y,QColor(X%256,Y%256,(X+Y)%256,(X*Y)%256));
        for(const auto& Filter:ImageFilterRegistry::Filters()) {
            if(Filter.elliptical_)continue;
            ImageRenderRequest Request;Request.source_=Source;Request.outputSize_={113,149};
            Request.sourceToOutput_.scale(113./193,149./277);Request.filter_=Filter.id_;
            const auto Whole=ResampleImage(Request);QVERIFY(Whole.error_.isEmpty());
            Request.forceScalar_=true;
            const auto Reference=ResampleImage(Request);
            QVERIFY(Reference.error_.isEmpty());QCOMPARE(Whole.image_,Reference.image_);
            Request.forceScalar_=false;
            Request.tile_={13,17,71,119};const auto Tile=ResampleImage(Request);
            QVERIFY(Tile.error_.isEmpty());QCOMPARE(Tile.image_,Whole.image_.copy(Request.tile_));
        }
    }
    void animationClearRejectsPendingFrames()
    {
        const auto Bytes =
            QByteArray::fromHex("47494638396101000100800000ff000000ff0021ff0b4e45545343415045322e30030100000021f904000a"
                                "0000002c000000000100010000020244010021f904000a0000002c00000000010001000002024c01003b");
        ImageFramePlayer P;
        QSignalSpy Frames(&P, &ImageFramePlayer::Frame);
        P.Load(Bytes);
        P.Clear();
        QTRY_VERIFY(!P.IsBusy());
        QCOMPARE(Frames.size(), 0);
        P.Load(Bytes);
        QTRY_COMPARE(Frames.size(), 1);
        QTemporaryDir Root;
        Fixture(Root.path(), 1);
        auto Book = OpenImageBook(Root.path());
        ImageReadingView V;
        V.Load(Book.Value(), Picture(Qt::blue));
        V.ToggleAnimation();
        V.Load(Book.Value(), Picture(Qt::green));
        QTest::qWait(100);
        QCOMPARE(V.CurrentImage().pixelColor(0, 0), QColor(Qt::green));
    }
    void fullscreenUsesSelectedReader()
    {
        const auto Private = qApp->property("privateReading");
        qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); });
        QTemporaryDir Root;
        Fixture(Root.filePath("first"), 2);
        Fixture(Root.filePath("second"), 3);
        auto First = OpenImageBook(Root.filePath("first"));
        auto Second = OpenImageBook(Root.filePath("second"));
        QVERIFY(First.HasValue() && Second.HasValue());
        QWidget W;
        W.resize(600, 400);
        auto *A = new ImageReadingView(&W);
        auto *B = new ImageReadingView(&W);
        A->SetPrivate(true);
        B->SetPrivate(true);
        A->Load(First.Value(), Picture());
        B->Load(Second.Value(), Picture());
        B->SetMode(ImageReadingView::Comic);
        A->hide();
        B->setGeometry(W.rect());
        B->show();
        W.show();
        ImageFullscreen F(&W, [B] { return B; });
        F.Enter();
        auto *Controls = W.findChild<QWidget *>("imageFullscreenControls");
        QVERIFY(Controls);
        // The capsule names the selected reader's book and image; the full path is the tooltip.
        const auto Book = B->State()["book"].toString();
        auto *Name = Controls->findChild<QLabel *>("imageFullscreenBook");
        QVERIFY(Name);
        QCOMPARE(Name->text(), QFileInfo(Book).fileName());
        QVERIFY(Name->toolTip().startsWith(QDir::toNativeSeparators(Book)));
        QVERIFY(!Name->toolTip().startsWith(QDir::toNativeSeparators(A->State()["book"].toString())));
        // Paging is the selected reader's navigator; the capsule has no previous/next of its own.
        QVERIFY(Controls->findChild<QToolButton *>("fullscreenNext")->isHidden());
        auto *Next = B->findChild<QToolButton *>("imageNavigatorNext");
        QVERIFY(Next);
        Next->click();
        QTRY_VERIFY(B->State()["page"].toInt() > 0);
        QCOMPARE(A->State()["page"].toInt(), 0);
        QTest::keyClick(B, Qt::Key_Escape);
        QVERIFY(!F.Active());
        QVERIFY(W.isVisible());
    }
    void imageEditingToolbarDefaults_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::newRow("HyperEditor") << false;
        QTest::newRow("HyperViewer") << true;
    }
    void imageEditingToolbarDefaults()
    {
        QFETCH(bool, Hosted);
        QTemporaryDir Root; Fixture(Root.path(), 2);
        DocumentWorkspaceWidget W(Root.filePath("recovery"), Hosted);
        W.resize(1200, 700); W.show();
        W.Handle({{"action", "open"}, {"path", Root.filePath("1.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        const auto Id = Document(W)["documentId"].toString();
        auto* Pane = W.findChild<DocumentViewPane*>(); QVERIFY(Pane);
        auto* Toolbar = Pane->findChild<QToolBar*>("viewToolbar"); QVERIFY(Toolbar);
        auto* EditBar = Pane->findChild<QToolBar*>("imageEditToolbar"); QVERIFY(EditBar);
        auto* Edit = Pane->findChild<QAction*>("imageEditMode"); QVERIFY(Edit);
        auto* Image = Pane->findChild<QImageView*>(); QVERIFY(Image);
        QCOMPARE(EditBar->isHidden(), Hosted);
        QCOMPARE(Edit->isChecked(), !Hosted);
        QVERIFY(Toolbar->actions().contains(Edit));
        QVERIFY(!Edit->icon().isNull());
        QVERIFY(Image->isEnabled());
        auto* Fit = Pane->findChild<QComboBox*>("imageReadingFit"); QVERIFY(Fit);
        QCOMPARE(Fit->count(), 5);
        Fit->setCurrentIndex(4); emit Fit->activated(4);
        QCOMPARE(Image->fitMode(), QImageView::StretchToWindow);
        auto* Button = qobject_cast<QToolButton*>(Toolbar->widgetForAction(Edit)); QVERIFY(Button);
        QCOMPARE(Button->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
        if (Hosted) QTest::mouseClick(Button, Qt::LeftButton);
        QVERIFY(Edit->isChecked()); QVERIFY(EditBar->isVisible());
        QVERIFY(!Document(W)["dirty"].toBool());
        // Edit row (prototype): flip | drawing tools | crop | width, line, text size, colour. The pane may append its own items.
        QStringList Row;
        for (auto* Action : EditBar->actions()) {
            auto* Widget = EditBar->widgetForAction(Action);
            if (Action->isSeparator()) Row << "|";
            else Row << (Action->objectName().isEmpty() && Widget ? Widget->objectName() : Action->objectName());
        }
        const QStringList Expected{"image.flipHorizontal", "image.flipVertical", "|", "image.tool.freeDraw", "image.tool.rectangle",
            "image.tool.ellipse", "image.tool.arrow", "image.tool.text", "|", "image.tool.crop", "image.cropApply", "|",
            "imagePenWidthButton", "imagePenStyleButton", "imageTextSizeButton", "widget.colorButton"};
        QCOMPARE(Row.mid(0, Expected.size()), Expected);
        // Rotate, undo, slideshow, save as and quality live in the window chrome now.
        for (const char* Removed : {"image.rotateCw", "image.rotateCcw", "image.undo", "image.redo", "image.slideshowStart", "image.slideshowStop", "image.saveAs"})
            QVERIFY2(!Pane->findChild<QAction*>(Removed), Removed);
        for (auto* Child : EditBar->findChildren<QWidget*>())
            QVERIFY2(!Child->inherits("QAbstractSpinBox") && !Child->inherits("QComboBox"), qPrintable(Child->objectName()));
        auto* Width = EditBar->findChild<QToolButton*>("imagePenWidthButton"); QVERIFY(Width);
        auto* Style = EditBar->findChild<QToolButton*>("imagePenStyleButton"); QVERIFY(Style);
        auto* Size = EditBar->findChild<QToolButton*>("imageTextSizeButton"); QVERIFY(Size);
        QCOMPARE(Width->text(), QString::fromUtf8("굵기 2 px"));
        QCOMPARE(Style->text(), QString::fromUtf8("실선"));
        QCOMPARE(Size->text(), QString::fromUtf8("글자 24 px"));
        for (auto* Drop : {Width, Style, Size}) {
            QCOMPARE(Drop->popupMode(), QToolButton::InstantPopup);
            QVERIFY(Drop->menu()); QCOMPARE(Drop->menu()->actions().last()->text(), QString::fromUtf8("사용자 지정…"));
        }
        const auto Choose = [](QToolButton* Drop, const char* Text) {
            for (auto* Item : Drop->menu()->actions())
                if (Item->text() == QString::fromUtf8(Text)) { Item->trigger(); return true; }
            return false;
        };
        QVERIFY(Choose(Width, "5 px")); QCOMPARE(Image->penWidth(), 5); QCOMPARE(Width->text(), QString::fromUtf8("굵기 5 px"));
        QVERIFY(Choose(Style, "점선")); QCOMPARE(Image->penStyle(), Qt::DashLine); QCOMPARE(Style->text(), QString::fromUtf8("점선"));
        QVERIFY(Choose(Size, "48 px")); QCOMPARE(Image->textPixelSize(), 48); QCOMPARE(Size->text(), QString::fromUtf8("글자 48 px"));
        Image->setPenWidth(12); QCOMPARE(Width->text(), QString::fromUtf8("굵기 12 px"));
        auto* Color = Pane->findChild<QAction*>("widget.colorButton"); QVERIFY(Color); QVERIFY(!Color->icon().isNull());
        // An empty edit history must not mark the image as edited; undoing to the save point is clean again.
        QVERIFY(!Image->CanUndo());
        Image->undoEdit(); Image->redoEdit();
        QVERIFY(!Image->isModified()); QVERIFY(!Document(W)["dirty"].toBool());
        Pane->findChild<QAction*>("image.flipHorizontal")->trigger();
        QVERIFY(Image->isModified()); QVERIFY(Image->CanUndo());
        Image->undoEdit(); QVERIFY(!Image->isModified());
        Image->redoEdit(); QVERIFY(Image->isModified());
        Image->undoEdit(); QVERIFY(!Image->isModified());
        QTRY_VERIFY(!Document(W)["dirty"].toBool());
        // Zooming out of a fit mode continues from the scale on screen.
        Image->setFitMode(QImageView::FitToWindow);
        const double Shown = Image->displayScalePercent();
        Image->ZoomBy(0.8);
        QCOMPARE(Image->fitMode(), QImageView::OriginalSize);
        QVERIFY2(qAbs(Image->zoomLevel() - Shown * 0.8) < 0.01, qPrintable(QString("%1 / %2").arg(Image->zoomLevel()).arg(Shown)));
        Image->setFitMode(QImageView::FitToWindow);
        {
            // Canvas menu; items the host owns come back through ContextCommand.
            QImageView Lone;
            QVERIFY(Lone.openImage(Picture(), QStringLiteral("lone")));
            QScopedPointer<QMenu> Menu(Lone.CreateContextMenu());
            QStringList Items;
            for (auto* Action : Menu->actions()) Items << (Action->isSeparator() ? QString("|") : Action->text());
            QCOMPARE(Items, (QStringList{"확대", "축소", "맞춤", "보기 품질", "AI 업스케일", "화질 보정", "변환해서 저장…", "|", "시계 방향 90°", "반시계 방향 90°", "뒤집기", "|",
                                         "이전 이미지", "다음 이미지", "|", "이미지 복사", "편집 모드", "전체 화면"}));
            QCOMPARE(Menu->findChild<QAction*>("imageContext.fit")->menu()->actions().size(), 5);
            QVERIFY(Menu->findChild<QAction*>("imageContext.fitWindow")->isChecked());
            QVERIFY(!Menu->findChild<QAction*>("imageContext.next")->isEnabled());
            QVERIFY(!Menu->findChild<QAction*>("imageContext.editMode")->isCheckable());
            Lone.SetEditModeChecked(true);
            QScopedPointer<QMenu> Checked(Lone.CreateContextMenu());
            QVERIFY(Checked->findChild<QAction*>("imageContext.editMode")->isChecked());
            QSignalSpy Commands(&Lone, &QImageView::ContextCommand);
            QSignalSpy Clipboard(&Lone, &QBaseView::ClipboardRequested);
            Lone.RestrictClipboard(true);
            for (const char* Name : {"imageContext.editMode", "imageContext.fullscreen", "imageContext.copy", "imageContext.zoomIn"})
                Menu->findChild<QAction*>(Name)->trigger();
            QTRY_COMPARE(Commands.count(), 2);
            QCOMPARE(Commands.at(0).at(0).toString(), QString("image.editMode"));
            QCOMPARE(Commands.at(1).at(0).toString(), QString("image.fullscreen"));
            QTRY_COMPARE(Clipboard.count(), 1);
            QCOMPARE(Clipboard.at(0).at(0).toString(), QString("copy"));
            QTRY_COMPARE(Lone.fitMode(), QImageView::OriginalSize);
        }
        Image->setEditTool(QImageView::Rectangle);
        QTest::mouseClick(Button, Qt::LeftButton);
        QVERIFY(EditBar->isHidden());
        QCOMPARE(Image->currentEditTool(), QImageView::None);
        QTest::mouseClick(Button, Qt::LeftButton);
        QVERIFY(EditBar->isVisible());
        emit Pane->OpenRequested(Root.filePath("2.png"));
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(), Root.filePath("2.png"), 20000);
        QCOMPARE(Document(W)["documentId"].toString(), Id);
        QCOMPARE(Pane->findChild<QToolBar*>("imageEditToolbar")->isHidden(), Hosted);
        QVERIFY(!Document(W)["dirty"].toBool());
        W.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        W.RequestClose();
    }
    void readingToolbarCopyAndEditGuard()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 2);
        auto Input = ReadDocumentFile(Root.filePath("1.png"));
        QVERIFY(Input.HasValue());
        DocumentViewPane Pane;
        Pane.resize(900, 600);
        QVERIFY(Pane.Load(Input.Value(), false));
        Pane.show();
        QVERIFY(!Pane.Execute({{"action", "reading.mode"}, {"mode", 1}}).contains("error"));
        QVERIFY(Pane.findChild<QToolBar*>("imageEditToolbar")->isHidden());
        QVERIFY(!Pane.findChild<QAction*>("imageEditMode")->isEnabled());
        QCOMPARE(Pane.findChild<QComboBox*>("imageReadingFit")->count(), 4);
        auto *Reader = Pane.findChild<ImageReadingView *>();
        QTRY_COMPARE(Reader->State()["pageCount"].toInt(), 2);
        Reader->GoTo(1);
        QTRY_VERIFY_WITH_TIMEOUT(!Reader->CurrentImage().isNull(), 20000);
        QVERIFY(Pane.findChild<QAction *>("imageRightToLeft")
                    ->associatedObjects()
                    .contains(Pane.findChild<QMenu *>("imageReadingOptions")));
        QImage Copied;
        QVERIFY(Copied.loadFromData(QByteArray::fromBase64(Pane.CaptureSelection()["bytes"].toString().toLatin1())));
        QCOMPARE(Copied, Reader->CurrentImage());
        QVERIFY(Pane.Execute({{"action", "image.rotate"}, {"angle", 90}}).contains("error"));
        DocumentViewPane Edited;
        QVERIFY(Edited.Load(Input.Value(), false));
        QVERIFY(!Edited.Execute({{"action", "image.rotate"}, {"angle", 90}}).contains("error"));
        QVERIFY(Edited.Execute({{"action", "reading.mode"}, {"mode", 2}}).contains("error"));
    }
    void imageSpaceAndBackspaceUseOriginalDirectory()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("original"), 3);
        Fixture(Root.filePath("private"), 2);
        const auto Original = Root.filePath("original/2.png");
        const auto Input = ReadDocumentFile(Root.filePath("private/2.png"));
        QVERIFY(Input.HasValue());
        for (const bool BindBeforeLoad : {true, false}) {
            DocumentViewPane Pane;
            Pane.resize(700, 500);
            if (BindBeforeLoad) Pane.SetReadingSource(Original, {});
            QVERIFY(Pane.Load(Input.Value(), false));
            if (!BindBeforeLoad) Pane.SetReadingSource(Original, {});
            Pane.show(); Pane.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&Pane)); Pane.Focus();
            auto* Image = Pane.findChild<QImageView*>();
            QVERIFY(Image);
            QSignalSpy Open(&Pane, &DocumentViewPane::OpenRequested);
            QTest::keyClick(Image, Qt::Key_Space);
            QCOMPARE(Open.size(), 1);
            QCOMPARE(Open.last().at(0).toString(), Root.filePath("original/3.png"));
            QTest::keyClick(Image, Qt::Key_Backspace);
            QCOMPARE(Open.size(), 2);
            QCOMPARE(Open.last().at(0).toString(), Root.filePath("original/1.png"));
            QTest::keyClick(Image, Qt::Key_Backspace, Qt::ControlModifier);
            QCOMPARE(Open.size(), 2);
            QLineEdit Field(Image); Field.show(); Field.setFocus();
            QTest::keyClick(&Field, Qt::Key_Space);
            QCOMPARE(Field.text(), QString(" "));
            QTest::keyClick(&Field, Qt::Key_Backspace);
            QVERIFY(Field.text().isEmpty());
            QCOMPARE(Open.size(), 2);
            Field.hide(); Pane.Focus();
            ImageFullscreen Fullscreen(&Pane);
            Fullscreen.Enter(); Pane.Focus();
            QTest::keyClick(Image, Qt::Key_Backspace);
            QCOMPARE(Open.size(), 3);
            QCOMPARE(Open.last().at(0).toString(), Root.filePath("original/1.png"));
            Fullscreen.Leave();
        }
    }
    void cropByCoordinates()
    {
        QImageView View;
        const QImage Original = Picture(Qt::blue, {80,60});
        View.LoadContent(Original,"crop.png",false);
        View.SetEditModeChecked(true);
        std::unique_ptr<QMenu> Menu(View.CreateContextMenu(&View));
        auto* Crop = Menu->findChild<QAction*>("imageContext.cropCoordinates");
        QVERIFY(Crop && Crop->isEnabled());
        bool Filled = false;
        QTimer Fill;
        connect(&Fill, &QTimer::timeout, &View, [&] {
            auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!Dialog) return;
            const auto Fields = Dialog->findChildren<QSpinBox*>();
            if (Fields.size() == 4) {
                Fields[0]->setValue(10); Fields[1]->setValue(20);
                Fields[2]->setValue(30); Fields[3]->setValue(15);
                Filled = true;
            }
            Dialog->accept();
            Fill.stop();
        });
        Fill.start(10);
        Crop->trigger();
        QTRY_VERIFY(Filled);
        QCOMPARE(View.Content().size(), QSize(30,15));
    }
    void comicDirectionSession()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 6);
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        const auto Config = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto RestoreConfig = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Config); });
        auto &Direction = ComicDirection::Instance();
        const bool Original = Direction.RightToLeft();
        const bool Saved = AppSettings().value("imageView/comic/rtl").toBool();
        const auto Restore = qScopeGuard([&] { Direction.ApplyDefault(Saved); Direction.Select(Original); });
        Direction.ApplyDefault(true);
        Direction.Select(true);
        ImageReadingView First, Second;
        First.Load(Book.Value(), Picture());
        Second.Load(Book.Value(), Picture());
        First.SetMode(ImageReadingView::Single);
        QVERIFY(First.RunCommand("image.left"));
        QCOMPARE(First.State()["page"].toInt(), 1);
        QFile History(hc::defaults::edit::ImageReadingFile(Root.path()));
        const QJsonObject Legacy{{"revision", Book.Value()->revision_}, {"rtl", true},
                                 {"pageId", Book.Value()->pages_[1].id_}};
        QVERIFY(History.open(QIODevice::WriteOnly));
        QVERIFY(History.write(QJsonDocument(QJsonObject{{Book.Value()->path_, Legacy}}).toJson()) > 0);
        History.close();
        Second.SetRightToLeft(false);
        QVERIFY(!First.State()["rtl"].toBool());
        QVERIFY(First.RunCommand("image.right"));
        QCOMPARE(First.State()["page"].toInt(), 2);
        Direction.ApplyDefault(true);
        ImageReadingView Reopened;
        Reopened.Load(Book.Value(), Picture());
        QVERIFY(Reopened.property("readingHistoryRestored").toBool());
        QCOMPARE(Reopened.State()["page"].toInt(), 1);
        QVERIFY(!Reopened.State()["rtl"].toBool());
        QCOMPARE(AppSettings().value("imageView/comic/rtl").toBool(), Saved);
        Direction.ApplyDefault(false);
        Direction.ApplyDefault(true);
        QVERIFY(First.State()["rtl"].toBool());
        QVERIFY(Reopened.State()["rtl"].toBool());
    }
    void readerModeNumberKeys()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("pages"), 6);
        DocumentWorkspaceWidget Window(Root.filePath("recovery"));
        Window.show(); Window.activateWindow();
        Window.Handle({{"action","open"},{"path",Root.filePath("pages")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(Window)["lifecycle"] == "ready", 20000);
        auto* Reader = Window.findChild<ImageReadingView*>();
        QVERIFY(Reader && Reader->isVisible());
        Reader->setFocus();
        QTest::keyClick(Reader, Qt::Key_5);
        QTRY_COMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Webtoon));
        QTest::keyClick(Reader, Qt::Key_6);
        QTRY_COMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Comic));
        QVERIFY(Reader->State()["rtl"].toBool());
        QTest::keyClick(Reader, Qt::Key_7);
        QTRY_VERIFY(!Reader->State()["rtl"].toBool());
        QTest::keyClick(Reader, Qt::Key_8);
        QTRY_COMPARE(Reader->State()["fit"].toInt(), 2);
        QTest::keyClick(Reader, Qt::Key_F6);
        auto* Progress = Reader->findChild<QSlider*>("imageNavigatorProgress");
        QTRY_VERIFY(Progress && Progress->hasFocus());
        QTest::keyClick(Progress, Qt::Key_Escape);
        QTRY_VERIFY(Reader->hasFocus());
        auto* More = Reader->findChild<QToolButton*>("imageNavigatorMore");
        QVERIFY(More && More->menu());
        auto* ModeMenu = More->menu()->actions().first()->menu();
        QVERIFY(ModeMenu);
        ModeMenu->popup(Reader->mapToGlobal(QPoint(0,0)));
        QTRY_VERIFY(ModeMenu->isVisible());
        ModeMenu->setActiveAction(ModeMenu->actions().first());
        QTest::keyClick(ModeMenu, Qt::Key_Down);
        QTest::keyClick(ModeMenu, Qt::Key_Return);
        QTRY_COMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Webtoon));
    }
    void longWebtoonKeyboardNavigation()
    {
        auto Book = std::make_shared<ImageBook>();
        Book->pages_.resize(10000);
        ImageReadingView View;
        View.SetPrivate(true);
        View.Load(Book);
        QVERIFY(View.RunCommand("image.singlePage"));
        QCOMPARE(View.State()["mode"].toInt(), int(ImageReadingView::Single));
        QVERIFY(View.RunCommand("image.comicRTL"));
        QVERIFY(View.State()["rtl"].toBool());
        QVERIFY(View.RunCommand("image.webtoon"));
        View.SetFit(0);
        View.SetGap(16);
        const qreal Max = Book->pages_.size() * 1416. - View.viewport()->height();
        for (int I = 1; I <= 512; ++I) {
            const int Progress = (I * 7919) % 1000000;
            View.SeekProgress(Progress);
            const qreal Y = Max * Progress / 1000000.;
            const int Page = int((Y + 16) / 1416);
            QCOMPARE(View.State()["page"].toInt(), Page);
            QVERIFY(qAbs(View.State()["relative"].toDouble() - (Y - Page * 1416.) / 1400.) < .00001);
        }
        View.GoTo(5000, .25);
        QVERIFY(View.RunCommand("image.right"));
        QCOMPARE(View.State()["page"].toInt(), 5001);
        QVERIFY(View.RunCommand("image.fitWidth"));
        QCOMPARE(View.State()["fit"].toInt(), 2);
        QVERIFY(View.RunCommand("image.comicLTR"));
        QVERIFY(!View.State()["rtl"].toBool());
    }
    void webtoonKeepsFrameWhileNextPageLoads()
    {
        QTemporaryDir Root;
        for(int I=0;I<20;++I)QVERIFY(Picture(I<10?Qt::white:Qt::blue,{320,1800}).save(Root.filePath(QString("%1.png").arg(I,2,10,QChar('0')))));
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());
        ImageReadingView View;View.SetPrivate(true);View.resize(703,587);
        auto Palette=View.palette();Palette.setColor(QPalette::Base,Qt::black);View.setPalette(Palette);
        View.Load(Book.Value(),Picture(Qt::white,{320,1800}));View.SetMode(ImageReadingView::Webtoon);View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(),10000);
        View.findChild<ImageReadingNavigator*>()->hide();
        const auto Before=View.viewport()->grab().toImage();
        QVERIFY(Before.pixelColor(Before.width()/2,Before.height()/2).red()>245);
        View.GoTo(12,.1);
        // No event pumping: the destination's asynchronous read cannot have
        // published pixels yet. The previous complete screen must survive.
        View.findChild<ImageReadingNavigator*>()->hide();
        QCOMPARE(View.viewport()->grab().toImage(),Before);
        QTRY_VERIFY_WITH_TIMEOUT(!View.CurrentImage().isNull() && View.CurrentImage().pixelColor(0,0).blue()>245 && View.CurrentImage().pixelColor(0,0).red()<10,10000);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(),10000);
        View.findChild<ImageReadingNavigator*>()->hide();
        const auto After=View.viewport()->grab().toImage();
        QCOMPARE(After.pixelColor(After.width()/2,After.height()/2),QColor(Qt::blue));
        View.Cancel();
    }
    void webtoonHasNoBackgroundSeamsWhileScrolling()
    {
        QTemporaryDir Root;const QImage White=Picture(Qt::white,{91,277});
        for(int I=1;I<=3;++I)QVERIFY(White.save(Root.filePath(QString("%1.png").arg(I))));
        auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());
        ImageReadingView View;View.SetPrivate(true);View.resize(703,587);
        auto Palette=View.palette();Palette.setColor(QPalette::Base,Qt::black);View.setPalette(Palette);
        View.Load(Book.Value(),White);View.SetMode(ImageReadingView::Webtoon);View.show();
        // Discover every page size, then keep a join in view while scrolling
        // through fractional device-pixel offsets and newly requested tiles.
        for(int I=0;I<3;++I){View.GoTo(I);QTRY_VERIFY_WITH_TIMEOUT(!View.CurrentImage().isNull(),10000);}
        View.GoTo(0,.7);QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(),10000);
        const int Start=View.verticalScrollBar()->value();
        for(int Offset:{0,11,47,133,301,503,797,1201}){
            View.verticalScrollBar()->setValue(Start+Offset);
            // This test checks image tile seams, independently of reading controls.
            View.findChild<ImageReadingNavigator*>()->hide();
            const auto Capture=View.viewport()->grab().toImage();
            const int X=Capture.width()/2;
            for(int Y=0;Y<Capture.height();++Y)
                QVERIFY2(Capture.pixelColor(X,Y).red()>245,qPrintable(QString("background seam at %1, offset %2, DPR %3").arg(Y).arg(Offset).arg(View.devicePixelRatioF())));
        }
        View.Cancel();
    }
    void initialComicWindowFit_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::addColumn<bool>("QuickPreview");
        QTest::addColumn<int>("Mode");
        QTest::addColumn<int>("Fit");
        QTest::addColumn<bool>("Spread");
        QTest::addColumn<bool>("Adjust");
        QTest::newRow("viewer-window-spread") << true << false << int(ImageReadingView::Comic) << 1 << true << true;
        QTest::newRow("viewer-width-spread") << true << false << int(ImageReadingView::Comic) << 2 << true << true;
        QTest::newRow("editor-window-single") << false << false << int(ImageReadingView::Comic) << 1 << false << true;
        QTest::newRow("editor-width-single") << false << false << int(ImageReadingView::Comic) << 2 << false << true;
        QTest::newRow("viewer-height") << true << false << int(ImageReadingView::Comic) << 3 << true << false;
        QTest::newRow("viewer-webtoon") << true << false << int(ImageReadingView::Webtoon) << 2 << true << false;
        QTest::newRow("quick-preview") << true << true << int(ImageReadingView::Comic) << 1 << true << false;
    }
    void initialComicWindowFit()
    {
        QFETCH(bool, Hosted);
        QFETCH(bool, QuickPreview);
        QFETCH(int, Mode);
        QFETCH(int, Fit);
        QFETCH(bool, Spread);
        QFETCH(bool, Adjust);
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto OldConfig = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", OldConfig); });
        const auto Path = Root.filePath("comic.cbz");
        const QSize PageSize = Spread ? QSize(310, 320) : QSize(450, 275);
        {
            QZipWriter Zip(Path);
            Zip.addFile("1.png", Png(Qt::red, PageSize));
            Zip.addFile("2.png", Png(Qt::blue, PageSize));
            Zip.addFile("3.png", Png(Qt::green, QSize(420, 160)));
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
        }
        const auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        const auto Put = [](const QString& FileName, const QJsonObject& Object) {
            QFile File(FileName);
            const auto Bytes = QJsonDocument(Object).toJson();
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
        };
        const QJsonObject Reading{{"revision", Book.Value()->revision_}, {"pageId", Book.Value()->pages_.front().id_},
            {"mode", Mode}, {"modeOrigin", "user"}, {"fit", Fit}, {"webtoonFit", Fit}};
        QVERIFY(Put(hc::defaults::edit::ImageReadingFile(Root.path()), {{Book.Value()->path_, Reading}}));
        const auto Screen = qApp->primaryScreen()->availableGeometry();
        const auto Initial = QSize(850, 650).boundedTo(Screen.size() - QSize(32, 32));
        const auto Preferences = Hosted ? Root.filePath(hc::defaults::edit::ViewerConfigFileName) : hc::defaults::edit::SettingsFile(Root.path());
        auto Settings = hc::defaults::edit::DefaultDocument();
        Settings["window"] = QJsonObject{{"width", Initial.width()}, {"height", Initial.height()}};
        QVERIFY(Put(Preferences, Settings));

        DocumentWorkspaceWidget Window(Root.filePath("recovery"), Hosted);
        Window.setProperty("hc.quickPreview", QuickPreview);
        if (!Hosted || QuickPreview) Window.show();
        const auto Open = Window.Handle({{"action", "open"}, {"path", Path}});
        QVERIFY(!Open.contains("error"));
        QTRY_COMPARE_WITH_TIMEOUT(Document(Window)["lifecycle"].toString(), QString("ready"), 15000);
        if (Hosted && !QuickPreview) {
            Window.RestoreWindowSize();
            Window.show();
        }
        auto* Reader = Window.findChild<ImageReadingView*>();
        QVERIFY(Reader);
        QCOMPARE(Reader->State()["mode"].toInt(), Mode);
        QCOMPARE(Reader->State()["fit"].toInt(), Fit);
        const auto Margin = [&] {
            const auto View = Reader->viewport()->size();
            const auto Expected = qreal(View.width()) * PageSize.height() / (PageSize.width() * (Spread ? 2 : 1));
            return qAbs(View.height() - Expected);
        };
        if (Adjust) {
            const auto Geometry = [&] {
                const auto View = Reader->viewport()->size();
                return QString("initial %1x%2, window %3x%4, viewport %5x%6, margin difference %7, last page %8")
                    .arg(Initial.width()).arg(Initial.height()).arg(Window.width()).arg(Window.height())
                    .arg(View.width()).arg(View.height()).arg(Margin()).arg(Reader->State()["lastPage"].toInt());
            };
            QTRY_VERIFY2_WITH_TIMEOUT(Window.height() != Initial.height() && Margin() <= 2, qPrintable(Geometry()), 5000);
            QCOMPARE(Window.width(), Initial.width());
            QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedLastPage"].toInt(), Spread ? 1 : 0, 10000);
            const auto HasNoGaps = [&] {
                const auto Frame = Reader->viewport()->grab().toImage();
                const auto IsRed = [](const QColor& Color) {
                    return Color.red() > 220 && Color.green() < 35 && Color.blue() < 35;
                };
                return Frame.height() > 4 && IsRed(Frame.pixelColor(Frame.width() / 4, 2))
                    && IsRed(Frame.pixelColor(Frame.width() / 4, Frame.height() - 3));
            };
            QTRY_VERIFY_WITH_TIMEOUT(HasNoGaps(), 10000);
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(Reader->HasPresentationImage(), 10000);
            QCOMPARE(Window.size(), Initial);
        }
        const auto Settled = Window.size();
        Reader->GoTo(2);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedPage"].toInt(), 2, 10000);
        QCOMPARE(Window.size(), Settled);

        Window.hide();
        QFile Saved(Preferences);
        QVERIFY(Saved.open(QIODevice::ReadOnly));
        const auto SavedWindow = QJsonDocument::fromJson(Saved.readAll()).object()["window"].toObject();
        QCOMPARE(SavedWindow["height"].toInt(), Initial.height());
    }
    void comicVolumeUpdatesTabAndPersistsCover_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::addColumn<int>("Mode");
        QTest::addColumn<QString>("First");
        QTest::addColumn<QString>("Last");
        const auto Bare = QStringLiteral("%1.zip");
        const auto Ebook = QStringLiteral("의룡.v%1.(eBook).zip");
        QTest::newRow("editor-comic") << false << int(ImageReadingView::Comic) << Bare.arg("09") << Bare.arg("10");
        QTest::newRow("editor-webtoon") << false << int(ImageReadingView::Webtoon) << Bare.arg("09") << Bare.arg("10");
        QTest::newRow("viewer-comic") << true << int(ImageReadingView::Comic) << Bare.arg("09") << Bare.arg("10");
        QTest::newRow("viewer-webtoon") << true << int(ImageReadingView::Webtoon) << Bare.arg("09") << Bare.arg("10");
        QTest::newRow("editor-comic-ebook") << false << int(ImageReadingView::Comic) << Ebook.arg("09") << Ebook.arg("10");
        QTest::newRow("viewer-comic-ebook") << true << int(ImageReadingView::Comic) << Ebook.arg("09") << Ebook.arg("10");
        const auto Tagged = QStringLiteral("허구추리 24권 [원본] [1500px].zip");
        const auto Plain = QStringLiteral("허구추리 25권.zip");
        const auto Eleven = QStringLiteral("황천의 츠가이 11.zip");
        const auto Twelve = QStringLiteral("황천의 츠가이 12권.zip");
        QTest::newRow("editor-mixed-unit") << false << int(ImageReadingView::Comic) << Eleven << Twelve;
        QTest::newRow("viewer-mixed-unit") << true << int(ImageReadingView::Comic) << Eleven << Twelve;
        QTest::newRow("editor-comic-tags") << false << int(ImageReadingView::Comic) << Tagged << Plain;
        QTest::newRow("viewer-comic-tags") << true << int(ImageReadingView::Comic) << Tagged << Plain;
    }
    void comicVolumeUpdatesTabAndPersistsCover()
    {
        QFETCH(bool, Hosted);
        QFETCH(int, Mode);
        QFETCH(QString, First);
        QFETCH(QString, Last);
        QTemporaryDir Root;
        const auto OldConfig=qApp->property("documentViewsConfigDir");qApp->setProperty("documentViewsConfigDir",Root.filePath("config"));
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);});
        for (const auto& Name : {First, Last}) {
            QZipWriter Zip(Root.filePath(Name));
            Zip.addFile("1.png", Png());
            Zip.addFile("2.png", Png(Qt::blue));
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
        }
        DocumentWorkspaceWidget W(Root.filePath("recovery"),Hosted);W.resize(800,600);W.show();
        W.Handle({{"action","open"},{"path",Root.filePath(First)}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
        auto* Pane=W.findChild<DocumentViewPane*>();QVERIFY(Pane);auto* Reader=Pane->findChild<ImageReadingView*>();QVERIFY(Reader);
        Reader->SetMode(static_cast<ImageReadingView::Mode>(Mode));
        QCOMPARE(Reader->State()["mode"].toInt(), Mode);
        auto* Cover=Pane->findChild<QAction*>("imageCover");QVERIFY(Cover);Cover->setChecked(false);
        QCOMPARE(AppSettings().value("imageView/comic/coverAlone").toBool(),false);
        const auto Id=Document(W)["documentId"].toString();
        Pane->Focus();QTest::keyClick(Reader,Qt::Key_BracketRight);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(),Root.filePath(Last),20000);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedPage"].toInt(-1), 0, 20000);
        QVERIFY(Reader->State()["pageError"].toString().isEmpty());
        QCOMPARE(Document(W)["documentId"].toString(),Id);QVERIFY(!Reader->State()["cover"].toBool());
        QTest::keyClick(Reader,Qt::Key_BracketRight);
        QTRY_COMPARE(Reader->State()["error"].toString(), QStringLiteral("이어서 읽을 권이 없습니다."));
        const auto Fields = Pane->StatusFields();
        QVERIFY(std::any_of(Fields.cbegin(), Fields.cend(), [](const DocumentStatusField& Field) {
            return Field.id_ == "viewError" && Field.text_ == QStringLiteral("이어서 읽을 권이 없습니다.");
        }));
        test::DocumentTabs Tabs(&W);if(Tabs)QCOMPARE(Tabs.tabText(Tabs.currentIndex()),Last);
        QTest::keyClick(Reader,Qt::Key_BracketLeft);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(),Root.filePath(First),20000);
        if(Tabs)QCOMPARE(Tabs.tabText(Tabs.currentIndex()),First);
        ImageReadingView Reopened;auto Book=OpenImageBook(Root.filePath(First));QVERIFY(Book.HasValue());Reopened.Load(Book.Value());
        QVERIFY(!Reopened.State()["cover"].toBool());
        {AppSettings Settings;Settings.setValue("shortcuts/bindings/image.volumeNext","Ctrl+Alt+N");Settings.sync();}
        auto* Next=W.findChild<QAction*>("image.volumeNext");QVERIFY(Next);
        QTRY_COMPARE(Next->shortcut(),QKeySequence("Ctrl+Alt+N"));
        Pane->Focus();QTest::keyClick(Reader,Qt::Key_BracketRight);
        QCOMPARE(Document(W)["path"].toString(),Root.filePath(First));
        QTest::keyClick(Reader,Qt::Key_N,Qt::ControlModifier|Qt::AltModifier);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(),Root.filePath(Last),20000);
        Reopened.Cancel();QTRY_VERIFY_WITH_TIMEOUT(W.RequestClose(),20000);
    }
    void reopenNavigatedComic_data()
    {
        QTest::addColumn<bool>("Workspace");
        QTest::newRow("hot-exit") << false;
        QTest::newRow("workspace") << true;
    }
    void reopenNavigatedComic()
    {
        QFETCH(bool, Workspace);
        QTemporaryDir Root;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QFile Config(hc::settings::UnifiedConfig::FileName(Root.path()));
        QVERIFY(Config.open(QIODevice::WriteOnly));
        const QJsonObject Text{{"hotExitPolicyVersion", 1}, {"hotExitEnabled", !Workspace}, {"restoreCleanDocuments", true}};
        const QJsonObject Settings{{"schemaVersion", 2}, {"documentViews", QJsonObject{{"textView", Text}}}};
        Config.write(QJsonDocument(Settings).toJson());
        Config.close();
        const auto Folder = Root.filePath("A"), Recovery = Root.filePath("recovery");
        QVERIFY(QDir().mkpath(Folder));
        for (int I = 1; I <= 3; ++I) {
            QZipWriter Zip(Folder + QString("/0%1.zip").arg(I));
            Zip.addFile("1.png", Png(QColor::fromHsv(I * 60, 220, 200)));
            Zip.addFile("2.png", Png(Qt::blue));
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
        }
        QString Session;
        {
            DocumentWorkspaceWidget Window(Recovery);
            Window.show();
            QCOMPARE(Window.Snapshot()["hotExitEnabled"].toBool(), !Workspace);
            if (Workspace) QVERIFY(Window.OpenWorkspace(Folder));
            Window.Handle({{"action", "open"}, {"path", Folder + "/01.zip"}});
            QTRY_VERIFY_WITH_TIMEOUT(Document(Window)["lifecycle"] == "ready", 20000);
            auto* Reader = Window.findChild<ImageReadingView*>(); QVERIFY(Reader);
            int Current = 1;
            for (int I : {2, 3, 2}) {
                QTest::keyClick(Reader, I < Current ? Qt::Key_BracketLeft : Qt::Key_BracketRight);
                Current = I;
                QTRY_COMPARE_WITH_TIMEOUT(Document(Window)["path"].toString(), Folder + QString("/0%1.zip").arg(I), 20000);
            }
            Session = Window.Snapshot()["workspaceId"].toString();
            QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(), 20000);
        }
        DocumentWorkspaceWidget Next(Recovery);
        Next.show();
        if (Workspace) QVERIFY(Next.OpenWorkspace(Folder, DocumentWorkspaceWidget::WorkspaceOrigin::Startup));
        else QVERIFY(Next.RestoreHotExit(Session));
        QTRY_VERIFY_WITH_TIMEOUT(Document(Next)["lifecycle"] == "ready", 20000);
        QCOMPARE(Next.Snapshot()["documents"].toArray().size(), 1);
        QCOMPARE(Document(Next)["path"].toString(), Folder + "/02.zip");
        auto* Reopened = Next.findChild<ImageReadingView*>(); QVERIFY(Reopened);
        QCOMPARE(Reopened->State()["book"].toString(), Folder + "/02.zip");
    }
    void restoredWorkspaceComicAcceptsSpace_data()
    {
        QTest::addColumn<bool>("OtherComic");
        QTest::newRow("one-tab") << false;
        QTest::newRow("background-comic-tab") << true;
    }
    void restoredWorkspaceComicAcceptsSpace()
    {
        QFETCH(bool, OtherComic);
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Config = Root.filePath("config");
        QVERIFY(QDir().mkpath(Config));
        const auto OldConfig = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Config);
        const auto RestoreConfig = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", OldConfig); });
        const auto Folder = Root.filePath("comics");
        QVERIFY(QDir().mkpath(Folder));
        const auto Path = Folder + "/comic.zip";
        QZipWriter Zip(Path);
        for (int Page = 1; Page <= 5; ++Page)
            Zip.addFile(QString::number(Page) + ".png", Png(QColor::fromHsv(Page * 50, 220, 200)));
        Zip.close();
        QCOMPARE(Zip.status(), QZipWriter::NoError);
        const auto OtherPath = Folder + "/other.zip";
        if (OtherComic) QVERIFY(QFile::copy(Path, OtherPath));
        const auto ReadyReader = [](DocumentWorkspaceWidget& Window) {
            for (auto* Reader : Window.findChildren<ImageReadingView*>())
                if (Reader->isVisible() && Reader->HasPresentationImage()) return Reader;
            return static_cast<ImageReadingView*>(nullptr);
        };
        {
            DocumentWorkspaceWidget Window(Root.filePath("recovery"));
            Window.resize(900, 650);
            Window.show();
            Window.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&Window));
            QVERIFY(Window.OpenWorkspace(Folder));
            const auto Opened = Window.Handle({{"action", "open"}, {"path", Path}});
            QVERIFY(!Opened.contains("error"));
            QTRY_VERIFY_WITH_TIMEOUT(ReadyReader(Window), 20000);
            auto* Reader = ReadyReader(Window);
            Reader->SetMode(ImageReadingView::Comic);
            Reader->GoTo(1);
            QTRY_COMPARE(Reader->State()["presentedPage"].toInt(-1), 1);
            if (OtherComic) {
                QVERIFY(!Window.Handle({{"action", "open"}, {"path", OtherPath}}).contains("error"));
                QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 20000);
                Window.Handle({{"action", "activate"}, {"documentId", Opened["documentId"]}});
            }
            QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 20000);
            Window.RequestClose();
            QTRY_VERIFY_WITH_TIMEOUT(Window.Snapshot()["documents"].toArray().isEmpty(), 20000);
        }
        DocumentWorkspaceWidget Restored(Root.filePath("recovery"));
        Restored.show();
        Restored.activateWindow();
        QVERIFY(Restored.OpenWorkspace(Folder, DocumentWorkspaceWidget::WorkspaceOrigin::Startup));
        QCOMPARE(Restored.Snapshot()["documents"].toArray().size(), OtherComic ? 2 : 1);
        QVERIFY(QTest::qWaitForWindowActive(&Restored));
        QTRY_VERIFY_WITH_TIMEOUT(Restored.IsIdle(), 20000);
        QCOMPARE(Restored.Snapshot()["activeDocumentId"], Document(Restored)["documentId"]);
        QTRY_VERIFY_WITH_TIMEOUT(ReadyReader(Restored), 20000);
        auto* Reader = ReadyReader(Restored);
        QCOMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Comic));
        QTRY_COMPARE(Reader->State()["presentedPage"].toInt(-1), 1);
        QTest::keyClick(Restored.windowHandle(), Qt::Key_Space);
        QTRY_VERIFY(Reader->State()["presentedPage"].toInt(-1) > 1);
    }
    void imageKeysOpenSiblingAndReturnToPrevious()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("images"), 3);
        DocumentWorkspaceWidget W(Root.filePath("recovery"));
        W.resize(800, 600); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        const auto Current = [&] {
            const auto State = W.Snapshot();
            for (const auto& Item : State["documents"].toArray()) {
                const auto Doc = Item.toObject();
                if (Doc["documentId"] == State["activeDocumentId"]) return Doc;
            }
            return QJsonObject{};
        };
        W.Handle({{"action", "open"}, {"path", Root.filePath("images/2.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Current()["lifecycle"] == "ready", 20000);
        const auto Id = Current()["documentId"].toString();
        auto* Pane = W.findChild<DocumentViewPane*>(); QVERIFY(Pane); Pane->Focus();
        QTest::keyClick(Pane->InputWidget(), Qt::Key_Space);
        QTRY_COMPARE_WITH_TIMEOUT(Current()["path"].toString(), Root.filePath("images/3.png"), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(Current()["lifecycle"] == "ready", 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!Current()["loading"].toBool(), 20000);
        QCOMPARE(W.Snapshot()["documents"].toArray().size(), 1);
        QCOMPARE(Current()["documentId"].toString(), Id);
        auto* Image = qobject_cast<QImageView*>(QApplication::focusWidget()); QVERIFY(Image);
        QTest::keyClick(Image, Qt::Key_Backspace);
        QTRY_COMPARE_WITH_TIMEOUT(Current()["path"].toString(), Root.filePath("images/2.png"), 20000);
        QCOMPARE(W.Snapshot()["documents"].toArray().size(), 1);
        QCOMPARE(Current()["documentId"].toString(), Id);
    }
    void navigationKeepsDirtyImageOnCancelOrDecodeFailure()
    {
        QTemporaryDir Root; Fixture(Root.path(), 3);
        DocumentWorkspaceWidget W(Root.filePath("recovery")); W.resize(800,600); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        W.Handle({{"action","open"},{"path",Root.filePath("2.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
        const auto Id=Document(W)["documentId"].toString();
        W.Handle({{"action","image.rotate"},{"angle",90},{"documentId",Id}});
        QVERIFY(Document(W)["dirty"].toBool());
        auto* Pane=W.findChild<DocumentViewPane*>();QVERIFY(Pane);Pane->Focus();
        auto* Image=Pane->findChild<QImageView*>();QVERIFY(Image);
        QTRY_COMPARE(Image->imageCountInDirectory(),3);QTRY_VERIFY(W.IsIdle());
        int Prompted=0;
        W.SetClosePrompt([&](const QString&){++Prompted;return int(QMessageBox::Cancel);});
        QTest::keyClick(Pane->InputWidget(),Qt::Key_Space);QTRY_COMPARE(Prompted,1);
        QCOMPARE(Document(W)["path"].toString(),Root.filePath("2.png"));QVERIFY(Document(W)["dirty"].toBool());
        QFile Broken(Root.filePath("3.png"));QVERIFY(Broken.open(QIODevice::WriteOnly|QIODevice::Truncate));Broken.write("broken");Broken.close();
        W.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
        QTest::keyClick(Pane->InputWidget(),Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(!Document(W)["error"].toString().isEmpty(),20000);
        QVERIFY(!Document(W)["loading"].toBool());
        QCOMPARE(Document(W)["path"].toString(),Root.filePath("2.png"));QVERIFY(Document(W)["dirty"].toBool());
        QCOMPARE(Pane->findChild<QImageView*>()->Content().size(),QSize(120,80));
        QVERIFY(Picture(Qt::blue).save(Root.filePath("3.png")));
        W.SetClosePrompt([](const QString&){return int(QMessageBox::Save);});
        QTest::keyClick(Pane->InputWidget(),Qt::Key_Space);
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["path"].toString(),Root.filePath("3.png"),20000);
        QCOMPARE(Document(W)["documentId"].toString(),Id);QVERIFY(!Document(W)["dirty"].toBool());
        QCOMPARE(W.Snapshot()["documents"].toArray().size(),1);
        QCOMPARE(QImage(Root.filePath("2.png")).size(),QSize(120,80));
        QCOMPARE(QImage(Root.filePath("3.png")).size(),QSize(80,120));
    }
    void tabAndWindowCloseDuringImageRendering()
    {
        QTemporaryDir Root; Fixture(Root.path(),1);
        for(const bool CloseWindow:{false,true}){
            DocumentWorkspaceWidget W(Root.filePath("recovery"),true);W.resize(800,600);W.show();
            W.Handle({{"action","open"},{"path",Root.filePath("1.png")}});
            QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
            auto* Image=W.findChild<QImageView*>();QVERIFY(Image);
            Image->SetDisplayFilter("spline64");QVERIFY(Image->IsRendering());
            if(CloseWindow){W.RequestViewerClose();QTRY_VERIFY_WITH_TIMEOUT(W.Snapshot()["closeRequested"].toBool(),20000);}
            else{test::DocumentTabs Tabs(&W);QVERIFY(Tabs);Tabs.requestClose(0);}
            QCOMPARE(W.Snapshot()["documents"].toArray().size(),0);
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        }
    }
    void tabCloseDuringPendingEditWaitsForSaveChoice()
    {
        QTemporaryDir Root; Fixture(Root.path(),1);
        DocumentWorkspaceWidget W(Root.filePath("recovery"));W.resize(800,600);W.show();
        W.Handle({{"action","open"},{"path",Root.filePath("1.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
        auto* Image=W.findChild<QImageView*>();QVERIFY(Image);
        QVERIFY(Image->ApplyResize(QSize(200,300),"spline16"));QVERIFY(Image->IsEditing());
        int Prompts=0;W.SetClosePrompt([&](const QString&){++Prompts;return int(QMessageBox::Cancel);});
        test::DocumentTabs Tabs(&W);QVERIFY(Tabs);Tabs.requestClose(0);
        QCOMPARE(W.Snapshot()["documents"].toArray().size(),1);
        QTRY_COMPARE_WITH_TIMEOUT(Prompts,1,20000);
        QVERIFY(Document(W)["dirty"].toBool());
        QTest::qWait(50);QCOMPARE(Prompts,1);
        W.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});Tabs.requestClose(0);
        QCOMPARE(W.Snapshot()["documents"].toArray().size(),0);
    }
    void tabCloseDuringSaveCompletesTheWrite()
    {
        QTemporaryDir Root; Fixture(Root.path(),1);
        DocumentWorkspaceWidget W(Root.filePath("recovery"));W.resize(800,600);W.show();
        W.Handle({{"action","open"},{"path",Root.filePath("1.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"]=="ready",20000);
        const auto Id=Document(W)["documentId"].toString();
        W.Handle({{"action","image.rotate"},{"angle",90},{"documentId",Id}});
        W.Handle({{"action","save"},{"documentId",Id}});QVERIFY(Document(W)["saving"].toBool());
        test::DocumentTabs Tabs(&W);QVERIFY(Tabs);Tabs.requestClose(0);
        QCOMPARE(W.Snapshot()["documents"].toArray().size(),1);
        QTRY_COMPARE_WITH_TIMEOUT(W.Snapshot()["documents"].toArray().size(),0,20000);
        QCOMPARE(QImage(Root.filePath("1.png")).size(),QSize(120,80));
    }
    void readingBackspaceMovesToPreviousPage()
    {
        QTemporaryDir Root; Fixture(Root.path(), 3);
        const auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.resize(400, 500); View.Load(Book.Value(), Picture());
        View.SetMode(ImageReadingView::Single); View.show(); View.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&View)); View.setFocus(); View.GoTo(2);
        QTest::keyClick(&View, Qt::Key_Backspace);
        QCOMPARE(View.State()["page"].toInt(), 1);
        QTest::keyClick(&View, Qt::Key_Space);
        QCOMPARE(View.State()["page"].toInt(), 2);
    }
    void restoredPageUsesItsOwnPixels()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 3);
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        {
            ImageReadingView V;
            V.Load(Book.Value(), Picture(Qt::red));
            V.GoTo(2);
            V.SavePosition();
        }
        ImageReadingView Restored;
        Restored.resize(400, 500);
        Restored.Load(Book.Value(), Picture(Qt::red));
        Restored.show();
        QCOMPARE(Restored.State()["page"].toInt(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(!Restored.CurrentImage().isNull(), 20000);
        QVERIFY(Restored.CurrentImage().pixelColor(0, 0) != QColor(Qt::red));
    }
    void webtoonStartsInOriginalSizeAndRestoresSavedFit()
    {
        QTemporaryDir Root;
        const auto FirstPath = Root.filePath("book 1"), SecondPath = Root.filePath("book 2");
        Fixture(FirstPath, 3); Fixture(SecondPath, 3);
        const auto First = OpenImageBook(FirstPath), Second = OpenImageBook(SecondPath);
        QVERIFY(First.HasValue() && Second.HasValue());
        ImageReadingView Reader;
        Reader.Load(First.Value(), Picture());
        Reader.SetMode(ImageReadingView::Webtoon);
        QCOMPARE(Reader.State()["fit"].toInt(), 0);
        QCOMPARE(Reader.State()["zoom"].toDouble(), 1.);
        Reader.SetFit(2);
        Reader.Zoom(1.25);
        Reader.SavePosition();

        Reader.Load(Second.Value(), Picture());
        QCOMPARE(Reader.State()["fit"].toInt(), 0);
        QCOMPARE(Reader.State()["zoom"].toDouble(), 1.);
        Reader.Load(First.Value(), Picture());
        QVERIFY(Reader.property("readingHistoryRestored").toBool());
        QCOMPARE(Reader.State()["fit"].toInt(), 2);
        QCOMPARE(Reader.State()["zoom"].toDouble(), 1.25);
    }
    void readingAdjustmentPreview_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("comic") << int(ImageReadingView::Comic);
        QTest::newRow("webtoon") << int(ImageReadingView::Webtoon);
    }
    void readingAdjustmentPreview()
    {
        QFETCH(int, Mode);
        QTemporaryDir Root;
        const auto Path = Root.filePath("book");
        QVERIFY(QDir().mkpath(Path));
        const auto Image = Picture(QColor(85, 120, 145), {400, 900}); // Covers the middle of the window in every mode.
        QVERIFY(Image.save(Path + "/1.png"));
        QVERIFY(Image.save(Path + "/2.png"));
        const auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        // Records written before 2026-12 hold the values of the old scale. They keep their strength.
        const auto OldConfig = qApp->property("documentViewsConfigDir");
        QTemporaryDir Config;
        qApp->setProperty("documentViewsConfigDir", Config.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", OldConfig); });
        {
            const QJsonObject Entry{{"revision", Book.Value()->revision_}, {"pageId", Book.Value()->pages_.front().id_}, {"mode", Mode}, {"modeOrigin", "user"},
                {"brightness", .05}, {"contrast", 1.12}, {"gamma", .85}, {"sharpness", .21}, {"grayscale", true}, {"invert", true}};
            QFile File(hc::defaults::edit::ImageReadingFile(Config.path()));
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.write(QJsonDocument(QJsonObject{{Book.Value()->path_, Entry}}).toJson());
        }
        ImageAdjustment Expected;
        Expected.brightness_ = 10; Expected.contrast_ = 10; Expected.gamma_ = .85; Expected.sharpness_ = 13;
        Expected.grayscale_ = Expected.invert_ = true;

        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));
        Workspace.resize(1100, 750);
        Workspace.show();
        Workspace.Handle({{"action", "open"}, {"path", Path}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(Workspace)["lifecycle"] == "ready", 20000);
        auto *Pane = Workspace.findChild<DocumentViewPane *>();
        QVERIFY(Pane);
        auto *Reader = Pane->findChild<ImageReadingView *>();
        auto *Panel = Pane->findChild<ImageQualityPanel *>();
        auto *Toggle = Pane->findChild<QAction *>("imageQualityButton");
        QVERIFY(Reader && Panel && Toggle);
        QCOMPARE(Reader->State()["mode"].toInt(), Mode);
        QCOMPARE(Reader->Adjustment(), Expected);
        Toggle->trigger();
        QTRY_VERIFY(Panel->isVisible());
        auto *Gray = Panel->findChild<QAbstractButton *>("imageAdjustment.grayscale");
        auto *Invert = Panel->findChild<QAbstractButton *>("imageAdjustment.invert");
        QVERIFY(Gray && Gray->isChecked());
        QVERIFY(Invert && Invert->isChecked());
        Expected.invert_ = false;
        Reader->SetAdjustment(Expected);
        QVERIFY(!Invert->isChecked());

        const auto Pixel = [&] {
            const auto Viewport = Reader->viewport()->grab().toImage();
            return Viewport.pixelColor(Viewport.rect().center());
        };
        QTRY_VERIFY_WITH_TIMEOUT(!Reader->IsBusy() && Pixel().red() == Pixel().green() && Pixel().red() > 50 && Pixel().red() < 150, 20000);
        // Dragging a slider changes the picture at once and does not read or resample the page again.
        auto *Slider = Panel->findChild<QSlider *>("imageAdjustment.brightness.slider");
        auto *Number = Panel->findChild<QAbstractSpinBox *>("imageAdjustment.brightness.value");
        QVERIFY(Slider && Number);
        const auto Renders = Reader->State()["renderRequests"].toDouble();
        const auto Before = Pixel();
        QStyleOptionSlider Option;
        Option.initFrom(Slider);
        Option.orientation = Qt::Horizontal;
        Option.minimum = Slider->minimum();
        Option.maximum = Slider->maximum();
        Option.sliderPosition = Slider->sliderPosition();
        const auto Handle = Slider->style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderHandle, Slider);
        QTest::mousePress(Slider, Qt::LeftButton, Qt::NoModifier, Handle.center());
        const QPoint Target(Slider->width() * 3 / 4, Handle.center().y());
        QMouseEvent Drag(QEvent::MouseMove, Target, Slider->mapToGlobal(Target), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(Slider, &Drag);
        QVERIFY(Slider->isSliderDown());
        QVERIFY(Reader->Adjustment().brightness_ > 30);
        QVERIFY(Pixel().red() > Before.red() + 20);
        QCOMPARE(Reader->State()["renderRequests"].toDouble(), Renders);
        QTest::mouseRelease(Slider, Qt::LeftButton, Qt::NoModifier, Target);
        // One step of the number box is one step of the slider.
        const auto Brightness = Reader->Adjustment().brightness_;
        Number->stepUp();
        QCOMPARE(Reader->Adjustment().brightness_, Brightness + 1);
        for (const auto *Name : {"contrast", "gamma", "sharpness"}) {
            auto *Other = Panel->findChild<QSlider *>(QStringLiteral("imageAdjustment.%1.slider").arg(QLatin1String(Name)));
            QVERIFY2(Other, Name);
            const auto Old = Reader->Adjustment();
            Other->setValue(Other->value() + (Other->maximum() - Other->minimum()) / 10);
            QVERIFY2(!(Reader->Adjustment() == Old), Name);
        }
        const auto Chosen = Reader->Adjustment();
        Reader->SavePosition();
        ImageReadingView Reopened;
        Reopened.Load(Book.Value(), Image);
        QCOMPARE(Reopened.Adjustment(), Chosen);

        auto *Reset = Panel->findChild<QAbstractButton *>("imageAdjustment.resetAll");
        QVERIFY(Reset);
        Reset->click();
        QVERIFY(!Gray->isChecked());
        QCOMPARE(Reader->Adjustment(), ImageAdjustment{});
        QTRY_COMPARE_WITH_TIMEOUT(Pixel(), QColor(85, 120, 145), 20000);
    }
    void privateReadingIsScopedToItsView()
    {
        QTemporaryDir Root;
        Fixture(Root.path(), 2);
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        {
            ImageReadingView Private;
            Private.SetPrivate(true);
            Private.Load(Book.Value(), Picture());
            Private.GoTo(1);
            Private.SavePosition();
            ImageReadingView Fresh;
            Fresh.Load(Book.Value(), Picture());
            QCOMPARE(Fresh.State()["page"].toInt(), 0);
            Fresh.GoTo(1);
            Fresh.SavePosition();
        }
        ImageReadingView Restored;
        Restored.Load(Book.Value(), Picture());
        QCOMPARE(Restored.State()["page"].toInt(), 1);
        QVERIFY(!QCoreApplication::instance()->property("privateReading").toBool());
    }
    void readingExportKeepsBookIdentity()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("book"), 2);
        DocumentWorkspaceWidget W(Root.filePath("recovery"));
        W.resize(900, 650);
        W.show();
        W.Handle({{"action", "open"}, {"path", Root.filePath("book")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto *Reader = W.findChild<ImageReadingView *>();
        QVERIFY(Reader);
        QTRY_VERIFY_WITH_TIMEOUT(!Reader->CurrentImage().isNull(), 20000);
        const auto Before = Document(W);
        const auto Destination = Root.filePath("export.png");
        const auto Id = Before["documentId"].toString();
        const auto Saved = W.Handle({{"action", "saveAs"}, {"documentId", Id}, {"path", Destination}});
        QVERIFY2(!Saved.contains("error"), qPrintable(Saved["error"].toString()));
        Reader->GoTo(1);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(Destination), 20000);
        QTRY_VERIFY(W.IsIdle());
        QCOMPARE(Document(W)["path"], Before["path"]);
        QVERIFY(Document(W)["sourceToken"] == Before["sourceToken"]);
        QFile F(Destination);
        QVERIFY(F.open(QIODevice::ReadOnly));
        const auto Export = F.readAll();
        F.close();
        W.Handle({{"action", "save"}, {"documentId", Id}});
        QTest::qWait(50);
        QVERIFY(F.open(QIODevice::ReadOnly));
        QCOMPARE(F.readAll(), Export);
        const auto Artifacts = qEnvironmentVariable("HC_IMAGE_TEST_ARTIFACTS");
        if (!Artifacts.isEmpty())
            QVERIFY(W.grab().save(Artifacts + "/comic-view.png"));
    }
    void readingNavigatorInWindowAndFullscreen_data()
    {
        QTest::addColumn<bool>("Fullscreen"); QTest::addColumn<bool>("Webtoon");
        QTest::newRow("comic-window") << false << false;
        QTest::newRow("comic-fullscreen") << true << false;
        QTest::newRow("webtoon-window") << false << true;
        QTest::newRow("webtoon-fullscreen") << true << true;
    }
    void readingNavigatorInWindowAndFullscreen()
    {
        QFETCH(bool, Fullscreen); QFETCH(bool, Webtoon);
        const auto Private = qApp->property("privateReading"); qApp->setProperty("privateReading", true);
        const auto Cursor = QCursor::pos();
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); QCursor::setPos(Cursor); });
        QTemporaryDir Root; Fixture(Root.filePath("book 1"), 6); Fixture(Root.filePath("book 2"), 4);
        auto Book = OpenImageBook(Root.filePath("book 1")); QVERIFY(Book.HasValue());
        QWidget W; auto *Layout = new QVBoxLayout(&W); Layout->setContentsMargins(0, 0, 0, 0);
        auto *Reader = new ImageReadingView(&W); Layout->addWidget(Reader); Reader->SetPrivate(true);
        Reader->Load(Book.Value(), Picture()); Reader->SetCover(false); Reader->SetAutomaticNext(false);
        Reader->SetMode(Webtoon ? ImageReadingView::Webtoon : ImageReadingView::Comic);
        W.resize(1000, 700); W.show(); W.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&W));
        ImageFullscreen F(&W, [Reader] { return Reader; }); if (Fullscreen) F.Enter();
        auto *Nav = Reader->findChild<ImageReadingNavigator *>(); QVERIFY(Nav); QTRY_VERIFY(Nav->isVisible());
        auto *Slider = Nav->findChild<QSlider *>("imageNavigatorProgress"); QVERIFY(Slider);
        auto *Pin = Nav->findChild<QToolButton *>("imageNavigatorPin"); QVERIFY(Pin); Pin->setChecked(true);
        if (Webtoon) {
            auto *Fit = Nav->findChild<QComboBox *>("imageNavigatorFit"); QVERIFY(Fit);
            QCOMPARE(Fit->count(), 3);
            QCOMPARE(Fit->itemText(0), QStringLiteral("창에 맞춤"));
            QCOMPARE(Fit->currentText(), QStringLiteral("원본 크기"));
            QCOMPARE(Fit->itemText(2), QStringLiteral("원본 크기"));
            const auto ChooseFit = [Fit](int Row) {
                QTest::mouseClick(Fit, Qt::LeftButton);
                QTRY_VERIFY(Fit->view()->isVisible());
                const auto Index = Fit->model()->index(Row, 0);
                // The popup guards against selecting a row on the release that opened it.
                QTest::qWait(QApplication::doubleClickInterval() + 1);
                QTest::mouseClick(Fit->view()->viewport(), Qt::LeftButton, Qt::NoModifier, Fit->view()->visualRect(Index).center());
                QTRY_VERIFY(!Fit->view()->isVisible());
            };
            const auto VisibleWidth = [Reader] {
                const auto Image = Reader->viewport()->grab().toImage();
                int Width = 0;
                for (int X = 0; X < Image.width(); ++X) {
                    const auto Pixel = Image.pixelColor(X, 4);
                    if (Pixel.red() > 200 && Pixel.green() < 70 && Pixel.blue() < 70) ++Width;
                }
                return Width / Image.devicePixelRatio();
            };
            QTRY_VERIFY(qAbs(VisibleWidth() - Picture().width()) <= 2.);
            ChooseFit(1);
            Reader->GoTo(0, .25);
            QTRY_VERIFY(qAbs(VisibleWidth() - Reader->viewport()->width()) <= 2.);
            ChooseFit(2);
            QCOMPARE(Reader->State()["fit"].toInt(), 0);
            QCOMPARE(Reader->State()["relative"].toDouble(), .25);
            QTRY_VERIFY(qAbs(VisibleWidth() - Picture().width()) <= 2.);
            ChooseFit(0);
            QCOMPARE(Reader->State()["fit"].toInt(), 1);
            const auto Source = Picture().size();
            const qreal WindowWidth = qMin(qreal(Reader->viewport()->width()),
                                          qreal(Reader->viewport()->height()) * Source.width() / Source.height());
            QTRY_VERIFY(qAbs(VisibleWidth() - WindowWidth) <= 2.);
            ChooseFit(1);
            QCOMPARE(Reader->State()["fit"].toInt(), 2);
            QCOMPARE(Fit->currentText(), QStringLiteral("너비 맞춤"));
            QTRY_VERIFY(qAbs(VisibleWidth() - Reader->viewport()->width()) <= 2.);
        }
        for (const auto *Name : {"imageNavigatorPreviousVolume", "imageNavigatorPrevious", "imageNavigatorNext", "imageNavigatorNextVolume"}) {
            auto *Button = Nav->findChild<QToolButton *>(Name); QVERIFY(Button); QVERIFY(Button->isVisible());
            QVERIFY(Button->text().isEmpty()); QVERIFY(!Button->icon().isNull()); QVERIFY(!Button->accessibleName().isEmpty());
        }
        QVERIFY(Reader->viewport()->rect().contains(Nav->geometry()));
        QTest::keyClick(Slider, Qt::Key_End);
        if (Webtoon) QTRY_COMPARE(Reader->verticalScrollBar()->value(), Reader->verticalScrollBar()->maximum());
        else QTRY_COMPARE(Reader->State()["page"].toInt(), 5);
        QTest::keyClick(Slider, Qt::Key_Home); QTRY_COMPARE(Reader->State()["page"].toInt(), 0);
        const auto Progress = [&] { return Webtoon ? Reader->verticalScrollBar()->value() : Reader->State()["page"].toInt(); };
        const QPoint Target(Slider->width() * 4 / 5, Slider->rect().center().y());
        QTest::mousePress(Slider, Qt::LeftButton, Qt::NoModifier, Target);
        QCOMPARE(Progress(), 0);
        QTest::mouseRelease(Slider, Qt::LeftButton, Qt::NoModifier, Target);
        const int Clicked = Progress();
        if (Webtoon) QVERIFY(Clicked > Slider->maximum() * 78 / 100 && Clicked < Slider->maximum() * 82 / 100);
        else QCOMPARE(Clicked, 4);
        QCOMPARE(Progress(), Clicked);

        QTest::keyClick(Slider, Qt::Key_Home);
        QTRY_COMPARE(Slider->sliderPosition(), 0);
        QStyleOptionSlider Option;
        Option.initFrom(Slider);
        Option.orientation = Qt::Horizontal;
        Option.minimum = Slider->minimum();
        Option.maximum = Slider->maximum();
        Option.sliderPosition = Slider->sliderPosition();
        Option.state |= QStyle::State_Horizontal;
        Option.sliderValue = Slider->value();
        Option.pageStep = Slider->pageStep();
        Option.singleStep = Slider->singleStep();
        Option.tickPosition = Slider->tickPosition();
        Option.tickInterval = Slider->tickInterval();
        const auto Handle = Slider->style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderHandle, Slider);
        // Use one local coordinate system for the full drag, including fractional desktop scaling.
        const auto SendButton = [Slider](QEvent::Type Type, QPoint Position) {
            QMouseEvent Event(Type, Position, Slider->mapToGlobal(Position), Qt::LeftButton,
                              Type==QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(Slider, &Event);
        };
        SendButton(QEvent::MouseButtonPress, Handle.center());
        QMouseEvent Drag(QEvent::MouseMove, Target, Slider->mapToGlobal(Target), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(Slider, &Drag);
        const int WhileDragging = Progress();
        SendButton(QEvent::MouseButtonRelease, Target);
        QCOMPARE(WhileDragging, 0);
        QCOMPARE(Progress(), Clicked);
        QTest::keyClick(Slider, Qt::Key_Home);
        QTest::mouseClick(Slider, Qt::LeftButton, Qt::NoModifier, QPoint(Slider->width() - 1, 1));
        QCOMPARE(Progress(), Slider->maximum());
        QTest::mouseClick(Slider, Qt::LeftButton, Qt::NoModifier, QPoint(1, Slider->height() - 2));
        QCOMPARE(Progress(), Slider->minimum());

        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorNext"), Qt::LeftButton);
        if (Webtoon) QVERIFY(Reader->verticalScrollBar()->value() > 0);
        else QTRY_VERIFY(Reader->State()["page"].toInt() > 0);
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorPrevious"), Qt::LeftButton);
        QTRY_COMPARE(Reader->State()["page"].toInt(), 0);
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorNextVolume"), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["book"].toString(), Root.filePath("book 2"), 15000);
        QTRY_VERIFY(!Reader->State()["openingVolume"].toBool());
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorPreviousVolume"), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["book"].toString(), Root.filePath("book 1"), 15000);
        QTRY_VERIFY(!Reader->State()["openingVolume"].toBool());
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorPreviousVolume"), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!Nav->findChild<QLabel *>("imageNavigatorPosition")->toolTip().isEmpty(), 15000);
        Reader->GoTo(0);
        auto *Modes = Nav->findChild<QComboBox *>("imageNavigatorMode"); QVERIFY(Modes);
        // Same term as the menus ('만화', not '코믹'); item order is still mode - 1.
        QCOMPARE(Modes->itemText(0), QStringLiteral("만화")); QCOMPARE(Modes->itemText(1), QStringLiteral("웹툰"));
        QCOMPARE(Nav->findChild<QToolButton *>("imageNavigatorNextVolume")->toolTip(), Webtoon ? QStringLiteral("다음 회차") : QStringLiteral("다음 권"));
        Modes->setCurrentIndex(Webtoon ? 0 : 1); emit Modes->activated(Modes->currentIndex());
        QCOMPARE(Reader->State()["mode"].toInt(), Webtoon ? int(ImageReadingView::Comic) : int(ImageReadingView::Webtoon));
        Reader->SetMode(Webtoon ? ImageReadingView::Webtoon : ImageReadingView::Comic);
        if (Webtoon) Reader->SetFit(2);
        QVERIFY(Slider->isEnabled());
        Reader->setFocus(); QCursor::setPos(Reader->viewport()->mapToGlobal(QPoint(30, 30)));
        Pin->setChecked(false); Reader->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(!Nav->isVisible(), 5000);
        QTest::keyClick(Reader, Qt::Key_F6); QTRY_VERIFY(Nav->isVisible()); QTRY_VERIFY(Slider->hasFocus());
        const auto Artifacts = qEnvironmentVariable("HC_IMAGE_TEST_ARTIFACTS");
        if (!Artifacts.isEmpty()) QVERIFY(W.grab().save(Artifacts + "/navigator-" + QTest::currentDataTag() + ".png"));
        QTest::keyClick(Slider, Qt::Key_Escape); QTRY_VERIFY(Reader->hasFocus());
        if (Fullscreen) { F.Leave(); QTRY_VERIFY(Nav->isVisible()); }
        if (!Fullscreen) {
            W.resize(360, 500); QTRY_VERIFY(Reader->viewport()->rect().contains(Nav->geometry()));
            for (const auto *Name : {"imageNavigatorPreviousVolume", "imageNavigatorPrevious", "imageNavigatorNext", "imageNavigatorNextVolume"}) {
                auto *Button = Nav->findChild<QToolButton *>(Name); QVERIFY(Nav->rect().contains(Button->geometry()));
            }
            if (!Artifacts.isEmpty()) QVERIFY(W.grab().save(Artifacts + "/navigator-narrow-" + QTest::currentDataTag() + ".png"));
        }
        Reader->SetMode(ImageReadingView::Single); QTRY_VERIFY(!Nav->isVisible());
    }

    void readingNavigatorArchivePreviews_data()
    {
        QTest::addColumn<bool>("Webtoon");
        QTest::addColumn<QString>("Extension");
        QTest::newRow("comic-zip") << false << QStringLiteral("zip");
        QTest::newRow("comic-7z") << false << QStringLiteral("7z");
        QTest::newRow("comic-split-7z") << false << QStringLiteral("7z.001");
        QTest::newRow("comic-zipx") << false << QStringLiteral("zipx");
        QTest::newRow("comic-iso") << false << QStringLiteral("iso");
        QTest::newRow("webtoon-cbz") << true << QStringLiteral("cbz");
    }

    void readingNavigatorArchivePreviews()
    {
        QFETCH(bool, Webtoon);
        QFETCH(QString, Extension);
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Path = Root.filePath("reader." + Extension);
        const auto TallPage = [] {
            QImage Image(QSize(200, 3840), QImage::Format_RGB32);
            QPainter Painter(&Image);
            Painter.fillRect(QRect(0, 0, 200, 960), Qt::red);
            Painter.fillRect(QRect(0, 960, 200, 960), Qt::green);
            Painter.fillRect(QRect(0, 1920, 200, 960), Qt::blue);
            Painter.fillRect(QRect(0, 2880, 200, 960), Qt::yellow);
            Painter.end();
            return Image;
        };
        const auto PageBytes = [](int Page) { return Png(Page == 5 ? Qt::green : Page == 7 ? Qt::blue : Qt::red); };
        if (Extension == "zip" || Extension == "cbz") {
            QZipWriter Zip(Path);
            Zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
            if (Webtoon) {
                QByteArray Bytes;
                QBuffer Buffer(&Bytes);
                QVERIFY(Buffer.open(QIODevice::WriteOnly));
                QVERIFY(TallPage().save(&Buffer, "PNG"));
                Zip.addFile("01.png", Bytes);
            } else {
                // The target pages lie outside the reader's initial source prefetch window.
                for (int I = 0; I < 10; ++I)
                    Zip.addFile(QString::number(I) + ".png", PageBytes(I));
            }
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
        } else {
            const bool Zipx = Extension == "zipx", Split = Extension == "7z.001";
            const auto CreatedPath = Zipx ? Root.filePath("source.zip") : Split ? Root.filePath("source.7z") : Path;
            plug::ArchiveUpdate Update{CreatedPath.toStdString(), Root.path().toStdString()};
            for (int I = 0; I < 10; ++I) {
                const auto Name = QString::number(I) + ".png";
                QFile File(Root.filePath(Name));
                QVERIFY(File.open(QIODevice::WriteOnly));
                if (Zipx) {
                    QImageWriter Writer(&File, "png");
                    Writer.setCompression(0);
                    QVERIFY(Writer.write(Picture(I == 5 ? Qt::green : I == 7 ? Qt::blue : Qt::red)));
                } else {
                    const auto Bytes = PageBytes(I);
                    QCOMPARE(File.write(Bytes), Bytes.size());
                }
                Update.add_.push_back(Name.toStdString());
            }
            const auto Backend = plug::MakeBuiltinImageArchiveBackend(plug::ImageArchiveKindForPath(CreatedPath), {});
            QVERIFY(Backend);
            if (Zipx) {
                plug::SevenZipCreateSettings Settings;
                Settings.method_ = plug::SevenZipMethod::Bzip2;
                Settings.solid_ = plug::ArchiveSolidMode::Off;
                Update.creation_ = plug::ArchiveCreationOptions{5, false, Settings};
            } else if (Extension != "iso") {
                Update.creation_ = plug::ArchiveCreationOptions{1, true};
            }
            const auto Created = Backend->Update(std::move(Update), {});
            QVERIFY2(Created.HasValue(), Created.HasValue() ? "" : Created.Failure().code_.c_str());
            if (Zipx) {
                QFile Archive(CreatedPath);
                QVERIFY(Archive.open(QIODevice::ReadOnly));
                const auto Header = Archive.read(10);
                QCOMPARE(Header.size(), 10);
                QCOMPARE(qFromLittleEndian<quint16>(Header.constData() + 8), quint16(12)); // BZIP2
                Archive.close();
                QVERIFY(QFile::rename(CreatedPath, Path));
            } else if (Split) {
                QFile Archive(CreatedPath);
                QVERIFY(Archive.open(QIODevice::ReadOnly));
                const auto Bytes = Archive.readAll();
                QVERIFY(Bytes.size() > 64);
                QFile First(Path), Second(Root.filePath("reader.7z.002"));
                QVERIFY(First.open(QIODevice::WriteOnly) && Second.open(QIODevice::WriteOnly));
                const auto Half = Bytes.size() / 2;
                QCOMPARE(First.write(Bytes.first(Half)), Half);
                QCOMPARE(Second.write(Bytes.sliced(Half)), Bytes.size() - Half);
            }
        }

        auto Started = plug::ImageArchiveBroker::Start();
        QVERIFY(Started.HasValue());
        auto Broker = std::move(Started.Value());
        auto SourcePath = Path;
        if (Extension == "zip" && qEnvironmentVariableIsSet("HC_READER_LOOPBACK_UNC")) {
            QVERIFY(Path.size() > 3 && Path.at(1) == ':');
            SourcePath = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
        }
        Broker->Allow(SourcePath);
        Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        const auto Endpoint = qgetenv("HC_IMAGE_ARCHIVE_BROKER");
        qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Broker->Endpoint()).toJson(QJsonDocument::Compact).toBase64());
        const auto Restore = qScopeGuard([&] {
            if (Endpoint.isNull()) qunsetenv("HC_IMAGE_ARCHIVE_BROKER");
            else qputenv("HC_IMAGE_ARCHIVE_BROKER", Endpoint);
        });
        auto Book = OpenImageBook(SourcePath);
        QVERIFY2(Book.HasValue(), Book.HasValue() ? "" : Book.Failure().code_.c_str());
        QVERIFY(Book.Value()->archive_);
        ImageReadingView Reader;
        Reader.SetPrivate(true);
        Reader.resize(900, 600);
        Reader.Load(Book.Value());
        QCOMPARE(Reader.State()["mode"].toInt(), int(ImageReadingView::Comic));
        if (Webtoon) Reader.SetMode(ImageReadingView::Webtoon);
        Reader.SetFit(0);
        Reader.show();
        Reader.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&Reader));
        auto *Nav = Reader.findChild<ImageReadingNavigator *>();
        auto *Slider = Reader.findChild<QSlider *>("imageNavigatorProgress");
        auto *Preview = Reader.findChild<QWidget *>("imageNavigatorPreview");
        QVERIFY(Nav && Slider && Preview);
        QTRY_VERIFY(Slider->isVisible() && Slider->isEnabled());
        QTRY_COMPARE(Reader.CurrentImage().size(), Webtoon ? QSize(200, 3840) : QSize(80, 120));

        const auto PointAt = [Slider](int Value) {
            QStyleOptionSlider Option;
            Option.initFrom(Slider);
            Option.orientation = Qt::Horizontal;
            Option.minimum = Slider->minimum();
            Option.maximum = Slider->maximum();
            Option.sliderPosition = Slider->sliderPosition();
            const int HandleWidth = Slider->style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderHandle, Slider).width();
            const auto Groove = Slider->style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderGroove, Slider);
            const int X = QStyle::sliderPositionFromValue(Option.minimum, Option.maximum, Value, Groove.width() - HandleWidth);
            return QPoint(Groove.left() + (HandleWidth - 1) / 2 + X, Groove.center().y());
        };
        const auto MovePointer = [Slider](const QPoint &Position, Qt::MouseButtons Buttons = Qt::NoButton) {
            QMouseEvent Move(QEvent::MouseMove, Position, Slider->mapToGlobal(Position), Qt::NoButton, Buttons, Qt::NoModifier);
            QApplication::sendEvent(Slider, &Move);
        };
        const auto PreviewPixel = [Preview, Slider](const QPoint &Position) {
            const auto Image = Preview->grab().toImage();
            const int X = Preview->mapFromGlobal(Slider->mapToGlobal(Position)).x();
            return Image.pixelColor(qRound(X * Image.devicePixelRatio()), Image.height() / 3);
        };
        const auto Progress = [&] { return Webtoon ? Reader.verticalScrollBar()->value() : Reader.State()["page"].toInt(); };
        const auto Hover = PointAt(Webtoon ? Slider->maximum() * 45 / 100 : 5);
        QElapsedTimer Latency;
        Latency.start();
        MovePointer(Hover);
        QTRY_VERIFY(Preview->isVisible());
        QVERIFY(Reader.viewport()->rect().contains(Preview->geometry()));
        QCOMPARE(Preview->accessibleDescription(), Webtoon ? QStringLiteral("45%") : QStringLiteral("6"));
        while (Latency.elapsed() < 5000 && PreviewPixel(Hover) != QColor(Qt::green)) QTest::qWait(1);
        QCOMPARE(PreviewPixel(Hover), QColor(Qt::green));
        const auto HoverMs = Latency.elapsed();
        const auto CheckFollow = [&](Qt::MouseButtons Buttons) {
            const int Start = Preview->x();
            for (int Delta : {1, 4, 9, 3, -2, -8, -4, 0}) {
                const auto Point = Hover + QPoint(Delta, 0);
                MovePointer(Point, Buttons);
                QCOMPARE(Preview->x(), Start + Delta);
                QCOMPARE(PreviewPixel(Point), QColor(Qt::green));
                QCOMPARE(Progress(), 0);
            }
        };
        if (!Webtoon) CheckFollow(Qt::NoButton);
        QCOMPARE(Progress(), 0);

        QTest::mousePress(Slider, Qt::LeftButton, Qt::NoModifier, Hover);
        if (!Webtoon) CheckFollow(Qt::LeftButton);
        const auto Drag = PointAt(Webtoon ? Slider->maximum() * 68 / 100 : 7);
        Latency.restart();
        MovePointer(Drag, Qt::LeftButton);
        QVERIFY(Slider->isSliderDown() && Preview->isVisible());
        QVERIFY(Webtoon ? Preview->accessibleDescription().startsWith("68") : Preview->accessibleDescription() == "8");
        while (Latency.elapsed() < 5000 && PreviewPixel(Drag) != QColor(Qt::blue)) QTest::qWait(1);
        QCOMPARE(PreviewPixel(Drag), QColor(Qt::blue));
        qInfo() << "preview-ms hover" << HoverMs << "drag" << Latency.elapsed();
        MovePointer(Hover, Qt::LeftButton);
        QCOMPARE(PreviewPixel(Hover), QColor(Qt::green));
        MovePointer(Drag, Qt::LeftButton);
        QCOMPARE(PreviewPixel(Drag), QColor(Qt::blue));
        QCOMPARE(Progress(), 0);
        const int Commit = Slider->sliderPosition();
        const QPoint Outside(Drag.x(), -10);
        QTest::mouseRelease(Slider, Qt::LeftButton, Qt::NoModifier, Outside);
        QVERIFY(!Preview->isVisible());
        QCOMPARE(Progress(), Commit);

        for (int Value : {Slider->maximum(), 0, Slider->maximum() / 2, 0, Slider->maximum()}) {
            MovePointer(PointAt(Value));
            QVERIFY(Reader.viewport()->rect().contains(Preview->geometry()));
            QCOMPARE(Progress(), Commit);
        }
        QTRY_VERIFY(Preview->isVisible());
        QVERIFY(Reader.viewport()->rect().contains(Preview->geometry()));
        QVERIFY(Preview->geometry().bottom() < Nav->geometry().top());
        Reader.SetMode(ImageReadingView::Single);
        QVERIFY(!Preview->isVisible());
    }
    void readingNavigatorPaneControls()
    {
        const auto Private = qApp->property("privateReading"); qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); });
        QTemporaryDir Root; Fixture(Root.filePath("book"), 4);
        DocumentWorkspaceWidget W(Root.filePath("recovery")); W.resize(1000, 700); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        W.Handle({{"action", "open"}, {"path", Root.filePath("book")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto *Pane = W.findChild<DocumentViewPane *>(); QVERIFY(Pane);
        auto *Reader = Pane->findChild<ImageReadingView *>(); QVERIFY(Reader);
        auto *Nav = Reader->findChild<ImageReadingNavigator *>(); QVERIFY(Nav); QTRY_VERIFY(Nav->isVisible());
        Nav->findChild<QToolButton *>("imageNavigatorPin")->setChecked(true);
        Reader->SetRightToLeft(false);
        auto* Direction = Pane->findChild<QAction*>("readingDirectionButton");
        QVERIFY(Direction && Direction->icon().isNull());
        auto* DirectionButton = qobject_cast<QToolButton*>(Pane->PrimaryToolbar()->widgetForAction(Direction));
        QVERIFY(DirectionButton);
        QCOMPARE(DirectionButton->toolButtonStyle(), Qt::ToolButtonTextOnly);
        QCOMPARE(DirectionButton->text(), QStringLiteral("왼쪽→오른쪽"));
        std::unique_ptr<QMenu> Context(Reader->CreateContextMenu());
        auto *Toggle = Context->findChild<QAction *>("readingContext.rightToLeft");
        QVERIFY(Toggle);
        QCOMPARE(Toggle->text(), DirectionButton->text());
        Toggle->trigger();
        QVERIFY(Reader->State()["rtl"].toBool());
        QCOMPARE(DirectionButton->text(), QStringLiteral("왼쪽←오른쪽"));
        DirectionButton->click();
        QVERIFY(!Reader->State()["rtl"].toBool());
        QCOMPARE(DirectionButton->text(), QStringLiteral("왼쪽→오른쪽"));

        auto *Modes = Nav->findChild<QComboBox *>("imageNavigatorMode");
        Modes->setCurrentIndex(1); emit Modes->activated(1);
        QCOMPARE(Reader->State()["mode"].toInt(), int(ImageReadingView::Webtoon));
        QCOMPARE(Pane->findChild<QComboBox *>("imageReadingMode")->currentIndex(), 2);
        QMenu *FitMenu = nullptr;
        for (auto *Action : Pane->Contribution().viewActions_)
            if (Action->text() == QStringLiteral("맞춤")) FitMenu = Action->menu();
        QVERIFY(FitMenu);
        emit FitMenu->aboutToShow();
        const auto Fits = FitMenu->actions();
        QCOMPARE(Fits.size(), 3);
        QCOMPARE(Fits[0]->text(), QStringLiteral("창에 맞춤"));
        QCOMPARE(Fits[2]->text(), QStringLiteral("원본 크기"));
        QVERIFY(Fits[2]->isChecked());
        Fits[0]->trigger();
        QCOMPARE(Reader->State()["fit"].toInt(), 1);
        Modes->setCurrentIndex(0); emit Modes->activated(0);
        auto *Fit = Nav->findChild<QComboBox *>("imageNavigatorFit"); Fit->setCurrentIndex(3); emit Fit->activated(3);
        QCOMPARE(Reader->State()["fit"].toInt(), 3);
        QCOMPARE(Pane->findChild<QComboBox *>("imageReadingFit")->currentIndex(), 3);
        Modes->setCurrentIndex(1); emit Modes->activated(1);
        QCOMPARE(Reader->State()["fit"].toInt(), 1);
        Modes->setCurrentIndex(0); emit Modes->activated(0);
        QCOMPARE(Reader->State()["fit"].toInt(), 3);
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorZoomIn"), Qt::LeftButton);
        QVERIFY(Reader->State()["zoom"].toDouble() > 1);
        QCOMPARE(Nav->findChild<QToolButton *>("imageNavigatorMore")->menu(), Pane->findChild<QMenu *>("imageReadingOptions"));
        bool Selected = false;
        QTimer::singleShot(100, &W, [&] {
            auto *Popup = QApplication::activePopupWidget();
            auto *List = Popup ? Popup->findChild<QListWidget *>() : nullptr;
            if (List) { List->setCurrentRow(2); emit List->itemActivated(List->currentItem()); Selected = true; }
            else if (Popup) Popup->close();
        });
        QTest::mouseClick(Nav->findChild<QToolButton *>("imageNavigatorPages"), Qt::LeftButton);
        QVERIFY(Selected); QTRY_COMPARE(Reader->State()["page"].toInt(), 2);
    }
    void imageCanvasHasNoFilenameTooltip_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("image") << int(ImageReadingView::Single);
        QTest::newRow("comic") << int(ImageReadingView::Comic);
        QTest::newRow("webtoon") << int(ImageReadingView::Webtoon);
    }
    void imageCanvasHasNoFilenameTooltip()
    {
        QFETCH(int, Mode);
        QTemporaryDir Root;
        Fixture(Root.path());
        DocumentWorkspaceWidget W(Root.filePath("recovery"), true);
        W.resize(800, 600);
        W.show();
        const auto Opened = W.Handle({{"action", "open"}, {"path", Root.filePath("1.png")}});
        QVERIFY(!Opened.contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto* Pane = W.findChild<DocumentViewPane*>();
        QVERIFY(Pane);
        const auto Changed = Pane->Execute({{"action", "reading.mode"}, {"mode", Mode}});
        QVERIFY(!Changed.contains("error"));

        QWidget* Canvas = Pane->findChild<QImageView*>();
        if (Mode != ImageReadingView::Single) {
            auto* Reader = Pane->findChild<ImageReadingView*>();
            QVERIFY(Reader);
            QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["mode"].toInt(), Mode, 20000);
            Canvas = Reader->viewport();
        }
        QTRY_VERIFY(Canvas && Canvas->isVisible());
        const auto Center = Canvas->rect().center();
        QHelpEvent Hover(QEvent::ToolTip, Center, Canvas->mapToGlobal(Center));
        QApplication::sendEvent(Canvas, &Hover);
        QVERIFY2(!QToolTip::isVisible(), qPrintable(QToolTip::text()));

        test::DocumentTabs Tabs(&W);
        auto* Tab = Tabs.tabButton(Tabs.currentIndex());
        QVERIFY(Tab);
        QCOMPARE(Tab->toolTip(), QStringLiteral("1.png"));
    }
    void fullscreenComicWithIdleEpub()
    {
        if (!QFileInfo::exists(QCoreApplication::applicationDirPath() + "/HyperEpubWeb.exe"))
            QSKIP("Requires the packaged EPUB runtime");
        QTemporaryDir Root;
        const auto Book = epub::CreateBook({"Book", {}, "ko", "Chapter"});
        QVERIFY2(Book, qPrintable(Book.error_));
        QFile EpubFile(Root.filePath("book.epub"));
        QVERIFY(EpubFile.open(QIODevice::WriteOnly));
        QCOMPARE(EpubFile.write(Book.bytes_), Book.bytes_.size());
        EpubFile.close();
        const auto Path = Root.filePath("comic.zip");
        QZipWriter Zip(Path);
        Zip.addFile("1.png", Png(Qt::red));
        Zip.addFile("2.png", Png(Qt::blue));
        Zip.close();
        DocumentWorkspaceWidget Window(Root.filePath("recovery"), false);
        Window.show();
        Window.Handle({{"action", "open"}, {"path", EpubFile.fileName()}});
        QTRY_VERIFY_WITH_TIMEOUT(Window.findChild<EpubProcessView*>(), 15000);
        auto* Epub = Window.findChild<EpubProcessView*>();
        QTRY_VERIFY_WITH_TIMEOUT(Epub->ViewState()["readingStateLoaded"].toBool(), 60000);
        // On Windows VM runs, exercise the SMB path to the same temporary ZIP when available.
        const QString SharePath = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
        const bool Shared = Path.size() > 2 && Path[1] == ':' && QFileInfo::exists(SharePath);
        qInfo() << "Comic opened over SMB:" << Shared;
        Window.Handle({{"action", "open"}, {"path", Shared ? SharePath : Path}});
        const auto Rows = [&] { return Window.Snapshot()["documents"].toArray(); };
        QTRY_VERIFY_WITH_TIMEOUT(Rows().size() == 2 && !Rows().last().toObject()["loading"].toBool(), 20000);
        QVERIFY2(Window.findChild<ImageReadingView*>(), qPrintable(QString::fromUtf8(QJsonDocument(Rows().last().toObject()).toJson(QJsonDocument::Compact))));
        auto* Reader = Window.findChild<ImageReadingView*>();
        Reader->SetMode(ImageReadingView::Comic);
        Window.findChild<ImageFullscreen*>("imageFullscreen")->Toggle();
        QTRY_VERIFY(Window.isFullScreen() && Reader->isVisible() && !Epub->isVisible());
        QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["presentedPage"].toInt(-1), 0, 20000);
        const auto Replies = [Epub] { return Epub->ViewState()["metrics"].toObject()["snapshotReplies"].toInteger(); };
        // Let entry, focus and overlay transitions settle before observing idle polls.
        QTest::qWait(2500);
        QSignalSpy Changes(Epub, &EpubProcessView::ViewStateChanged);
        const auto Origin = Reader->viewport()->mapToGlobal(QPoint{});
        const auto Size = Reader->viewport()->size();
        const auto First = Replies();
        const auto Details = Epub->ViewState()["detailSnapshots"].toInt();
        QTRY_VERIFY_WITH_TIMEOUT(Replies() >= First + 8 && Epub->ViewState()["detailSnapshots"].toInt() >= Details + 2, 5000);
        QCOMPARE(Changes.count(), 0);
        QCOMPARE(Reader->viewport()->mapToGlobal(QPoint{}), Origin);
        QCOMPARE(Reader->viewport()->size(), Size);
    }
    void fullscreenKeepsWorkspaceChromeHidden_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::addColumn<bool>("ShowChrome");
        QTest::addColumn<QString>("Kind");
        QTest::newRow("viewer-image-show") << true << true << QStringLiteral("image");
        QTest::newRow("viewer-image-hide") << true << false << QStringLiteral("image");
        QTest::newRow("editor-image-show") << false << true << QStringLiteral("image");
        QTest::newRow("editor-image-hide") << false << false << QStringLiteral("image");
        QTest::newRow("viewer-comic") << true << true << QStringLiteral("comic");
        QTest::newRow("editor-comic") << false << true << QStringLiteral("comic");
        QTest::newRow("viewer-webtoon") << true << true << QStringLiteral("webtoon");
        QTest::newRow("editor-webtoon") << false << true << QStringLiteral("webtoon");
        QTest::newRow("viewer-pdf") << true << true << QStringLiteral("pdf");
        QTest::newRow("editor-pdf") << false << true << QStringLiteral("pdf");
    }
    void fullscreenKeepsWorkspaceChromeHidden()
    {
        QFETCH(bool, Hosted);
        QFETCH(bool, ShowChrome);
        QFETCH(QString, Kind);
        const auto Private = qApp->property("privateReading");
        qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); });
        QTemporaryDir Root;
        Fixture(Root.path(), 2);
        const auto Path = Root.filePath(Kind == "pdf" ? "sample.pdf" : "1.png");
        if (Kind == "pdf") {
            QPdfWriter Writer(Path);
            QPainter Paint(&Writer);
            QVERIFY(Paint.isActive());
            Paint.drawText(100, 100, QStringLiteral("Fullscreen PDF"));
        }
        DocumentWorkspaceWidget W(Root.filePath("recovery"), Hosted);
        W.resize(1000, 700); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        W.Handle({{"action", "open"}, {"path", Path}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto* Pane = W.findChild<DocumentViewPane*>();
        QVERIFY(Pane);
        auto* Pdf = Pane->findChild<QPDFView*>();
        auto* Thumbnails = Pdf ? Pdf->findChild<QListWidget*>("pdfThumbnails") : nullptr;
        if (Kind == "pdf") {
            QVERIFY(Pdf && Thumbnails);
            Pdf->setSidebarPosition(QPDFView::SidebarRight);
            QTRY_VERIFY(Thumbnails->isVisible());
        }
        if (Kind == "comic" || Kind == "webtoon") {
            auto* Common = W.findChild<QToolBar*>("mainToolbar");
            auto* Primary = Pane->PrimaryToolbar();
            QVERIFY(Common && Primary);
            QVERIFY(W.ApplyChromeSettings({{"schemaVersion", 1}, {"mainToolbarMode", "recommended"}, {"viewOverrides", QJsonObject{}}}));
            QTRY_VERIFY(Common->isVisible() && Primary->isVisible());
            const int Mode = Kind == "comic" ? ImageReadingView::Comic : ImageReadingView::Webtoon;
            QVERIFY(!Pane->Execute({{"action", "reading.mode"}, {"mode", Mode}}).contains("error"));
            auto* Reader = Pane->findChild<ImageReadingView*>();
            QVERIFY(Reader);
            QTRY_COMPARE(Reader->State()["mode"].toInt(), Mode);
            QTRY_COMPARE_WITH_TIMEOUT(Reader->State()["pageCount"].toInt(), 2, 20000);
            QTRY_VERIFY(Common->isHidden() && Primary->isHidden());
        }
        auto Settings = W.ChromeSettings();
        Settings["mainMenuMode"] = ShowChrome ? "show" : "hide";
        Settings["mainToolbarMode"] = ShowChrome ? "show" : "hide";
        Settings["viewOverrides"] = QJsonObject{};
        QVERIFY(W.ApplyChromeSettings(Settings));
        auto* Menu = W.findChild<QMenuBar*>("mainMenu");
        auto* Toolbar = W.findChild<QToolBar*>("mainToolbar");
        auto* Fullscreen = W.findChild<ImageFullscreen*>("imageFullscreen");
        QVERIFY(Menu && Toolbar && Fullscreen);
        test::DocumentTabs Tabs(&W);
        auto* Dock = Tabs.dock(Tabs.currentIndex());
        auto* Explorer = Tabs.tool("explorer");
        QVERIFY(Dock && Dock->dockArea() && Explorer);
        auto* TitleBar = Dock->dockArea()->findChild<QWidget*>("fmDockAreaTitleBar", Qt::FindDirectChildrenOnly);
        QWidget* LeftTools = Hosted ? Tabs.manager()->findChild<QWidget*>("fmDockSideBarLeft") : Explorer->dockArea();
        auto* BottomTools = Tabs.manager()->findChild<QWidget*>("fmDockSideBarBottom");
        auto* StatusRow = W.findChild<QWidget*>("documentStatusRow");
        QVERIFY(TitleBar && LeftTools && BottomTools && StatusRow);
        QTRY_VERIFY(TitleBar->isVisible() && LeftTools->isVisible() && StatusRow->isVisible());
        if (Kind == "image") {
            auto* Canvas = Pane->findChild<QImageView*>();
            QVERIFY(Canvas);
            QTest::keyClick(Canvas, Qt::Key_W);
            QCOMPARE(Canvas->fitMode(), QImageView::FitWidth);
            QTest::keyClick(Canvas, Qt::Key_S);
            QVERIFY(Pane->SlideshowRunning());
            QTest::keyClick(Canvas, Qt::Key_S);
            QVERIFY(!Pane->SlideshowRunning());
        }
        const bool BottomVisible = BottomTools->isVisible();
        if (Kind != "pdf") {
            QTest::keyClick(&W, Qt::Key_Return, Qt::AltModifier);
            QTRY_VERIFY(Fullscreen->Active());
            QTest::keyClick(&W, Qt::Key_Enter, Qt::AltModifier | Qt::KeypadModifier);
            QTRY_VERIFY(!Fullscreen->Active());
        }
        QTest::keyClick(&W, Qt::Key_F11);
        QTRY_VERIFY(Fullscreen->Active());
        QTRY_VERIFY(W.isFullScreen());
        QCOMPARE(W.size(), W.screen()->geometry().size());
        QVERIFY(Menu->isHidden());
        QVERIFY(Toolbar->isHidden());
        QVERIFY(!Pane->PrimaryToolbar()->isVisible());
        QVERIFY(TitleBar->isHidden());
        QVERIFY(LeftTools->isHidden());
        QVERIFY(BottomTools->isHidden());
        QTRY_VERIFY(Pane->width() >= W.width() - 12 && Pane->height() >= W.height() - 12);
        if (Kind == "pdf") {
            auto* Overlay = W.findChild<QWidget*>("imageFullscreenControls");
            QVERIFY(Overlay && Overlay->isHidden());
            QVERIFY(!Thumbnails->isVisible());
            auto* Canvas = Pdf->findChild<QWidget*>("canvasScrollArea");
            QVERIFY(Canvas);
            QTRY_VERIFY(Canvas->width() >= Pane->width() - 12);
            // An already configured thumbnail side stays selected during fullscreen.
            QCOMPARE(Pdf->sidebarPosition(), QPDFView::SidebarRight);
            QTest::keyClick(&W, Qt::Key_F11);
            QTRY_VERIFY(!Fullscreen->Active() && Thumbnails->isVisible());
            QTest::keyClick(&W, Qt::Key_F11);
            QTRY_VERIFY(Fullscreen->Active() && !Thumbnails->isVisible());
        }
        auto* LateTool = new fm::dock::DockWidget(QStringLiteral("test:fullscreen"), QStringLiteral("Tool"), Tabs.manager());
        LateTool->setWidget(new QLabel(QStringLiteral("Tool")));
        Tabs.manager()->addAutoHideDockWidget(fm::dock::SideBarLocation::Right, LateTool);
        auto* RightTools = Tabs.manager()->findChild<QWidget*>("fmDockSideBarRight");
        QVERIFY(RightTools && RightTools->isHidden());
        Tabs.manager()->expandAutoHide(LateTool);
        QTRY_VERIFY(!Tabs.manager()->expandedAutoHideDockWidget());
        W.Handle({{"action", "open"}, {"path", Root.filePath("2.png")}});
        QTRY_COMPARE(Tabs.count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(W.Snapshot()["documents"].toArray().last().toObject()["lifecycle"] == "ready", 20000);
        QVERIFY(Tabs.dock(Tabs.currentIndex()) != Dock);
        QVERIFY(TitleBar->isHidden());
        // Reapplying appearance must not expose normal controls over the overlay.
        QVERIFY(W.ApplyChromeSettings(Settings));
        QVERIFY(Menu->isHidden());
        QVERIFY(Toolbar->isHidden());
        if (auto* Chrome = W.findChild<QWidget*>("documentWindowChrome"))
            QVERIFY(Chrome->isHidden());
        QVERIFY(StatusRow->isHidden());
        QVERIFY(LeftTools->isHidden());
        QVERIFY(BottomTools->isHidden());
        QVERIFY(TitleBar->isHidden());
        QVERIFY(Tabs.dock(Tabs.currentIndex())->isVisible());
        const auto Artifacts = qEnvironmentVariable("HC_IMAGE_TEST_ARTIFACTS");
        if (!Artifacts.isEmpty())
            QVERIFY(W.grab().save(Artifacts + "/fullscreen-" + QTest::currentDataTag() + ".png"));
        QTest::keyClick(&W, Qt::Key_F11);
        QTRY_VERIFY(!Fullscreen->Active());
        QCOMPARE(Menu->isVisible(), ShowChrome);
        // One toolbar row: with a document the common actions ride on the view's toolbar.
        auto* Row = static_cast<DocumentViewPane*>(Tabs.currentWidget())->PrimaryToolbar();
        QCOMPARE(Toolbar->isVisible() || (Row && Row->isVisible()), ShowChrome);
        QVERIFY(StatusRow->isVisible());
        QVERIFY(TitleBar->isVisible());
        QVERIFY(LeftTools->isVisible());
        QCOMPARE(BottomTools->isVisible(), BottomVisible);
        QVERIFY(RightTools->isVisible());
        if (Pdf) {
            Tabs.setCurrentIndex(Tabs.docks().indexOf(Dock));
            QTRY_VERIFY(Thumbnails->isVisible());
            QCOMPARE(Pdf->sidebarPosition(), QPDFView::SidebarRight);
        }
    }
    void fullscreenReadingControlsCapture_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("comic") << 1;
        QTest::newRow("webtoon") << 2;
    }
    // The overlay controls of comic and webtoon full screen: the top capsule and the bottom navigator.
    // With HC_IMAGE_TEST_ARTIFACTS set, the revealed overlay is saved for the chrome review.
    void fullscreenReadingControlsCapture()
    {
        QFETCH(int, Mode);
        const auto Private = qApp->property("privateReading");
        qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); });
        QTemporaryDir Root;
        QVERIFY(QDir().mkpath(Root.filePath("sample-comic")));
        for (int I = 1; I <= 12; ++I)
        {
            QImage Page(900, 1300, QImage::Format_RGB32);
            Page.fill(QColor::fromHsv(I * 29 % 360, 36, 246));
            QPainter Paint(&Page);
            Paint.setPen(QPen(QColor(45, 45, 45), 6));
            for (int Row = 0; Row < 3; ++Row) Paint.drawRect(40, 40 + Row * 410, 820, 380);
            QFont Font = Paint.font(); Font.setPixelSize(160); Font.setBold(true); Paint.setFont(Font);
            Paint.drawText(Page.rect(), Qt::AlignCenter, QString::number(I));
            Paint.end();
            QVERIFY(Page.save(Root.filePath(QString("sample-comic/%1.png").arg(I, 3, 10, QChar('0')))));
        }
        DocumentWorkspaceWidget W(Root.filePath("recovery"));
        W.resize(1200, 800); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        W.Handle({{"action", "open"}, {"path", Root.filePath("sample-comic")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto *Pane = W.findChild<DocumentViewPane *>(); QVERIFY(Pane);
        QVERIFY(!Pane->Execute({{"action", "reading.mode"}, {"mode", Mode}}).contains("error"));
        auto *Reader = W.findChild<ImageReadingView *>(); QVERIFY(Reader);
        QTRY_VERIFY_WITH_TIMEOUT(!Reader->CurrentImage().isNull(), 20000);
        auto *Fullscreen = W.findChild<ImageFullscreen *>("imageFullscreen"); QVERIFY(Fullscreen);
        QTest::keyClick(&W, Qt::Key_F11);
        QTRY_VERIFY(Fullscreen->Active());
        auto *Top = W.findChild<QWidget *>("imageFullscreenControls"); QVERIFY(Top);
        auto *PinTop = W.findChild<QAction *>("fullscreenPinTop"); auto *PinBottom = W.findChild<QAction *>("fullscreenPinBottom");
        QVERIFY(PinTop && PinBottom);
        QCOMPARE(PinBottom->text(), QStringLiteral("탐색 막대 고정"));
        auto *Nav = Reader->findChild<ImageReadingNavigator *>(); QVERIFY(Nav);
        auto *NavPin = Nav->findChild<QToolButton *>("imageNavigatorPin"); QVERIFY(NavPin);
        PinTop->setChecked(true); PinBottom->setChecked(true);
        // 탐색 막대 고정 pins the bottom navigator; the old status line stays hidden while reading.
        QVERIFY(NavPin->isChecked());
        QTRY_VERIFY(Top->isVisible());
        QTRY_VERIFY(Nav->isVisible());
        QVERIFY(!W.findChild<QWidget *>("imageFullscreenStatus")->isVisible());
        QVERIFY(!Fullscreen->State()["status"].toBool());
        QVERIFY(Fullscreen->State()["navigator"].toBool());
        // One capsule centred at the top edge: book · image name | reading tools | ⋯ | 전체 화면 해제.
        QTRY_VERIFY(qAbs(Top->geometry().center().x() - W.width() / 2) <= 1);
        QVERIFY(Top->geometry().top() >= 0 && Top->geometry().top() < 24);
        QVERIFY(Top->geometry().bottom() < Nav->mapTo(&W, QPoint(0, 0)).y());
        const QStringList Tools = Mode == 1
            ? QStringList{"readingPageList", "readingSpreadButton", "readingDirectionButton", "imageUpscaleButton", "imageQualityButton", "readingWatermarkButton", "readingBookmarkButton"}
            : QStringList{"readingPageList", "readingGapButton", "imageUpscaleButton", "imageQualityButton", "readingWatermarkButton", "readingBookmarkButton"};
        QTRY_COMPARE(Fullscreen->State()["tools"].toVariant().toStringList(), Tools);
        const auto Buttons = Top->findChildren<QToolButton *>();
        for (const auto &Name : Tools) {
            auto *Action = Pane->findChild<QAction *>(Name); QVERIFY2(Action, qPrintable(Name));
            // The capsule shares the pane's action, so text, check state and menu follow the window toolbar.
            QTRY_VERIFY2(std::any_of(Buttons.begin(), Buttons.end(), [Action](QToolButton *B) { return B->defaultAction() == Action && B->isVisible(); }),
                         qPrintable(Name));
        }
        if (Mode == 1) QVERIFY(Pane->findChild<QAction *>("readingSpreadButton")->isChecked());
        auto *Book = Top->findChild<QLabel *>("imageFullscreenBook"); QVERIFY(Book);
        QVERIFY(Book->isVisible()); QCOMPARE(Book->text(), QStringLiteral("sample-comic"));
        QVERIFY(!Top->findChild<QLabel *>("imageFullscreenItem")->text().isEmpty());
        QVERIFY(Book->toolTip().contains(QDir::toNativeSeparators(Root.filePath("sample-comic"))));
        // Previous / next belong to the navigator only.
        QVERIFY(Top->findChild<QToolButton *>("fullscreenPrevious")->isHidden());
        QVERIFY(Top->findChild<QToolButton *>("fullscreenNext")->isHidden());
        for (auto *Button : Buttons)
            if (Button->isVisible())
                QVERIFY2(Button->text() != QStringLiteral("이전") && Button->text() != QStringLiteral("다음"), qPrintable(Button->objectName()));
        auto *Exit = Top->findChild<QToolButton *>("fullscreenExit"); QVERIFY(Exit && Exit->isVisible());
        QCOMPARE(Exit->text(), QStringLiteral("전체 화면 해제"));
        auto *More = Top->findChild<QToolButton *>("fullscreenMore"); QVERIFY(More && More->isVisible() && More->menu());
        QStringList Display;
        for (auto *Action : More->menu()->actions()) if (Action->isCheckable()) Display << Action->objectName();
        QCOMPARE(Display, (QStringList{"fullscreenPinTop", "fullscreenPinBottom", "fullscreenCursor", "fullscreenRemember"}));
        // Unpinning the navigator from its own button clears 탐색 막대 고정 as well.
        NavPin->setChecked(false);
        QVERIFY(!PinBottom->isChecked());
        PinBottom->setChecked(true);
        QTest::qWait(400);
        const auto Artifacts = qEnvironmentVariable("HC_IMAGE_TEST_ARTIFACTS");
        if (!Artifacts.isEmpty())
            QVERIFY(W.grab().save(Artifacts + "/fullscreen-reading-" + QTest::currentDataTag() + ".png"));
        PinTop->setChecked(false); PinBottom->setChecked(false);
        QVERIFY(!NavPin->isChecked());
        QTest::keyClick(&W, Qt::Key_F11);
        QTRY_VERIFY(!Fullscreen->Active());
    }
    void fullscreenAutoHideAndEdgeReveal_data()
    {
        QTest::addColumn<bool>("Reading");
        QTest::newRow("image") << false;
        QTest::newRow("reading") << true;
    }
    // The capsule and the navigator appear from the screen edge together and leave together when idle.
    void fullscreenAutoHideAndEdgeReveal()
    {
        QFETCH(bool, Reading);
        const auto Private=qApp->property("privateReading");qApp->setProperty("privateReading",true);
        const auto RestorePrivate=qScopeGuard([&]{qApp->setProperty("privateReading",Private);});
        QTemporaryDir Root;Fixture(Root.path(),6);
        QWidget W;W.setFocusPolicy(Qt::StrongFocus);W.resize(900,600);
        ImageReadingView* Reader=nullptr;
        if(Reading){
            auto Book=OpenImageBook(Root.path());QVERIFY(Book.HasValue());
            auto* Layout=new QVBoxLayout(&W);Layout->setContentsMargins(0,0,0,0);
            Reader=new ImageReadingView(&W);Layout->addWidget(Reader);Reader->SetPrivate(true);
            Reader->Load(Book.Value(),Picture());Reader->SetMode(ImageReadingView::Comic);
        }
        QWidget Child(&W);
        Child.resize(1, 1);
        W.show();
        W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        const auto Cursor = QCursor::pos();
        QCursor::setPos(W.mapToGlobal(W.rect().center()));
        ImageFullscreen F(&W, [Reader] { return Reader; });
        const auto Cleanup = qScopeGuard([&] { F.Leave(); QCursor::setPos(Cursor); });
        F.Enter();
        W.setFocus();
        if (auto* Nav = Reader ? Reader->findChild<ImageReadingNavigator*>() : nullptr)
            Nav->SetPinned(false);
        QTRY_VERIFY(F.State()["toolbar"].toBool() && (!Reading || F.State()["navigator"].toBool()));
        QTest::qWait(100);
        QVERIFY(Child.isVisible());
        // Fullscreen layouts may hide a child after entry. The bars must still time out without mouse input.
        Child.hide();
        QTRY_VERIFY_WITH_TIMEOUT(!F.State()["toolbar"].toBool() && !F.State()["status"].toBool() &&
                                 !F.State()["navigator"].toBool(), 6000);
        QVERIFY(F.State()["cursorHidden"].toBool());
        const auto MoveAtTopEdge = [&W](int X) {
            const QPoint Local(X, 1);
            QMouseEvent Edge(QEvent::MouseMove, Local, W.mapToGlobal(Local), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&W, &Edge);
        };
        MoveAtTopEdge(W.width() / 2);
        QTRY_VERIFY_WITH_TIMEOUT(F.State()["toolbar"].toBool(),1000);QVERIFY(!F.State()["cursorHidden"].toBool());
        if(Reading){
            // Reading: the navigator comes with the capsule and the status line stays away.
            QTRY_VERIFY_WITH_TIMEOUT(F.State()["navigator"].toBool(),1000);QVERIFY(!F.State()["status"].toBool());
            auto* Top=W.findChild<QWidget*>("imageFullscreenControls");QVERIFY(Top);
            QVERIFY(qAbs(Top->geometry().center().x()-W.width()/2)<=1);
            QTRY_VERIFY_WITH_TIMEOUT(!F.State()["toolbar"].toBool()&&!F.State()["navigator"].toBool(),6000);
            MoveAtTopEdge(W.width() / 2 + 10);
            QTRY_VERIFY_WITH_TIMEOUT(F.State()["toolbar"].toBool() && F.State()["navigator"].toBool(), 1000);
        }
        auto* Pin=W.findChild<QAction*>("fullscreenPinTop");QVERIFY(Pin);Pin->setChecked(true);W.setFocus();
        F.Leave();QCursor::setPos(Cursor);QVERIFY(!F.Active());QVERIFY(W.cursor().shape()!=Qt::BlankCursor);
    }
    void comicFileCommands()
    {
        QTemporaryDir Root; Fixture(Root.filePath("book"), 4);
        DocumentWorkspaceWidget W(Root.filePath("recovery"));
        W.resize(1000, 700); W.show(); W.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&W));
        W.Handle({{"action", "open"}, {"path", Root.filePath("book")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        auto *Reader = W.findChild<ImageReadingView *>(); QVERIFY(Reader);
        Reader->SetMode(ImageReadingView::Comic);
        Reader->setFocus();
        QTest::keyClick(Reader, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(W.findChild<QDialog *>("newDocumentChooser"));
        W.findChild<QDialog *>("newDocumentChooser")->reject();

        std::unique_ptr<QMenu> Menu(Reader->CreateContextMenu());
        QCOMPARE(Menu->actions().first()->objectName(), QStringLiteral("readingContext.open"));
        Menu->actions().first()->trigger();
        QTRY_VERIFY(W.findChild<QFileDialog *>());
        W.findChild<QFileDialog *>()->reject();
    }
    void readingContextMenu_data()
    {
        QTest::addColumn<bool>("Webtoon");
        QTest::newRow("comic") << false;
        QTest::newRow("webtoon") << true;
    }
    // Reading view right-click (prototype MODES.comic / MODES.webtoon ctx) replaces the old 2-item action menu.
    void readingContextMenu()
    {
        QFETCH(bool, Webtoon);
        const auto Private = qApp->property("privateReading"); qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([&] { qApp->setProperty("privateReading", Private); });
        QTemporaryDir Root; Fixture(Root.path(), 4);
        auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.SetPrivate(true); View.resize(700, 500);
        View.Load(Book.Value(), Picture()); View.SetCover(false); View.SetAutomaticNext(false);
        View.SetMode(Webtoon ? ImageReadingView::Webtoon : ImageReadingView::Comic);
        View.show(); View.activateWindow(); QVERIFY(QTest::qWaitForWindowExposed(&View));
        QCOMPARE(View.contextMenuPolicy(), Qt::DefaultContextMenu);
        QVERIFY(View.actions().isEmpty());
        const auto Items = [](QMenu *Of) {
            QStringList Texts;
            for (auto *Action : Of->actions()) Texts << (Action->isSeparator() ? QStringLiteral("|") : Action->text().section(QLatin1Char('\t'), 0, 0));
            return Texts;
        };
        const auto Key = [](QMenu *Of, const char *Name) {
            auto *Action = Of->findChild<QAction *>(QString::fromLatin1(Name)); return Action ? Action->text().section(QLatin1Char('\t'), 1) : QString("missing");
        };
        const auto Native = [](const char *Portable) { return QKeySequence(QString::fromLatin1(Portable), QKeySequence::PortableText).toString(QKeySequence::NativeText); };
        const auto Expected = [&] { return Webtoon
            ? QStringList{QStringLiteral("다음 화면"), QStringLiteral("이전 화면"), "|", QStringLiteral("이미지로 이동…"), "|",
                          QStringLiteral("맞춤"), QStringLiteral("이미지 간격"), "|", QStringLiteral("책갈피 저장"), QStringLiteral("책갈피로 이동…"), "|",
                          QStringLiteral("이 이미지 다시 읽기"), QStringLiteral("보기 품질"), QStringLiteral("AI 업스케일"), QStringLiteral("화질 보정"), QStringLiteral("변환해서 저장…"), QStringLiteral("워터마크 보정"), QStringLiteral("전체 화면")}
            : QStringList{QStringLiteral("열기…"), "|", QStringLiteral("다음 쪽"), QStringLiteral("이전 쪽"), "|", QStringLiteral("쪽으로 이동…"), QStringLiteral("페이지 목록…"), "|",
                          QStringLiteral("두 쪽 보기"), View.State()["rtl"].toBool() ? QStringLiteral("왼쪽←오른쪽") : QStringLiteral("왼쪽→오른쪽"), QStringLiteral("맞춤"), "|",
                          QStringLiteral("책갈피 저장"), QStringLiteral("책갈피로 이동…"), "|",
                          QStringLiteral("이 쪽 다시 읽기"), QStringLiteral("보기 품질"), QStringLiteral("AI 업스케일"), QStringLiteral("화질 보정"), QStringLiteral("변환해서 저장…"), QStringLiteral("워터마크 보정"), QStringLiteral("전체 화면")}; };
        std::unique_ptr<QMenu> Menu(View.CreateContextMenu());
        QCOMPARE(Items(Menu.get()), Expected());
        QCOMPARE(Key(Menu.get(), "readingContext.next"), Native("Space"));
        QCOMPARE(Key(Menu.get(), "readingContext.previous"), Native(Webtoon ? "Shift+Space" : "Backspace"));
        QCOMPARE(Key(Menu.get(), "readingContext.goTo"), Native("Ctrl+G"));
        QCOMPARE(Key(Menu.get(), "readingContext.bookmark"), Native("Ctrl+D"));
        QCOMPARE(Key(Menu.get(), "readingContext.fullscreen"),
                 QKeySequence::listToString({QKeySequence("F11"), QKeySequence("Alt+Enter")}, QKeySequence::NativeText));
        QVERIFY(Menu->actions().contains(View.findChild<QAction *>("image.retryPage")));
        QVERIFY(!Menu->findChild<QAction *>("readingContext.openBookmark")->isEnabled());
        const auto Sub = [&Items](QMenu *Of, const char *Name) {
            auto *Action = Of->findChild<QAction *>(QString::fromLatin1(Name)); return Action && Action->menu() ? Items(Action->menu()) : QStringList{"missing"};
        };
        const QStringList Fits = Webtoon ? QStringList{QStringLiteral("창에 맞춤"), QStringLiteral("너비 맞춤"), QStringLiteral("원본 크기")}
                                         : QStringList{QStringLiteral("창에 맞춤"), QStringLiteral("너비 맞춤"), QStringLiteral("높이 맞춤"), QStringLiteral("원본 크기")};
        const QStringList Corrections{QStringLiteral("화질 패널 열기"), QStringLiteral("보정 모음"), "|", QStringLiteral("회색조"), QStringLiteral("색 반전"), "|", QStringLiteral("모두 처음 값으로")};
        QCOMPARE(Sub(Menu.get(), "readingContext.fit"), Fits);
        QCOMPARE(Sub(Menu.get(), "imageQuality.adjust"), Corrections);
        if (Webtoon) {
            QCOMPARE(Sub(Menu.get(), "readingContext.gap"), (QStringList{"0 px", "8 px", "16 px"}));
            QVERIFY(Menu->findChild<QAction *>("readingContext.fitOriginal")->isChecked());
            Menu->findChild<QAction *>("readingContext.gap16")->trigger();
            QCOMPARE(View.State()["gap"].toInt(), 16);
        } else {
            QVERIFY(Menu->findChild<QAction *>("readingContext.spread")->isChecked());
            QVERIFY(!Menu->findChild<QAction *>("readingContext.rightToLeft")->isCheckable());
            const bool Rtl = View.State()["rtl"].toBool();
            Menu->findChild<QAction *>("readingContext.rightToLeft")->trigger();
            QCOMPARE(View.State()["rtl"].toBool(), !Rtl);
            Menu->findChild<QAction *>("readingContext.fitHeight")->trigger();
            QCOMPARE(View.State()["fit"].toInt(), 3);
            Menu->findChild<QAction *>("readingContext.fitOriginal")->trigger();
            QCOMPARE(View.State()["fit"].toInt(), 0);
        }
        Menu->findChild<QAction *>("imageAdjust.grayscale")->trigger();
        QVERIFY(View.Adjustment().grayscale_);
        // Host requests run after the menu has closed.
        QSignalSpy GoTo(&View, &ImageReadingView::GoToRequested), Full(&View, &ImageReadingView::FullscreenRequested);
        Menu->findChild<QAction *>("readingContext.goTo")->trigger();
        Menu->findChild<QAction *>("readingContext.fullscreen")->trigger();
        QCOMPARE(GoTo.size(), 0);
        QTRY_COMPARE(GoTo.size(), 1); QTRY_COMPARE(Full.size(), 1);
        Menu->findChild<QAction *>("readingContext.bookmark")->trigger();
        QVERIFY(!View.State()["bookmark"].toObject().isEmpty());
        std::unique_ptr<QMenu> Again(View.CreateContextMenu());
        QVERIFY(Again->findChild<QAction *>("readingContext.openBookmark")->isEnabled());
        Again->findChild<QAction *>("readingContext.next")->trigger();
        if (Webtoon) QTRY_VERIFY(View.verticalScrollBar()->value() > 0);
        else QTRY_VERIFY(View.State()["page"].toInt() > 0);
        // A real right-click opens the same menu (never the window's action list).
        QContextMenuEvent Event(QContextMenuEvent::Mouse, QPoint(40, 40), View.viewport()->mapToGlobal(QPoint(40, 40)));
        QCoreApplication::sendEvent(View.viewport(), &Event);
        auto *Popup = qobject_cast<QMenu *>(QApplication::activePopupWidget()); QVERIFY(Popup);
        QCOMPARE(Popup->objectName(), QStringLiteral("imageReadingContextMenu"));
        QCOMPARE(Items(Popup), Expected());
        Popup->close();
        QTRY_VERIFY(!QApplication::activePopupWidget());
    }
    void fullscreenRoundTripAndCursor()
    {
        QWidget W;
        W.resize(600, 400);
        W.show();
        ImageFullscreen F(&W);
        F.Enter();
        QVERIFY(F.Active());
        QVERIFY(W.isFullScreen());
        F.Leave();
        QVERIFY(!F.Active());
        QVERIFY(!W.isFullScreen());
        QVERIFY(W.cursor().shape() != Qt::BlankCursor);
        QCOMPARE(W.size(), QSize(600, 400));
    }
    void imageJobsAreReclaimedByTheHostedEventPump()
    {
        QImageView View;View.resize(800,600);View.show();
        const auto Source=Picture(Qt::blue,QSize(1200,800));View.LoadContent(Source,"pump.png",false);
        for(int I=0;I<8;++I)View.setZoomLevel(50+I*5);
        QElapsedTimer Deadline;Deadline.start();
        while(Deadline.elapsed()<10000&&(View.IsRendering()||!View.findChildren<QFutureWatcherBase*>().isEmpty()))
            QCoreApplication::processEvents(QEventLoop::AllEvents,5);
        QVERIFY(!View.IsRendering());QVERIFY(View.findChildren<QFutureWatcherBase*>().isEmpty());QCOMPARE(View.Content(),Source);
    }
    void imagePoolHasViewLifetimeInsteadOfDllStaticLifetime()
    {
        std::weak_ptr<QThreadPool> Weak;
        {
            QImageView First,Second;First.resize(800,600);First.show();
            {const auto Pool=ImageWorkerPool();Weak=Pool;QVERIFY(Pool->maxThreadCount()<=4);}
            First.LoadContent(Picture(Qt::blue,QSize(1200,800)),"pool.png",false);
            QTRY_VERIFY_WITH_TIMEOUT(!First.IsRendering(),10000);
            QVERIFY(!Weak.expired());
        }
        QVERIFY(Weak.expired());
    }
    void autoFilterUsesUniformScalingDespitePixelRounding()
    {
        const auto Rounded=QTransform::fromScale(1000./1920,667./1280);
        QCOMPARE(ImageFilterRegistry::Resolve("auto",Rounded,QSize(1920,1280)).id_,QString("lanczos3"));
        QCOMPARE(ImageFilterRegistry::Resolve("auto",QTransform::fromScale(.4,.7),QSize(1920,1280)).id_,QString("ewaRobidoux"));
        QTransform Rotated;Rotated.rotate(15);Rotated.scale(.5,.5);
        QCOMPARE(ImageFilterRegistry::Resolve("auto",Rotated,QSize(1920,1280)).id_,QString("ewaRobidoux"));
        QCOMPARE(ImageFilterRegistry::Resolve("ewaRobidouxSharp",Rounded,QSize(1920,1280)).id_,QString("ewaRobidouxSharp"));
    }
    void navigationInputWaitsForAsynchronousCatalog()
    {
        QTemporaryDir Root;Fixture(Root.path(),3);QImageView View;View.resize(800,600);View.LoadContent(Picture(),Root.filePath("2.png"),false);View.show();
        QSignalSpy Open(&View,&QBaseView::OpenRequested);View.SetNavigationSource(Root.filePath("2.png"));
        View.nextImage();QTRY_COMPARE_WITH_TIMEOUT(Open.size(),1,15000);QCOMPARE(Open.first().at(0).toString(),Root.filePath("3.png"));
    }
    void folderListIsReusedUntilTheFolderChanges()
    {
        QTemporaryDir Root;Fixture(Root.path(),3);
        const auto Age=[&] {
            const auto Handle=CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(Root.path()).utf16()),FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            SYSTEMTIME Old{2026,1,0,2,3,4,5,0};FILETIME Time{};SystemTimeToFileTime(&Old,&Time);
            const bool Set=SetFileTime(Handle,nullptr,nullptr,&Time);CloseHandle(Handle);return Set;
        };
        const auto Count=[&](const QString& Name) {
            QImageView View;QSignalSpy Changed(&View,&QImageView::viewStateChanged);
            View.LoadContent(Picture(),Root.filePath(Name),false);Changed.clear();
            View.SetNavigationSource(Root.filePath(Name));
            [&]{QTRY_VERIFY_WITH_TIMEOUT(View.imageCountInDirectory()>0,15000);}();
            return View.imageCountInDirectory();
        };
        if(QStorageInfo(Root.path()).fileSystemType()!="NTFS")QSKIP("Folder times are kept on NTFS");
        QVERIFY(Age());QCOMPARE(Count("1.png"),3);
        // The time still names the listed state, so the list is not read again.
        QVERIFY(Picture().save(Root.filePath("4.png")));QVERIFY(Age());
        QTest::qWait(2100);QCOMPARE(Count("1.png"),3);
        QVERIFY(Picture().save(Root.filePath("5.png")));
        QTest::qWait(2100);QCOMPARE(Count("1.png"),5);
        QVERIFY(QFile::remove(Root.filePath("5.png")));
        QTest::qWait(2100);QCOMPARE(Count("1.png"),4);
    }
    void movingOneWayPreparesTheNextTwoImages()
    {
        QTemporaryDir Root;Fixture(Root.path(),9);ImageDecodeCache::Clear();
        const auto Show=[&](QImageView& View,const QString& Name) {
            View.LoadContent(Picture(),Root.filePath(Name),false);View.SetNavigationSource(Root.filePath(Name));
        };
        const auto Ready=[&](const QString& Name){return ImageDecodeCache::Find(Root.filePath(Name)).has_value();};
        QImageView First;Show(First,"4.png");
        QTRY_VERIFY_WITH_TIMEOUT(Ready("5.png")&&Ready("3.png"),15000);QVERIFY(!Ready("6.png"));
        QImageView Second;Show(Second,"5.png");
        QTRY_VERIFY_WITH_TIMEOUT(Ready("6.png")&&Ready("7.png"),15000);
        ImageDecodeCache::Clear();
        QImageView Third;Show(Third,"4.png");
        QTRY_VERIFY_WITH_TIMEOUT(Ready("3.png")&&Ready("2.png"),15000);QVERIFY(!Ready("5.png"));
        ImageDecodeCache::Clear();
    }
    void decodedCacheRejectsChangedAndReplacedFiles()
    {
        QTemporaryDir Root;const auto Path=Root.filePath("cache.bmp");
        ImageDecodeCache::Clear();QVERIFY(Picture(Qt::red).save(Path));
        const auto A=ReadDocumentFile(Path);QVERIFY(A.HasValue());QVERIFY(ImageDecodeCache::Find(Path).has_value());
        ImageDecodeCache::Remember(Path,{A.Value().bytes_,A.Value().hash_,{},A.Value().image_});
        QVERIFY(!ImageDecodeCache::Find(Path).has_value());
        QCOMPARE(ReadDocumentFile(Path).Value().hash_,A.Value().hash_);QVERIFY(ImageDecodeCache::Find(Path).has_value());
        QFile File(Path);QVERIFY(File.open(QIODevice::ReadOnly));const auto Time=File.fileTime(QFileDevice::FileModificationTime);const auto Size=File.size();File.close();
        QVERIFY(Picture(Qt::blue).save(Path));QVERIFY(File.open(QIODevice::ReadWrite));QCOMPARE(File.size(),Size);
        QVERIFY(File.setFileTime(Time,QFileDevice::FileModificationTime));File.close();
        QVERIFY(!ImageDecodeCache::Find(Path).has_value());
        const auto B=ReadDocumentFile(Path);QVERIFY(B.HasValue());QCOMPARE(B.Value().image_.pixelColor(1,1),QColor(Qt::blue));QVERIFY(A.Value().hash_!=B.Value().hash_);
        QVERIFY(QFile::remove(Path));QVERIFY(Picture(Qt::green).save(Path));
        QVERIFY(!ImageDecodeCache::Find(Path).has_value());
        QCOMPARE(ReadDocumentFile(Path).Value().image_.pixelColor(1,1),QColor(Qt::green));
        QVERIFY(ImageDecodeCache::CostKiB()<=256*1024);ImageDecodeCache::Clear();
    }
    void redirectedMetadataRevisionRetainsSizeAndModificationChecks()
    {
        BY_HANDLE_FILE_INFORMATION First{};First.dwFileAttributes=FILE_ATTRIBUTE_NORMAL;First.dwVolumeSerialNumber=7;
        First.nFileIndexLow=1;First.nFileSizeLow=100;First.ftLastWriteTime.dwLowDateTime=12345;
        auto Second=First;Second.nFileIndexLow=2;
        const auto Strong=hc::storage::native::HandleRevision(First);
        QVERIFY(Strong!=hc::storage::native::HandleRevision(Second));
        const auto Metadata=hc::storage::native::MetadataRevision(Strong);
        QVERIFY(hc::storage::native::MatchesRevision(Metadata,Second));
        ++Second.nFileSizeLow;QVERIFY(!hc::storage::native::MatchesRevision(Metadata,Second));
        Second=First;++Second.ftLastWriteTime.dwLowDateTime;QVERIFY(!hc::storage::native::MatchesRevision(Metadata,Second));
    }
    void asynchronousPreviewPreservesOriginalAndPaints()
    {
        QImageView View;View.resize(960,720);View.show();
        QImage Source(2400,1600,QImage::Format_RGBA8888);Source.fill(QColor(30,100,170,127));Source.setColorSpace(QColorSpace::DisplayP3);
        QSignalSpy Paints(&View,&QImageView::imagePresented);int Ticks=0;QTimer Timer;connect(&Timer,&QTimer::timeout,this,[&]{++Ticks;});Timer.start(1);
        View.LoadContent(Source,"test-large.png",false);View.SetDisplayFilter("spline36");
        QTRY_VERIFY_WITH_TIMEOUT(!Paints.isEmpty(),15000);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),15000);
        QVERIFY(Ticks>0);QCOMPARE(View.Content(),Source);QVERIFY(View.RenderError().isEmpty());
        View.setZoomLevel(160);View.setZoomLevel(50);View.SetDisplayFilter("lanczos3");
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),15000);QCOMPARE(View.Content(),Source);
    }
    void cmykAndGrayImagesUseRgbDisplayWithoutChangingOriginal()
    {
        const auto Cmyk=Picture(QColor(35,100,180),QSize(240,160)).convertToFormat(QImage::Format_CMYK8888);
        const auto Rgb=Cmyk.convertToFormat(QImage::Format_RGBA8888);
        for(const auto& Filter:QStringList{"lanczos3","ewaRobidouxSharp"}){
            ImageRenderRequest Request{Cmyk,QSize(120,80),QTransform::fromScale(.5,.5),Filter};
            const auto Actual=ResampleImage(Request);Request.source_=Rgb;const auto Expected=ResampleImage(Request);
            QVERIFY2(Actual.error_.isEmpty(),qPrintable(Actual.error_));QCOMPARE(Actual.image_,Expected.image_);
        }
        QImage Gray(240,160,QImage::Format_Grayscale16);Gray.fill(QColor(100,100,100));
        Gray.setColorSpace(QColorSpace(QPointF(.3127,.3290),QColorSpace::TransferFunction::Gamma,2.2f));
        QVERIFY(Gray.colorSpace().isValid());QCOMPARE(Gray.colorSpace().colorModel(),QColorSpace::ColorModel::Gray);
        ImageRenderRequest Request{Gray,QSize(120,80),QTransform::fromScale(.5,.5),"spline36"};Request.targetColor_=QColorSpace::SRgb;
        const auto Rendered=ResampleImage(Request);QVERIFY2(Rendered.error_.isEmpty(),qPrintable(Rendered.error_));
        const auto Pixel=Rendered.image_.pixelColor(10,10);QVERIFY(std::abs(Pixel.red()-Pixel.green())<=1);QVERIFY(std::abs(Pixel.red()-Pixel.blue())<=1);
        const auto ExpectedGray=Gray.convertedToColorSpace(QColorSpace::SRgb,QImage::Format_RGBA8888).pixelColor(10,10);
        QVERIFY(std::abs(Pixel.red()-ExpectedGray.red())<=1);
        QImageView View;View.resize(800,600);View.show();QSignalSpy Paints(&View,&QImageView::imagePresented);
        View.LoadContent(Cmyk,"cmyk.jpg",false);View.SetDisplayFilter("spline36");
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsRendering(),10000);QVERIFY2(View.RenderError().isEmpty(),qPrintable(View.RenderError()));
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(Paints.begin(),Paints.end(),[](const auto& Row){return Row[0].toBool();}),10000);
        QCOMPARE(View.Content(),Cmyk);
    }
    void hiddenComicCanBePresentedByHost()
    {
        QTemporaryDir Root; Fixture(Root.path(),2);
        auto Book=OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.SetPrivate(true); View.resize(1000,700);
        View.Load(Book.Value()); View.SetMode(ImageReadingView::Comic);
        QVERIFY(!View.isVisible());
        // A hidden reader decodes its first source for the host, but cannot present a frame or start watermark analysis.
        QTRY_VERIFY_WITH_TIMEOUT(View.HasPresentationImage() && !View.IsBusy(), 20000);
        QCOMPARE(View.State()["presentedPage"].toInt(), -1);
        QCOMPARE(View.State()["sourceReads"].toInt(), 1);
        QVERIFY(View.State()["transitioning"].toBool());
        View.show();
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1),0,20000);
        QTRY_VERIFY(!View.IsBusy());
    }
    void comicLandscapeAndGroupNavigation()
    {
        QTemporaryDir Root;
        const QList<QSize> Sizes{{80,120},{1470,1095},{1430,1095},{80,120},{120,200},{180,180}};
        for(int I=0;I<Sizes.size();++I) QVERIFY(Picture(I%2?Qt::red:Qt::blue,Sizes[I]).save(Root.filePath(QString::number(I)+".png")));
        auto Book=OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.SetPrivate(true); View.resize(1000,700);
        View.Load(Book.Value()); View.SetMode(ImageReadingView::Comic); View.SetCover(false); View.show();
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1),0,20000);
        QCOMPARE(View.State()["presentedLastPage"].toInt(),0);
        for(int Page : {1,2,3}) {
            View.Move(1);
            QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1),Page,20000);
            QCOMPARE(View.State()["presentedLastPage"].toInt(),Page==3?4:Page);
        }
        View.Move(1); QTRY_COMPARE(View.State()["presentedPage"].toInt(),5);
        View.Move(-1); QTRY_COMPARE(View.State()["presentedPage"].toInt(),3);
        View.SetRightToLeft(true);
        QTRY_VERIFY(!View.IsBusy());
        const auto Frame=View.viewport()->grab().toImage();
        QVERIFY(Frame.pixelColor(Frame.width()/4,Frame.height()/2).blue()>200);
        QVERIFY(Frame.pixelColor(Frame.width()*3/4,Frame.height()/2).red()>200);
        View.resize(500,800); QTRY_VERIFY(!View.IsBusy());
        QCOMPARE(View.State()["presentedLastPage"].toInt(),3);
        View.GoTo(1); QTRY_COMPARE(View.State()["presentedPage"].toInt(),1);
        View.SetSplit(true); QTRY_VERIFY(!View.IsBusy());
        View.Move(1); QCOMPARE(View.State()["page"].toInt(),1); QCOMPARE(View.State()["part"].toInt(),1);
        View.Move(1); QTRY_COMPARE(View.State()["presentedPage"].toInt(),2);
    }
    void comicSliderSpreadRoundTrip_data()
    {
        QTest::addColumn<bool>("Rtl");
        QTest::newRow("left-to-right") << false;
        QTest::newRow("right-to-left") << true;
    }
    void comicSliderSpreadRoundTrip()
    {
        QFETCH(bool, Rtl);
        QTemporaryDir Root;
        for (int I = 0; I < 7; ++I)
            QVERIFY(Picture(I == 3 ? Qt::red : Qt::blue, QSize(80, 120)).save(Root.filePath(QString::number(I) + ".png")));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(1000, 700);
        View.Load(Book.Value());
        const bool OldRtl = View.State()["rtl"].toBool(), OldCover = View.State()["cover"].toBool();
        const auto Restore = qScopeGuard([&] { View.SetRightToLeft(OldRtl); View.SetCover(OldCover); });
        View.SetMode(ImageReadingView::Comic);
        View.SetRightToLeft(Rtl);
        View.SetCover(false);
        View.SetFit(1);
        View.show();
        const auto Check = [&](int First, int Last) {
            QTRY_COMPARE(View.State()["presentedPage"].toInt(-1), First);
            QTRY_COMPARE(View.State()["presentedLastPage"].toInt(-1), Last);
            if (First == 3) {
                const auto Frame = View.viewport()->grab().toImage();
                QVERIFY(Frame.pixelColor(Frame.width() * (Rtl ? 3 : 1) / 4, Frame.height() / 2).red() > 200);
            }
        };
        Check(0, 1);
        View.Move(1);
        Check(2, 3);
        // The slider chooses the second page of an old spread as the first of a new one.
        View.SeekProgress(3);
        Check(3, 4);
        View.Move(-1);
        Check(1, 2);
        View.Move(-1);
        Check(0, 0);
        View.Move(1);
        Check(1, 2);
        View.Move(1);
        Check(3, 4);
        View.Move(1);
        Check(5, 6);
        View.Move(-1);
        Check(3, 4);

        // A fresh seek or an explicit one-page step can realign the spreads.
        View.SeekProgress(2);
        Check(2, 3);
        View.Move(1, true);
        Check(3, 4);
        View.Move(-1);
        Check(1, 2);

        // Turn back before the preceding pages' dimensions have arrived. Even when they
        // load later, the previous frame must not include the page chosen by the slider.
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Comic);
        View.SetFit(1);
        auto *Slider = View.findChild<QSlider *>("imageNavigatorProgress");
        QVERIFY(Slider);
        Slider->setValue(3);
        QCOMPARE(View.CurrentPage(), 3);
        View.Move(-1);
        Check(2, 2);
        View.Move(1);
        Check(3, 4);
    }
    void comicFitToWindowKeepsViewportStable()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        const auto Path = Root.filePath("fit-boundary.cbz");
        QZipWriter Zip(Path);
        Zip.addFile("1.png", Png(Qt::red, {278, 403}));
        Zip.addFile("2.png", Png(Qt::blue, {278, 403}));
        Zip.close();
        auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());

        ImageReadingView View;
        View.setFrameShape(QFrame::NoFrame);
        View.SetPrivate(true);
        View.resize(663, 493);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Comic);
        View.SetCover(false);
        View.SetFit(1);
        View.show();
        QTRY_COMPARE(View.State()["presentedLastPage"].toInt(), 1);

        QSignalSpy VerticalRanges(View.verticalScrollBar(), &QScrollBar::rangeChanged);
        // At this height the old comparison sees (493. / 403.) * 403. as taller than 493.
        // At width 683, a visible vertical bar then makes the spread width-limited.
        for (const int Width : {683, 703, 663, 683}) {
            View.resize(Width, 493);
            QCOMPARE(VerticalRanges.size(), 0);
            QTRY_VERIFY(!View.IsBusy());
            QCOMPARE(View.viewport()->size(), QSize(Width, 493));
            QCOMPARE(View.horizontalScrollBar()->maximum(), 0);
            QCOMPARE(View.verticalScrollBar()->maximum(), 0);
        }

        const auto Frames = View.State()["presentedFrames"].toInt();
        QTest::qWait(150);
        QCOMPARE(View.State()["presentedFrames"].toInt(), Frames);
        QCOMPARE(VerticalRanges.size(), 0);
        QVERIFY(!View.IsBusy());

        View.Zoom(1.25);
        QTRY_VERIFY(!View.IsBusy());
        QVERIFY(View.verticalScrollBar()->maximum() > 0);
        QVERIFY(View.horizontalScrollBar()->maximum() > 0);
        View.SetFit(1);
        QTRY_COMPARE(View.viewport()->size(), QSize(683, 493));
        QTRY_VERIFY(!View.IsBusy());
        QCOMPARE(View.verticalScrollBar()->maximum(), 0);
    }
    void comicTransitionKeepsCompleteGroupAndReusesRenders()
    {
        QTemporaryDir Root;
        for(int I=0;I<4;++I) QVERIFY(Picture(I<2?Qt::red:Qt::blue,{400,600}).save(Root.filePath(QString::number(I)+".png")));
        auto Book=OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.SetPrivate(true); View.resize(1200,800);
        View.Load(Book.Value()); View.SetMode(ImageReadingView::Comic); View.SetCover(false); View.show();
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedLastPage"].toInt(-1),1,20000);
        View.GoTo(2);
        QElapsedTimer Clock; Clock.start();
        do {
            const auto Frame=View.viewport()->grab().toImage();
            const auto Left=Frame.pixelColor(Frame.width()/4,Frame.height()/2);
            const auto Right=Frame.pixelColor(Frame.width()*3/4,Frame.height()/2);
            QVERIFY((Left.red()>200 && Right.red()>200) || (Left.blue()>200 && Right.blue()>200));
            QTest::qWait(2);
        } while(View.State()["presentedPage"].toInt()!=2 && Clock.elapsed()<20000);
        QCOMPARE(View.State()["presentedPage"].toInt(),2);
        QTRY_COMPARE(View.State()["renderJobs"].toInt(),0);
        QTRY_COMPARE(View.State()["sourceJobs"].toInt(),0);
        const auto Renders=View.State()["renderRequests"].toDouble();
        const auto Reads=View.State()["sourceReads"].toDouble();
        View.GoTo(0); QTRY_COMPARE(View.State()["presentedPage"].toInt(),0);
        View.GoTo(2); QTRY_COMPARE(View.State()["presentedPage"].toInt(),2);
        QCOMPARE(View.State()["renderRequests"].toDouble(),Renders);
        QCOMPARE(View.State()["sourceReads"].toDouble(),Reads);
        {ImageAdjustment Value;Value.invert_=true;View.SetAdjustment(Value);} QTRY_VERIFY(!View.IsBusy());
        const auto Inverted=View.viewport()->grab().toImage();
        const auto Pixel=Inverted.pixelColor(Inverted.width()/4,Inverted.height()/2);
        QVERIFY(Pixel.red()>200 && Pixel.green()>200 && Pixel.blue()<30);
        // The adjustment is applied to the finished tiles; nothing is resampled again.
        QCOMPARE(View.State()["renderRequests"].toDouble(),Renders);
        View.GoTo(0); View.GoTo(2); View.GoTo(0); View.resize(1100,750);
        QTRY_COMPARE(View.State()["presentedPage"].toInt(),0); QTRY_VERIFY(!View.IsBusy());
        View.Cancel(); QTRY_VERIFY(!View.IsBusy());
    }
    void pageKeysDuringBookOpen()
    {
        QTemporaryDir Root;
        for (int I = 0; I < 4; ++I)
            QVERIFY(Picture(Qt::red, {80, 120}).save(Root.filePath(QString::number(I) + ".png")));
        ImageReadingView View; View.SetPrivate(true); View.resize(800, 600); View.show();
        View.OpenPath(Root.path(), {}, ImageReadingView::Single);
        View.Move(1, true); View.Move(1, true); View.Move(-1, true);
        QTRY_COMPARE_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1), 1, 15000);
    }

    void comicHeaderUsesTransformedDimensions()
    {
        QTemporaryDir Root;
        QByteArray Bytes; QBuffer Buffer(&Bytes); Buffer.open(QIODevice::WriteOnly);
        QVERIFY(Picture(Qt::red,{80,120}).save(&Buffer,"JPEG")); Buffer.close();
        Bytes.insert(2,QByteArray::fromHex("ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        QFile File(Root.filePath("rotated.jpg")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write(Bytes); File.close();
        auto Book=OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        QSize Metadata; auto Page=ReadImagePage(Book.Value(),0,{}, {},[&](QSize Size){Metadata=Size;});
        QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().image_.size(),QSize(120,80)); QCOMPARE(Metadata,QSize(120,80));
    }
    void optionalWebtoonScrollProbe()
    {
        const auto Path=qEnvironmentVariable("HC_WEBTOON_SCROLL_PATH");
        const auto Output=qEnvironmentVariable("HC_WEBTOON_SCROLL_OUTPUT");
        if(Path.isEmpty() || Output.isEmpty())QSKIP("Optional read-only webtoon scroll probe");
        ImageReadingView View;View.SetPrivate(true);View.resize(1100,900);View.show();
        View.OpenPath(Path,{},ImageReadingView::Webtoon);
        QTRY_VERIFY_WITH_TIMEOUT(View.State()["pageCount"].toInt()>0,60000);
        QTRY_VERIFY_WITH_TIMEOUT(!View.IsBusy(),60000);
        QJsonArray Rows;
        for(int I=0;I<180;++I){
            QWheelEvent Wheel(QPointF(300,300),QPointF(View.viewport()->mapToGlobal(QPoint(300,300))),QPoint(),QPoint(0,I<90?-120:120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
            QApplication::sendEvent(View.viewport(),&Wheel);QTest::qWait(20);
            View.findChild<ImageReadingNavigator*>()->hide();
            const auto Frame=View.viewport()->grab().toImage();
            int Bright=0,Count=0,Background=0;
            for(int Y=50;Y<Frame.height()-50;Y+=17)for(int X=50;X<Frame.width()-50;X+=17){++Count;if(qGray(Frame.pixel(X,Y))>120)++Bright;if(Frame.pixelColor(X,Y)==View.palette().color(QPalette::Base))++Background;}
            auto Row=View.State();Row["step"]=I;Row["bright"]=double(Bright)/Count;Row["background"]=double(Background)/Count;Rows.append(Row);
            if(I%15==0 || double(Bright)/Count<.3)QVERIFY(Frame.save(Output+QString("-%1.png").arg(I)));
        }
        QFile Report(Output);QVERIFY(Report.open(QIODevice::WriteOnly));Report.write(QJsonDocument(Rows).toJson());
        View.Cancel();
    }
    void optionalComicTransitionBenchmark()
    {
        const auto Path = qEnvironmentVariable("HC_COMIC_BENCH_PATH");
        const auto Output = qEnvironmentVariable("HC_COMIC_BENCH_OUTPUT");
        if (Path.isEmpty() || Output.isEmpty()) QSKIP("Set HC_COMIC_BENCH_PATH and HC_COMIC_BENCH_OUTPUT");
        qApp->setProperty("privateReading", true);
        const auto Restore = qScopeGuard([] { qApp->setProperty("privateReading", false); });
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(qEnvironmentVariableIntValue("HC_COMIC_BENCH_4K") ? QSize(3840, 2160) : QSize(1920, 1080));
        View.show();
        QElapsedTimer Open; Open.start();
        View.OpenPath(Path, {}, ImageReadingView::Comic);
        QTRY_VERIFY_WITH_TIMEOUT(View.State()["pageCount"].toInt() >= 40, 30000);
        QJsonArray Rows;
        const auto Wait = [&](int Page) {
            QElapsedTimer Clock; Clock.start(); int Blank = 0, Samples = 0, Stable = 0;
            while (Clock.elapsed() < 30000 && Stable < 3) {
                QTest::qWait(5);
                const auto Frame = View.viewport()->grab().toImage();
                int Bright = 0;
                for (int Y = Frame.height()/10; Y < Frame.height()*9/10; Y += 47)
                    for (int X = Frame.width()/10; X < Frame.width()*9/10; X += 47)
                        if (qGray(Frame.pixel(X,Y)) > 120) ++Bright;
                if (Bright < 10) ++Blank;
                ++Samples;
                const auto S = View.State();
                Stable = !View.IsBusy() && !View.CurrentImage().isNull()
                    && (!S.contains("presentedPage") || S["presentedPage"].toInt() == Page) ? Stable + 1 : 0;
            }
            return QJsonObject{{"page",Page},{"ms",Clock.nsecsElapsed()/1e6},
                {"blankSamples",Blank},{"samples",Samples},{"ready",Stable>=3},{"state",View.State()}};
        };
        Rows.append(Wait(0));
        const auto OpenMs = Open.nsecsElapsed()/1e6;
        for (int Page = 1; Page <= 20; ++Page) { View.GoTo(Page); Rows.append(Wait(Page)); }
        for (int Page = 19; Page >= 0; --Page) { View.GoTo(Page); Rows.append(Wait(Page)); }
        for (int I = 0; I < 8; ++I) { const int Page=13+I%2; View.GoTo(Page); Rows.append(Wait(Page)); }
        QFile Report(Output); QVERIFY(Report.open(QIODevice::WriteOnly));
        Report.write(QJsonDocument(QJsonObject{{"path",Path},{"openMs",OpenMs},{"rows",Rows},
            {"dpr",View.devicePixelRatioF()},{"boundary","widget paint; 5ms polling and capture included; OS cache not flushed"}}).toJson());
        for (const auto& Row : Rows) QVERIFY(Row.toObject()["ready"].toBool());
        QVERIFY(View.grab().save(Output + ".png"));
    }
    void optionalWorkspacePresentationBenchmark()
    {
        const auto Root=qEnvironmentVariable("HC_IMAGE_BENCH_ROOT");if(Root.isEmpty())QSKIP("Set HC_IMAGE_BENCH_ROOT");
        QJsonArray Rows;
        for(const auto& Name:QStringList{"decode.jpg","decode.png","decode.webp","gray16.png","example.heic","example.avif","progressive.jpg","cmyk.jpg"}){
            const auto Path=Root+"/corpus/"+Name;if(!QFileInfo::exists(Path))continue;
            for(int Run=0;Run<3;++Run){
                ImageDecodeCache::Clear();QTemporaryDir Recovery;DocumentWorkspaceWidget Workspace(Recovery.path());Workspace.resize(1200,800);Workspace.show();
                QElapsedTimer Clock;Clock.start();double Presented=-1;double MaxGap=0,LastTick=0;
                QTimer Timer;connect(&Timer,&QTimer::timeout,this,[&]{const auto Now=Clock.nsecsElapsed()/1e6;MaxGap=std::max(MaxGap,Now-LastTick);LastTick=Now;});Timer.start(1);
                const auto Opened=Workspace.Handle({{"action","open"},{"path",Path}});QVERIFY(!Opened.contains("error"));
                const auto State=[&]{return Workspace.Snapshot()["documents"].toArray().first().toObject();};
                QTRY_VERIFY_WITH_TIMEOUT(State()["imagePresentationReady"].toBool() || !State()["error"].toString().isEmpty(),30000);
                QVERIFY2(State()["error"].toString().isEmpty(),qPrintable(State()["error"].toString()));Presented=Clock.nsecsElapsed()/1e6;
                const bool BusyAtPresentation=!Workspace.IsIdle();
                QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(),30000);
                QVERIFY2(State()["view"].toObject()["renderError"].toString().isEmpty(),qPrintable(State()["view"].toObject()["renderError"].toString()));
                Rows.append(QJsonObject{{"file",Name},{"run",Run},{"presentation_ms",Presented},{"idle_ms",Clock.nsecsElapsed()/1e6},
                    {"busy_at_presentation",BusyAtPresentation},{"max_heartbeat_gap_ms",MaxGap}});
            }
        }
        QFile Output(Root+"/workspace-presentation.json");QVERIFY(Output.open(QIODevice::WriteOnly));Output.write(QJsonDocument(Rows).toJson());
    }
    void optionalStorageAndFirstPaintBenchmark()
    {
        const auto Root=qEnvironmentVariable("HC_IMAGE_BENCH_ROOT");if(Root.isEmpty())QSKIP("Set HC_IMAGE_BENCH_ROOT for isolated latency measurements");
        QJsonArray Rows;
        for(const auto& Name:QStringList{"decode.jpg","decode.png","decode.webp","gray16.png","example.heic","example.avif",
            "webtoon.png","natural.png","48mp.png","rgb16.tiff","large-avif.avif","24mp-avif.avif","progressive.jpg","cmyk.jpg"}){
            const auto Path=Root+"/corpus/"+Name;if(!QFileInfo::exists(Path))continue;
            for(int Run=0;Run<5;++Run){ImageDecodeCache::Clear();QElapsedTimer Clock;Clock.start();
                QImageView View;View.resize(1200,800);View.show();double First=-1,Final=-1,Loaded=-1,LastTick=0,MaxGap=0;int Heartbeats=0;QString Error;
                connect(&View,&QImageView::imagePresented,this,[&](bool Complete){if(First<0)First=Clock.nsecsElapsed()/1e6;if(Complete&&Final<0)Final=Clock.nsecsElapsed()/1e6;});
                QTimer Timer;connect(&Timer,&QTimer::timeout,this,[&]{const double Now=Clock.nsecsElapsed()/1e6;MaxGap=std::max(MaxGap,Now-LastTick);LastTick=Now;++Heartbeats;});Timer.start(1);
                QFutureWatcher<hc::storage::Result<TextInput>> Watcher;
                connect(&Watcher,&QFutureWatcherBase::finished,this,[&]{auto Input=Watcher.result();Loaded=Clock.nsecsElapsed()/1e6;if(!Input.HasValue())Error=QString::fromStdString(Input.Failure().code_);else View.LoadContent(Input.Value().image_,Path,false);});
                Watcher.setFuture(QtConcurrent::run([Path]{return ReadDocumentFile(Path);}));
                QTRY_VERIFY_WITH_TIMEOUT(Final>=0||!Error.isEmpty()||!View.RenderError().isEmpty(),30000);QVERIFY2(Error.isEmpty(),qPrintable(Name+": "+Error));
                QVERIFY2(View.RenderError().isEmpty(),qPrintable(Name+": "+View.RenderError()));
                Rows.append(QJsonObject{{"file",Name},{"run",Run},{"read_decode_ms",Loaded},{"first_paint_ms",First},{"final_paint_ms",Final},{"heartbeats",Heartbeats},{"max_heartbeat_gap_ms",MaxGap},{"boundary","async-storage-plus-widget; OS cache not flushed"}});
                QFile Partial(Root+"/viewer-latency.json");QVERIFY(Partial.open(QIODevice::WriteOnly));Partial.write(QJsonDocument(Rows).toJson());
            }
        }
        QFile Report(Root+"/viewer-latency.json");QVERIFY(Report.open(QIODevice::WriteOnly));Report.write(QJsonDocument(Rows).toJson());
    }
    void optionalDecodedCacheBenchmark()
    {
        const auto Root=qEnvironmentVariable("HC_IMAGE_BENCH_ROOT");if(Root.isEmpty())QSKIP("Set HC_IMAGE_BENCH_ROOT for isolated cache measurements");
        QJsonArray Rows;
        for(const auto& Name:QStringList{"decode.jpg","example.heic","example.avif","24mp-avif.avif","48mp.png"}){
            const auto Path=Root+"/corpus/"+Name;if(!QFileInfo::exists(Path))continue;
            ImageDecodeCache::Clear();QElapsedTimer Clock;Clock.start();const auto Cold=ReadDocumentFile(Path);const double ColdMs=Clock.nsecsElapsed()/1e6;
            QVERIFY(Cold.HasValue());QVERIFY(!Cold.Value().image_.isNull());QJsonArray Warm;
            const bool Metadata=ImageDecodeCache::Find(Cold.Value().path_).has_value();
            for(int I=0;I<7;++I){Clock.restart();const auto Cached=ReadDocumentFile(Path);Warm.append(Clock.nsecsElapsed()/1e6);QVERIFY(Cached.HasValue());QCOMPARE(Cached.Value().hash_,Cold.Value().hash_);QCOMPARE(Cached.Value().image_,Cold.Value().image_);}
            Rows.append(QJsonObject{{"file",Name},{"uncached_ms",ColdMs},{"cached_samples_ms",Warm},{"metadata_reuse",Metadata},{"boundary","ReadDocumentFile component; OS cache not flushed"}});
        }
        QFile Report(Root+"/viewer-cache.json");QVERIFY(Report.open(QIODevice::WriteOnly));Report.write(QJsonDocument(Rows).toJson());ImageDecodeCache::Clear();
        QTemporaryDir Scratch(Root+"/cache-consistency-XXXXXX");QVERIFY(Scratch.isValid());const auto Path=Scratch.filePath("source.bmp");
        QVERIFY(Picture(Qt::red).save(Path));const auto Before=ReadDocumentFile(Path);QVERIFY(Before.HasValue());
        QFile File(Path);QVERIFY(File.open(QIODevice::ReadOnly));const auto Time=File.fileTime(QFileDevice::FileModificationTime);const auto Size=File.size();File.close();
        QVERIFY(Picture(Qt::blue).save(Path));QVERIFY(File.open(QIODevice::ReadWrite));QCOMPARE(File.size(),Size);QVERIFY(File.setFileTime(Time,QFileDevice::FileModificationTime));File.close();
        const auto After=ReadDocumentFile(Path);QVERIFY(After.HasValue());QCOMPARE(After.Value().image_.pixelColor(1,1),QColor(Qt::blue));
        hc::storage::DestinationExpectation Expected;Expected.exists_=true;
        const auto Saved=SaveTextFile(Path,Before.Value().bytes_,Expected,Before.Value().hash_,{},true);
        QVERIFY(!Saved.HasValue());QCOMPARE(QString::fromStdString(Saved.Failure().code_),QString("document-external-content-change"));ImageDecodeCache::Clear();
    }
    void archiveBrokerListsLargeArchivesInOrder()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("large.cbz");
        constexpr int Count = 3000;
        const auto Bytes = Png();
        {
            QZipWriter Zip(Path);
            Zip.setCompressionPolicy(QZipWriter::NeverCompress);
            for (int I = 0; I < Count; ++I) Zip.addFile(QString("장/%1.png").arg(I, 5, 10, QChar('0')), Bytes);
            Zip.close();
        }
        auto Started = plug::ImageArchiveBroker::Start();
        QVERIFY(Started.HasValue());
        auto Broker = std::move(Started.Value());
        Broker->Allow(Path);
        Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        const auto Client = plug::MakeImageArchiveClient(Broker->Endpoint());
        const auto List = [&]() -> QString {
            auto Listing = Client->Enumerate(Path.toStdString(), false, {});
            if (!Listing.HasValue()) return QString::fromStdString(Listing.Failure().code_);
            int Seen = 0;
            for (bool End = false; !End;) {
                auto Page = Listing.Value()->Next(4096, {});
                if (!Page.HasValue()) return QString::fromStdString(Page.Failure().code_);
                for (const auto& Entry : Page.Value().entries_) {
                    if (Entry.name_ != QString("장/%1.png").arg(Seen, 5, 10, QChar('0')).toStdString()
                        || Entry.size_ != std::uint64_t(Bytes.size()) || Entry.directory_ || Entry.encrypted_) return "entry " + QString::number(Seen);
                    ++Seen;
                }
                End = Page.Value().end_;
            }
            return Seen == Count ? QString() : "count " + QString::number(Seen);
        };
        // Several readers of one viewer list and read at the same time.
        QList<QFuture<QString>> Lists;
        for (int I = 0; I < 3; ++I) Lists << QtConcurrent::run(List);
        auto Stream = Client->OpenReadSession(Path.toStdString(), {1, 2999}, {});
        QVERIFY(Stream.HasValue());
        for (const std::uint32_t Ordinal : {1u, 2999u}) {
            auto Data = Stream.Value()->Read(Ordinal, 1024 * 1024, {});
            QVERIFY(Data.HasValue() && Data.Value().eof_);
            QCOMPARE(QByteArray(reinterpret_cast<const char*>(Data.Value().bytes_.data()), qsizetype(Data.Value().bytes_.size())), Bytes);
        }
        for (auto& Future : Lists) QCOMPARE(Future.result(), QString());
    }
    void archiveBrokerSurvivesCancellationAndClearing()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("page.cbz");
        const auto Bytes = NoisePage({1400, 1000});
        QVERIFY(Bytes.size() > 3 * 1024 * 1024);
        { QZipWriter Zip(Path); Zip.setCompressionPolicy(QZipWriter::NeverCompress); Zip.addFile("1.png", Bytes); Zip.close(); }
        auto Started = plug::ImageArchiveBroker::Start();
        QVERIFY(Started.HasValue());
        auto Broker = std::move(Started.Value());
        Broker->Allow(Path);
        Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
        const auto Client = plug::MakeImageArchiveClient(Broker->Endpoint());
        const auto ReadAll = [&]() -> QString {
            auto Stream = Client->OpenReadSession(Path.toStdString(), {0}, {});
            if (!Stream.HasValue()) return QString::fromStdString(Stream.Failure().code_);
            QByteArray All;
            for (;;) {
                auto Chunk = Stream.Value()->Read(0, 1024 * 1024, {});
                if (!Chunk.HasValue()) return QString::fromStdString(Chunk.Failure().code_);
                All.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size()));
                if (Chunk.Value().eof_) return All == Bytes ? QString() : QStringLiteral("different bytes");
            }
        };
        QCOMPARE(ReadAll(), QString());
        for (int I = 0; I < 30; ++I) {
            std::stop_source Stop;
            st::OperationContext Context;
            Context.stopToken_ = Stop.get_token();
            auto Reading = QtConcurrent::run([&] {
                auto Stream = Client->OpenReadSession(Path.toStdString(), {0}, Context);
                while (Stream.HasValue()) {
                    auto Chunk = Stream.Value()->Read(0, 192 * 1024, Context);
                    if (!Chunk.HasValue() || Chunk.Value().eof_) break;
                }
            });
            QThread::usleep(I * 200);
            Stop.request_stop();
            Reading.waitForFinished();
        }
        QCOMPARE(ReadAll(), QString());
        // What a new document opens right after Clear must not be cleared with the old one.
        for (int I = 0; I < 20; ++I) {
            Broker->Clear();
            QVERIFY(!plug::CallImageArchive(Broker->Endpoint(), {{"op", "open"}, {"path", Path}}, {}).HasValue());
            Broker->Clear();
            QThread::msleep(I * 3);
            Broker->Clear();
            Broker->Allow(Path);
            auto Listing = Client->Enumerate(Path.toStdString(), false, {});
            QVERIFY2(Listing.HasValue(), Listing.HasValue() ? "" : Listing.Failure().code_.c_str());
            QThread::msleep(60);
            auto Page = Listing.Value()->Next(128, {});
            QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            QCOMPARE(Page.Value().entries_.size(), std::size_t(1));
        }
    }
    void repeatedListingFollowsTheFile()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("book.cbz");
        const auto Write = [&](const QString& Name) {
            QZipWriter Zip(Path);
            Zip.setCompressionPolicy(QZipWriter::NeverCompress);
            Zip.addFile(Name + "1.png", Png());
            Zip.addFile(Name + "2.png", Png());
            Zip.close();
        };
        Write("a");
        const QFileInfo Before(Path);
        const auto Time = Before.lastModified();
        const auto Size = Before.size();
        for (int I = 0; I < 2; ++I) {
            auto Book = OpenImageBook(Path);
            QVERIFY(Book.HasValue());
            QCOMPARE(Book.Value()->pages_.size(), 2);
            QCOMPARE(Book.Value()->pages_[0].name_, QString("a1.png"));
            QVERIFY(ReadImagePage(Book.Value(), 1).HasValue());
        }
        // Same path, size and modification time, but another catalog.
        Write("b");
        { QFile File(Path); QVERIFY(File.open(QIODevice::ReadWrite)); QCOMPARE(File.size(), Size); QVERIFY(File.setFileTime(Time, QFileDevice::FileModificationTime)); }
        auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        QCOMPARE(Book.Value()->pages_[0].name_, QString("b1.png"));
        QVERIFY(QFile::remove(Path));
        QVERIFY(!OpenImageBook(Path).HasValue());
    }
    void hiddenReaderKeepsItsFirstPreview()
    {
        QTemporaryDir Root;
        auto Archive = std::make_shared<MemoryArchive>();
        Archive->members_ = {{0, NoisePage({1500, 2000})}, {1, Png()}};
        Archive->held_ = 0;
        Archive->released_ = 6 * 1024 * 1024;
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(700, 600);
        View.Load(MemoryBook(Root.filePath("hidden.cbz"), Archive, {"1.png", "2.png"}));
        QTRY_VERIFY_WITH_TIMEOUT(View.HasPresentationImage(), 10000);
        // The rest of the page is still on its way when the layout changes.
        View.SetFilter("spline36");
        QVERIFY(View.HasPresentationImage());
        View.SetFit(2);
        QVERIFY(View.HasPresentationImage());
        Archive->released_ = INT_MAX;
        QTRY_VERIFY_WITH_TIMEOUT(!View.CurrentImage().isNull(), 10000);
        QVERIFY(View.HasPresentationImage());
        View.Cancel();
        QVERIFY(!View.IsBusy());
    }
    void tallPagesKeepTheWidthOfTheWindow_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::addColumn<QString>("Format");
        QTest::newRow("webtoon-png") << int(ImageReadingView::Webtoon) << "png";
        QTest::newRow("webtoon-jpeg") << int(ImageReadingView::Webtoon) << "jpg";
        QTest::newRow("single-jpeg") << int(ImageReadingView::Single) << "jpg";
    }
    void tallPagesKeepTheWidthOfTheWindow()
    {
        QFETCH(int, Mode);
        QFETCH(QString, Format);
        QTemporaryDir Root;
        // Fine vertical lines turn grey as soon as the page is decoded any smaller.
        const auto Lines = [&](const QString& Name, QSize Size, int Width) {
            QImage Image(Size, QImage::Format_RGB32);
            for (int X = 0; X < Size.width(); ++X)
                reinterpret_cast<QRgb*>(Image.bits())[X] = X / Width & 1 ? qRgb(255, 255, 255) : qRgb(0, 0, 0);
            for (int Y = 1; Y < Size.height(); ++Y) std::memcpy(Image.scanLine(Y), Image.constBits(), std::size_t(Image.bytesPerLine()));
            return Image.save(Root.filePath(Name + '.' + Format), nullptr, Format == "jpg" ? 95 : -1);
        };
        QVERIFY(Lines("1", {800, 20000}, 2));
        QVERIFY(Lines("2", {2400, 12000}, 2));
        auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(900, 700);
        View.Load(Book.Value());
        View.SetMode(ImageReadingView::Mode(Mode));
        View.SetFit(2);
        View.show();
        const auto Contrast = [&] {
            View.findChild<ImageReadingNavigator*>()->hide();
            const auto Shown = View.viewport()->grab().toImage();
            int Darkest = 255, Brightest = 0;
            for (int X = Shown.width() / 2 - 40; X < Shown.width() / 2 + 40; ++X) {
                const int Value = qGray(Shown.pixel(X, Shown.height() / 2));
                Darkest = qMin(Darkest, Value);
                Brightest = qMax(Brightest, Value);
            }
            return Brightest - Darkest;
        };
        const auto Settled = [&](int Page) { return View.State()["presentedPage"].toInt() == Page && View.State()["sourceJobs"].toInt() == 0 && !View.IsBusy(); };
        QTRY_VERIFY_WITH_TIMEOUT(Settled(0), 20000);
        QTRY_VERIFY2_WITH_TIMEOUT(Contrast() > 120, qPrintable(QString::number(Contrast())), 5000);
        // A page wider than the window is decoded for the window, and again for a wider one.
        View.GoTo(1);
        QTRY_VERIFY_WITH_TIMEOUT(Settled(1), 20000);
        View.resize(1500, 700);
        QTRY_VERIFY2_WITH_TIMEOUT(Settled(1) && Contrast() > 120, qPrintable(QString::number(Contrast())), 5000);
        View.Cancel();
    }
    void lateSizesDoNotRestartOtherPages()
    {
        QTemporaryDir Root;
        const auto Requests = [&](bool Late) -> double {
            auto Archive = std::make_shared<MemoryArchive>();
            Archive->members_ = {{0, NoisePage({1800, 1500})}, {1, Png(Qt::blue, {1000, 1400})}, {2, Png(Qt::green, {1000, 1400})}};
            Archive->held_ = 1;
            ImageReadingView View;
            View.SetPrivate(true);
            View.resize(1700, 1200);
            View.SetFilter("spline36");
            View.Load(MemoryBook(Root.filePath("sizes.cbz"), Archive, {"1.png", "2.png", "3.png"}));
            View.SetMode(ImageReadingView::Webtoon);
            View.SetFit(2);
            View.show();
            const auto Count = [&] { return View.State()["renderRequests"].toDouble(); };
            // Until nothing new has been drawn for a while.
            const auto Settle = [&] {
                double Last = -1;
                for (int Quiet = 0, I = 0; Quiet < 20 && I < 1000; ++I) {
                    QTest::qWait(20);
                    Quiet = Count() == Last && !View.State()["renderJobs"].toInt() ? Quiet + 1 : 0;
                    Last = Count();
                }
            };
            for (int I = 0; I < 5000 && !Count(); ++I) QTest::qWait(1);
            if (Late) Settle();
            Archive->released_ = INT_MAX;
            for (int I = 0; I < 5000 && View.State()["sourceReads"].toInt() < 2; ++I) QTest::qWait(1);
            Settle();
            const auto Out = Count();
            View.Cancel();
            return Out;
        };
        const auto Quiet = Requests(true);
        QVERIFY(Quiet > 0);
        QCOMPARE(Requests(false), Quiet);
    }
    void analysisWaitsForPagesAndSharesItsReads()
    {
        QTemporaryDir Root;
        auto Archive = std::make_shared<MemoryArchive>();
        QStringList Names;
        for (int I = 0; I < 16; ++I) {
            Archive->members_[std::uint32_t(I)] = NoisePage({200, 280});
            Names << QString("%1.png").arg(I, 2, 10, QChar('0'));
        }
        const auto Book = MemoryBook(Root.filePath("analysis.cbz"), Archive, Names);
        // The reader waits for a page while the analysis of the same book starts.
        Archive->held_ = 15;
        auto Page = QtConcurrent::run([&] { return ReadImagePage(Book, 15).HasValue(); });
        QTRY_VERIFY_WITH_TIMEOUT(Archive->reads_ == 1, 5000);
        auto Analysis = QtConcurrent::run([&] { return InspectImageBook(Book); });
        QTest::qWait(300);
        QCOMPARE(Archive->reads_.load(), 1);
        Archive->released_ = INT_MAX;
        QVERIFY(Page.result());
        const auto Result = Analysis.result();
        QVERIFY(Result.samples_ >= 8);
        // The wait is not taken from the time the analysis may use, and its pages are kept.
        const int Before = Archive->reads_;
        for (const int Index : {2, 3, 4, 5}) {
            auto Content = ReadImagePage(Book, Index);
            QVERIFY(Content.HasValue());
            QCOMPARE(Content.Value().image_.size(), QSize(200, 280));
        }
        QCOMPARE(Archive->reads_.load(), Before);
        QVERIFY(ReadImagePage(Book, 2).HasValue());
        QVERIFY(Archive->reads_ > Before);
    }
    void archiveTiffPagesAreCounted()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("tiff.cbz");
        QByteArray Trailing;
        { QBuffer Buffer(&Trailing); Buffer.open(QIODevice::WriteOnly); QVERIFY(Picture(Qt::blue, {40, 60}).save(&Buffer, "TIFF")); }
        {
            QZipWriter Zip(Path);
            Zip.addFile("0.png", Png());
            Zip.addFile("1.tiff", TwoPageTiff());
            Zip.addFile("2.tif", Trailing);
            Zip.addFile("3.tiff", TwoPageTiff());
            Zip.addFile("4.tif", "II*broken");
            Zip.close();
        }
        auto Quick = OpenImageBook(Path, {}, false);
        QVERIFY(Quick.HasValue());
        QCOMPARE(Quick.Value()->pages_.size(), 5);
        QVERIFY(Quick.Value()->subpagesPending_);
        auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        QStringList Names;
        for (const auto& Page : Book.Value()->pages_) Names << QString("%1/%2").arg(Page.name_).arg(Page.subpage_);
        QCOMPARE(Names, QStringList({"0.png/0", "1.tiff/0", "1.tiff/1", "2.tif/0", "3.tiff/0", "3.tiff/1", "4.tif/0"}));
        QVERIFY(!Book.Value()->subpagesPending_);
        auto Second = ReadImagePage(Book.Value(), 2);
        QVERIFY(Second.HasValue());
        QCOMPARE(Second.Value().image_.pixelColor(0, 0), QColor(Qt::green));
        ImageReadingView View;
        View.SetPrivate(true);
        View.resize(350, 400);
        View.Load(Quick.Value());
        View.GoTo(3);
        View.show();
        QTRY_VERIFY_WITH_TIMEOUT(!View.State()["discoveringPages"].toBool(), 10000);
        QCOMPARE(View.State()["pageCount"].toInt(), 7);
        QCOMPARE(View.State()["pageName"].toString(), QString("3.tiff"));
        QCOMPARE(View.State()["page"].toInt(), 4);
    }
    void optionalArchiveListingBenchmark()
    {
        if (!qEnvironmentVariableIsSet("HC_IMAGE_ARCHIVE_BENCH")) QSKIP("Set HC_IMAGE_ARCHIVE_BENCH for isolated archive measurements");
        QTemporaryDir Root;
        const auto Small = Png();
        const auto Large = NoisePage({3000, 2000}, "JPEG", 98);
        struct Case { QString name_; int count_; QByteArray page_; };
        for (const auto& Item : {Case{"300 small", 300, Small}, Case{"3000 small", 3000, Small}, Case{"10000 small", 10000, Small}, Case{"30 large", 30, Large}}) {
            const auto Path = Root.filePath(Item.name_ + ".cbz");
            {
                QZipWriter Zip(Path);
                Zip.setCompressionPolicy(QZipWriter::NeverCompress);
                for (int I = 0; I < Item.count_; ++I) Zip.addFile(QString("chapter/page_%1.%2").arg(I, 5, 10, QChar('0')).arg(Item.page_ == Small ? "png" : "jpg"), Item.page_);
                Zip.close();
            }
            QMap<QString, QList<double>> Times;
            for (int Run = 0; Run < 5; ++Run) {
                auto Started = plug::ImageArchiveBroker::Start();
                QVERIFY(Started.HasValue());
                auto Broker = std::move(Started.Value());
                Broker->Allow(Path);
                Broker->BindClient(std::uint32_t(QCoreApplication::applicationPid()));
                qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Broker->Endpoint()).toJson(QJsonDocument::Compact).toBase64());
                const auto Restore = qScopeGuard([] { qunsetenv("HC_IMAGE_ARCHIVE_BROKER"); });
                for (const QString Pass : {"open", "again"}) {
                    QElapsedTimer Clock;
                    Clock.start();
                    const auto Lap = [&](const QString& Step) { Times[(Run ? "" : "first ") + Pass + " " + Step] << Clock.nsecsElapsed() / 1e6; Clock.restart(); };
                    auto Book = OpenImageBook(Path);
                    Lap("1 list");
                    QVERIFY(Book.HasValue());
                    QCOMPARE(Book.Value()->pages_.size(), Item.count_);
                    QVERIFY(ReadImagePage(Book.Value(), 0, {}, {}, {}, {1200, 800}).HasValue());
                    Lap("2 page 0");
                    QVERIFY(ReadImagePage(Book.Value(), 1, {}, {}, {}, {1200, 800}).HasValue());
                    Lap("3 page 1");
                }
            }
            for (auto At = Times.begin(); At != Times.end(); ++At) {
                std::sort(At->begin(), At->end());
                qInfo().noquote() << Item.name_ << "|" << At.key() << "| median" << QString::number(At->at(At->size() / 2), 'f', 1) << "ms, max" << QString::number(At->last(), 'f', 1);
            }
        }
    }
    void archiveCatalogReusesOnlySafeListings()
    {
        class Entries final : public plug::IArchiveListing {
        public:
            std::vector<plug::ArchiveHeader> entries_;
            bool prompts_ = false, fails_ = false;
            std::size_t next_ = 0;
            st::Result<plug::ArchivePage> Next(std::size_t Count, st::OperationContext Context) override {
                if (prompts_) Context.passwordPrompt_("book", 0, Context);
                if (fails_ && next_) return st::Error{st::ErrorCategory::Unavailable, "damaged"};
                plug::ArchivePage Page;
                // Workers answer in small pages; the catalog joins them.
                while (next_ < entries_.size() && Page.entries_.size() < qMin(Count, std::size_t(3))) Page.entries_.push_back(entries_[next_++]);
                Page.end_ = next_ == entries_.size();
                return Page;
            }
        };
        std::vector<plug::ArchiveHeader> Sample(8);
        for (std::size_t I = 0; I < Sample.size(); ++I) {
            Sample[I].name_ = "폴더/" + std::to_string(I) + ".png";
            Sample[I].size_ = 5'000'000'000ull + I;
            Sample[I].packedSize_ = I;
            Sample[I].attributes_ = 0x20;
            Sample[I].crc_ = 0xfedcba98u;
            Sample[I].modifiedUtcMs_ = -1234567890123;
        }
        Sample[1].directory_ = Sample[1].virtualRoot_ = true;
        Sample[1].virtualError_ = "damaged";
        Sample[0].damaged_ = true;
        Sample[2].metadataRename_ = true;
        Sample[3].attributeMask_ = std::uint8_t(0x27);
        Sample[3].hasModified_ = true;
        QTemporaryDir Root;
        int Opened = 0;
        st::OperationContext Context;
        Context.passwordPrompt_ = [](const std::string&, unsigned, const st::OperationContext&) -> st::Result<st::Password> { return st::Error{st::ErrorCategory::Cancelled, "no"}; };
        const auto List = [&](const QString& Path, std::vector<plug::ArchiveHeader> Source, bool Prompts, bool Fails, std::size_t Count = 4096) {
            auto Catalog = plug::ImageArchiveCatalog::Open(Path, [&](st::OperationContext) -> st::Result<std::unique_ptr<plug::IArchiveListing>> {
                ++Opened;
                auto Out = std::make_unique<Entries>();
                Out->entries_ = Source;
                Out->prompts_ = Prompts;
                Out->fails_ = Fails;
                return std::unique_ptr<plug::IArchiveListing>(std::move(Out));
            }, Context);
            std::vector<plug::ArchiveHeader> All;
            for (bool End = !Catalog.HasValue(); !End;) {
                auto Page = Catalog.Value()->Next(Count, Context);
                if (!Page.HasValue()) break;
                auto Decoded = plug::DecodeArchiveRecords(Page.Value().bytes_);
                if (!Decoded.HasValue() || Decoded.Value().size() != Page.Value().count_ || Decoded.Value().size() > Count) break;
                All.insert(All.end(), Decoded.Value().begin(), Decoded.Value().end());
                End = Page.Value().end_;
            }
            return All;
        };
        const auto Text = [](const std::vector<plug::ArchiveHeader>& Headers) {
            QJsonArray Out;
            for (const auto& Header : Headers) Out.append(plug::EncodeArchiveHeader(Header));
            return QJsonDocument(Out).toJson();
        };
        const auto File = [&](const QString& Name) {
            const auto Path = Root.filePath(Name);
            QFile Out(Path);
            if (Out.open(QIODevice::WriteOnly)) Out.write(Name.toUtf8());
            return Path;
        };
        const auto Plain = File("plain.cbz");
        QCOMPARE(Text(List(Plain, Sample, false, false)), Text(Sample));
        QCOMPARE(Text(List(Plain, {}, false, false)), Text(Sample));
        QCOMPARE(Text(List(Plain, {}, false, false, 3)), Text(Sample));
        QCOMPARE(Opened, 1);
        // A caller with a smaller budget gets the worker's own answer.
        auto Budget = Context;
        Budget.maxEnumerationEntries_ = 4;
        std::swap(Budget, Context);
        QCOMPARE(List(Plain, {Sample[0]}, false, false).size(), std::size_t(1));
        std::swap(Budget, Context);
        QCOMPARE(Opened, 2);
        const auto Locked = File("locked.cbz"), Asked = File("asked.cbz"), Broken = File("broken.cbz"), Volume = File("part.7z.001");
        auto Secret = Sample;
        Secret[7].encrypted_ = true;
        for (int I = 1; I <= 2; ++I) {
            Opened = 0;
            QCOMPARE(Text(List(Locked, Secret, false, false)), Text(Secret));
            QCOMPARE(Text(List(Asked, Sample, true, false)), Text(Sample));
            QCOMPARE(List(Broken, Sample, false, true).size(), std::size_t(3));
            QCOMPARE(Text(List(Volume, Sample, false, false)), Text(Sample));
            QCOMPARE(Opened, 4);
        }
        // Damaged transport bytes never become entries.
        auto Catalog = plug::ImageArchiveCatalog::Open(File("bytes.cbz"), [&](st::OperationContext) -> st::Result<std::unique_ptr<plug::IArchiveListing>> {
            auto Out = std::make_unique<Entries>();
            Out->entries_ = Sample;
            return std::unique_ptr<plug::IArchiveListing>(std::move(Out));
        }, Context);
        QVERIFY(Catalog.HasValue());
        auto Page = Catalog.Value()->Next(4096, Context);
        QVERIFY(Page.HasValue());
        for (qsizetype Cut = 1; Cut < 40; ++Cut) QVERIFY(!plug::DecodeArchiveRecords(Page.Value().bytes_.chopped(Cut)).HasValue());
        auto Longer = Page.Value().bytes_;
        Longer[0] = char(Longer[0] + 1);
        QVERIFY(!plug::DecodeArchiveRecords(Longer).HasValue());
    }
    void archiveWorkerKeepsItsReviewedPackage()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("book.zip");
        { QZipWriter Zip(Path); Zip.addFile("1.png", Png()); Zip.close(); }
        const auto Backend = plug::MakeBuiltinImageArchiveBackend(plug::ImageArchiveKind::SevenZip, {});
        QVERIFY(Backend);
        for (int I = 0; I < 3; ++I) QVERIFY(Backend->Enumerate(Path.toStdString(), false, {}).HasValue());
        // The package was hashed once. Until the worker closes nobody can exchange it.
        const auto Package = (QCoreApplication::applicationDirPath() + '/' + hc::layout::SevenZipPackage + "/7z.dll").toStdWString();
        const auto CanReplace = [&] {
            const auto Handle = CreateFileW(Package.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (Handle != INVALID_HANDLE_VALUE) CloseHandle(Handle);
            return Handle != INVALID_HANDLE_VALUE;
        };
        QVERIFY(!CanReplace());
        plug::CloseApprovedWcxBackend(Backend);
        QTRY_VERIFY_WITH_TIMEOUT(CanReplace(), 10000);
    }
    void archivePagesKeepTheOrderOfTheirNames()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("order.cbz");
        QStringList Names{"10.png", "2.png", "1.png", "a.png", "A.png", "표지.png", "가.jpg", "b/2.png", "b/10.png", "b/c/1.png", "B/3.png", "b/01.png", "b/1.png",
            "제10권/001.png", "제2권/010.png", "제2권/9.png", "제2권/부록/1.png", "[작품] 3권/1.png", "[작품] 1권/1.png", "vol 2/1.png", "vol 10/1.png", "Vol 2/2.png",
            "x-1.png", "x_1.png", "x 1.png", "é.png", "e.png", "z.PNG", "Z2.png", "png/1.jpeg"};
        for (int I = 0; I < 200; ++I) Names << QString("%1/%2.png").arg(I % 7).arg(I * 37 % 211);
        {
            QZipWriter Zip(Path);
            Zip.setCompressionPolicy(QZipWriter::NeverCompress);
            for (const auto& Name : Names) Zip.addFile(Name, Png());
            Zip.addFile("png", Png());
            Zip.addFile(".hidden/1.png", Png());
            Zip.addFile("notes.txt", "x");
            Zip.close();
        }
        hc::document::PageOrder Order;
        for (const auto& Name : Names) Order.Add(Name);
        std::stable_sort(Names.begin(), Names.end(), [&](const QString& A, const QString& B) { return Order.Compare(A, B) < 0; });
        auto Book = OpenImageBook(Path);
        QVERIFY(Book.HasValue());
        QStringList Pages;
        for (const auto& Page : Book.Value()->pages_) Pages << Page.name_;
        QCOMPARE(Pages, Names);
    }
    void pageDecodeSizeFollowsTheFittedSides()
    {
        QCOMPARE(PageDecodeSize({800, 20000}, {1200, 0}), QSize(800, 20000));
        QCOMPARE(PageDecodeSize({2400, 12000}, {1200, 0}), QSize(1200, 6000));
        QCOMPARE(PageDecodeSize({2400, 1200}, {0, 600}), QSize(1200, 600));
        QCOMPARE(PageDecodeSize({2400, 1200}, {600, 600}), QSize(600, 300));
        const auto Strip = PageDecodeSize({4000, 60000}, {4000, 0});
        QVERIFY(qint64(Strip.width()) * Strip.height() < 49 * 1024 * 1024 && Strip.width() > 1700);
        QVERIFY(PageDecodeSize({}, {1200, 0}).isEmpty());
    }
    void workspaceModeCommandsPreserveOriginal()
    {
        QTemporaryDir Root;
        Fixture(Root.filePath("book"));
        DocumentWorkspaceWidget W(Root.filePath("recovery"));
        W.resize(700, 600);
        W.show();
        auto Reply = W.Handle({{"action", "open"}, {"path", Root.filePath("book/1.png")}});
        QVERIFY(!Reply.contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Document(W)["lifecycle"] == "ready", 20000);
        const auto Id = Document(W)["documentId"].toString();
        auto Mode = W.Handle({{"action", "reading.mode"}, {"mode", 2}, {"documentId", Id}});
        QVERIFY2(!Mode.contains("error"), qPrintable(Mode["error"].toString()));
        QTRY_COMPARE_WITH_TIMEOUT(Document(W)["view"].toObject()["reading"].toObject()["pageCount"].toInt(), 3, 20000);
        W.Handle({{"action", "reading.page"}, {"page", 2}, {"documentId", Id}});
        QVERIFY(!Document(W)["dirty"].toBool());
        QVERIFY(!Document(W)["view"].toObject()["reading"].toObject().isEmpty());
        W.Handle({{"action", "cancel"}, {"documentId", Id}});
    }
};
int main(int Argc, char **Argv)
{
    QApplication App(Argc, Argv);
    if (App.arguments().contains("--probe-dpr")) {
        std::cout << App.primaryScreen()->devicePixelRatio() << std::endl; return 0;
    }
    ImageReadingTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstImageReading.moc"
