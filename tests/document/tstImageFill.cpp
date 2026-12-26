#include "stdafx.h"
#include "UniqueLibs/document/imageFill.hpp"
/// 모듈
#include "UniqueLibs/document/imageUpscaler.hpp"
#include "UniqueLibs/document/imageUpscaleRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QScopeGuard>
#include <QColorSpace>
#include <QTemporaryDir>
#include <algorithm>
#include <limits>

using namespace hc::document;
namespace
{
    ImageFillHole Hole(QRect Box, uchar Level = 255)
    {
        QImage Mask(Box.size(), QImage::Format_Grayscale8);
        Mask.fill(Level);
        return {Box, Mask};
    }
    void Red(std::span<const float>, std::span<const float>, std::span<float> Output)
    {
        std::fill_n(Output.begin(), Output.size() / 3, 1.f);
    }
}
class ImageFillTests : public QObject
{
    Q_OBJECT
    QTemporaryDir root_;
    QByteArray device_ = qgetenv("HC_IMAGE_UPSCALE_DEVICE");
private slots:
    void initTestCase()
    {
        QVERIFY(root_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", root_.path().toUtf8());
    }
    void cleanup()
    {
        qputenv("HC_IMAGE_UPSCALE_DEVICE", device_);
        qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", root_.path().toUtf8());
    }
    void symmetricBorder()
    {
        QImage Page(3, 2, QImage::Format_RGBA8888);
        Page.fill(Qt::blue);
        Page.setPixelColor(0, 0, Qt::red);
        Page.setPixelColor(2, 1, Qt::green);
        ImageFiller Engine([](auto Image, auto Mask, auto Output) {
            QCOMPARE(Image[0], 1.f);
            QCOMPARE(Image[5], 1.f);
            QCOMPARE(Image[512 * 512 + 2 * 512 + 3], 1.f);
            QCOMPARE(Mask[512 + 2], 1.f);
            QCOMPARE(Mask[2 * 512 + 3], 1.f);
            QCOMPARE(Mask[512 + 4], 0.f);
            Red(Image, Mask, Output);
        });
        const auto Done = Engine.Fill(Page, {Hole({2, 1, 1, 1}, 1)}, {}, {});
        QCOMPARE(Done.tiles_, 1);
        Page.setPixelColor(2, 1, Qt::red);
        QCOMPARE(Done.image_, Page);
    }
    void jpegGrayAndTint()
    {
        ImageFiller Engine(Red);
        QImage Page(110, 100, QImage::Format_RGB32);
        for (int Spread : {3, 4, 5, 9}) {
            Page.fill(QColor(230, 230, 230 - Spread));
            const auto Pixel = Engine.Fill(Page, {Hole({20, 20, 8, 8})}, {}, {}).image_.pixelColor(23, 23);
            QCOMPARE(Pixel.red() == Pixel.blue(), Spread <= 4);
        }
        Page.fill(QColor(230, 228, 227));
        for (int I = 0; I < 110; ++I) {
            Page.setPixelColor(I, 0, QColor(210, 210, 230));
            if (I < 108) continue;
            const auto Pixel = Engine.Fill(Page, {Hole({20, 20, 8, 8})}, {}, {}).image_.pixelColor(23, 23);
            QCOMPARE(Pixel.red() == Pixel.blue(), I == 108);
        }
    }
    void nearAndFar()
    {
        QImage Page(2000, 700, QImage::Format_RGB32);
        Page.fill(Qt::blue);
        int Calls = 0;
        ImageFiller Engine([&](auto Image, auto Mask, auto Output) {
            QCOMPARE(std::count(Mask.begin(), Mask.end(), 1.f), Calls++ ? 100 : 200);
            Red(Image, Mask, Output);
        });
        const auto Done = Engine.Fill(Page, {Hole({0, 0, 10, 10}), Hole({300, 100, 10, 10}), Hole({1990, 690, 10, 10})}, {}, {});
        QCOMPARE(Done.tiles_, 2);
        QCOMPARE(Done.image_.pixelColor(1999, 699), QColor(Qt::red));
        QCOMPARE(Done.image_.pixelColor(200, 200), QColor(Qt::blue));
        QVERIFY(Engine.TileMilliseconds() > 0);
    }
    void overlap()
    {
        QImage Page(896, 512, QImage::Format_RGB32);
        Page.fill(Qt::blue);
        int Calls = 0;
        ImageFiller Engine([&](auto Image, auto Mask, auto Output) {
            if (Calls++) Red(Image, Mask, Output);
        });
        const auto Done = Engine.Fill(Page, {Hole({0, 190, 896, 10})}, {}, {});
        QCOMPARE(Done.tiles_, 2);
        QCOMPARE(Done.image_.pixelColor(0, 190), QColor(Qt::black));
        QCOMPARE(Done.image_.pixelColor(895, 190), QColor(Qt::red));
        QCOMPARE(Done.image_.pixelColor(384, 190).red(), 3); // 1 / (96 + 1)
        QCOMPARE(Done.image_.pixelColor(447, 190).red(), 127); // 64 / (64 + 65)
        QCOMPARE(Done.image_.pixelColor(511, 190).red(), 252);
        QCOMPARE(Done.image_.pixelColor(384, 200), QColor(Qt::blue));
    }
    void unchanged()
    {
        QImage Page(700, 100, QImage::Format_ARGB32_Premultiplied);
        Page.fill(QColor(150, 60, 40, 120));
        Page.setColorSpace(QColorSpace::DisplayP3);
        Page.setDotsPerMeterX(999); Page.setDotsPerMeterY(1111);
        auto Part = Hole({66, 23, 41, 23});
        Part.mask_.setPixel(12, 11, 0);
        ImageFiller Engine(Red);
        const auto Done = Engine.Fill(Page, {Part}, {}, {});
        QCOMPARE(Done.image_.format(), Page.format());
        QCOMPARE(Done.image_.colorSpace(), Page.colorSpace());
        QCOMPARE(Done.image_.dotsPerMeterX(), 999);
        QCOMPARE(Done.image_.dotsPerMeterY(), 1111);
        for (int Y = 0; Y < Page.height(); ++Y) {
            for (int X = 0; X < Page.width(); ++X) {
                const bool Inside = Part.area_.contains(X, Y) && QPoint(X, Y) != QPoint(78, 34);
                QCOMPARE(Done.image_.pixel(X, Y), Inside ? qRgba(120, 0, 0, 120) : Page.pixel(X, Y));
            }
        }
    }
    void paletteAndFloatAlpha()
    {
        QImage Page(3, 3, QImage::Format_Indexed8);
        Page.setColorTable({qRgba(0, 0, 255, 92), qRgb(255, 0, 0), qRgba(240, 0, 0, 92)});
        Page.fill(0);
        ImageFiller Engine(Red);
        const auto Holes = QList{Hole({1, 1, 1, 1})};
        auto Done = Engine.Fill(Page, Holes, {}, {});
        QCOMPARE(Done.image_.colorTable(), Page.colorTable());
        QCOMPARE(Done.image_.pixelIndex(1, 1), 2);
        QCOMPARE(Done.image_.pixelIndex(0, 1), 0);
        auto Float = Page.convertToFormat(QImage::Format_RGBA32FPx4);
        reinterpret_cast<float*>(Float.scanLine(1))[7] = .12345678f;
        Done = Engine.Fill(Float, Holes, {}, {});
        QVERIFY(!Done.image_.isNull());
        QVERIFY(reinterpret_cast<const float*>(Done.image_.constScanLine(1))[7] == .12345678f);
        QCOMPARE(Done.image_.pixelColor(1, 1).red(), 255);
    }
    void gray()
    {
        QImage Page(800, 120, QImage::Format_RGB32);
        Page.fill(Qt::white);
        Page.setPixelColor(100, 50, Qt::green);
        // 구멍을 뺀 42,839화소 중 428개까지는 색 잡음이다. 256화소 밖은 세지 않는다.
        for (int I = 0; I < 428; ++I) Page.setPixelColor(I % 214, I / 214, Qt::blue);
        Page.setPixelColor(357, 50, Qt::blue);
        ImageFiller Engine(Red);
        const auto Holes = QList{Hole({100, 50, 1, 1})};
        auto Done = Engine.Fill(Page, Holes, {}, {});
        QCOMPARE(Done.image_.pixelColor(100, 50), QColor(76, 76, 76));
        Page.setPixelColor(356, 50, Qt::blue);
        Done = Engine.Fill(Page, Holes, {}, {});
        QCOMPARE(Done.image_.pixelColor(100, 50), QColor(Qt::red));
        auto Gray = Page.convertToFormat(QImage::Format_Grayscale8);
        Gray.setColorSpace(QColorSpace(QPointF(.3127, .329), QColorSpace::TransferFunction::SRgb));
        Done = Engine.Fill(Gray, Holes, {}, {});
        QCOMPARE(Done.image_.format(), Gray.format());
        QCOMPARE(Done.image_.colorSpace(), Gray.colorSpace());
        QCOMPARE(Done.image_.pixelColor(100, 50), QColor(76, 76, 76));
    }
    void limits()
    {
        ImageFiller Engine(Red);
        QImage Page(6000, 20, QImage::Format_RGB32);
        Page.fill(Qt::white);
        QCOMPARE(Engine.Fill(Page, {Hole(Page.rect(), 0)}, {}, {}).image_, Page);
        QCOMPARE(Engine.Fill(Page, {Hole(Page.rect())}, {}, {}).error_, "image-fill-too-large");
        std::stop_source Stop;
        ImageFiller Cancel([&](auto, auto, auto) { Stop.request_stop(); });
        const auto Done = Cancel.Fill(Page, {Hole({0, 0, 820, 20})}, {}, Stop.get_token());
        QVERIFY(Done.image_.isNull());
        QCOMPARE(Done.error_, "image-fill-cancelled");
        QCOMPARE(Engine.Prepare({}, Stop.get_token()), "image-fill-cancelled");
        for (float Bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
            ImageFiller Invalid([Bad](auto, auto, auto Out) { Out.back() = Bad; });
            QCOMPARE(Invalid.Fill(Page, {Hole({0, 0, 1, 1})}, {}, {}).error_, "image-fill-failed");
        }
    }
    void missing()
    {
        qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        const auto Engine = ImageFiller::Shared();
        QCOMPARE(Engine, ImageFiller::Shared());
        QCOMPARE(Engine->Prepare({{}, false}, {}), "image-fill-no-device");
        QCOMPARE(Engine->Prepare({}, {}), "image-fill-model-missing");
        QCOMPARE(Engine->TileMilliseconds(), 0.);
    }
    void model_data()
    {
        QTest::addColumn<QString>("Device");
        QTest::addRow("cpu") << QString();
        for (const auto& Device : ImageUpscaler::Devices()) QTest::addRow("%s", qPrintable(Device.name_)) << Device.id_;
    }
    void model()
    {
        QFETCH(QString, Device);
        const auto Cache = qEnvironmentVariable("HC_IMAGE_UPSCALE_DEPS", QStringLiteral(HC_IMAGE_UPSCALE_DEPS));
        const auto Copy = QDir(Cache).filePath("lama-manga-b55497aa.onnx");
        if (!QFile::exists(Copy)) QSKIP("HC_IMAGE_UPSCALE_DEPS has no LaMa model.");
        if (Device.isEmpty()) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        const ImageFillOptions Options{Device, Device.isEmpty()};
        ImageFiller Engine;
        QCOMPARE(Engine.Prepare(Options, {}), "image-fill-model-missing");
        QVERIFY(QDir().mkpath(ImageUpscaleRuntime::FillModelDirectory()));
        const auto Model = QDir(ImageUpscaleRuntime::FillModelDirectory()).filePath("lama-manga.onnx");
        QVERIFY(QFile::copy(Copy, Model));
        if (Device.isEmpty()) QCOMPARE(Engine.Prepare(Options, {}), "image-fill-engine-missing");
        qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", HC_UPSCALE_RUNTIME);
        QVERIFY(QDir().mkpath(ImageUpscaleRuntime::Directory()));
        const auto Sources = QStringLiteral(HC_UPSCALE_LIBRARIES).split('|');
        for (const auto& File : ImageUpscaleRuntime::Files()) {
            const auto Target = QDir(ImageUpscaleRuntime::Directory()).filePath(File.name_);
            for (const auto& Source : Sources) if (!QFile::exists(Target)) QFile::copy(Source + File.name_, Target);
            QVERIFY2(QFile::exists(Target), qPrintable(File.name_));
        }
        QVERIFY(QDir().mkpath(ImageUpscaleRuntime::FillModelDirectory()));
        const auto Temporary = QDir(ImageUpscaleRuntime::FillModelDirectory()).filePath("lama-manga.onnx");
        QVERIFY(QFile::rename(Model, Temporary));
        const auto Remove = qScopeGuard([&] { QFile::remove(Temporary); });
        QCOMPARE(Engine.Prepare(Options, {}), QString());
        QVERIFY(QFile::remove(Temporary));
        QCOMPARE(Engine.Prepare(Options, {}), QString());
        qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", root_.path().toUtf8());
        QImage Page(512, 512, QImage::Format_RGB32);
        const QRect Area(248, 250, 16, 12);
        for (int Y = 0; Y < 512; ++Y) {
            for (int X = 0; X < 512; ++X) {
                const int V = Area.contains(X, Y) ? 128 : std::abs(X - Y) < 3 ? 0 : ((X + Y) % 10 < 4 && (X - Y + 1024) % 10 < 4) ? 95 : 255;
                Page.setPixel(X, Y, qRgb(V, V, V));
            }
        }
        const auto Done = Engine.Fill(Page, {Hole(Area)}, Options, {});
        QCOMPARE(Done.error_, QString());
        QCOMPARE(Done.tiles_, 1);
        // 같은 선화와 망점을 engines.inpaint 의 원본 CPU 모델로 채운 구멍 전체( 행 우선 ).
        const auto Reference = QByteArray::fromHex(
            "1b00000014f5fffefffffff3f1fcfefbec2400000016e8ffffffff6baefffcff"
            "fbbe0100000028fcffffda39d0fffdfbfffddc0c00000041f8ffefb8e0fff6ff"
            "fffdfef31c00000038fafffeeadafbffffffffffd10a0000003efefffee5fdff"
            "fafffffff87f0000000081fffffef7bafffffffffffb44000000008dfefffe91"
            "fefffffbfffbf4720000000080fdfcaefafdfcf9feeffefc95000000005fd5e0"
            "fefaf7c7f7fefffaf7a70000000053e9e0bd7698f6fffffefffd150000000069");
        QCOMPARE(Reference.size(), Area.width() * Area.height());
        int Largest = 0, At = 0;
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
            for (int X = Area.left(); X <= Area.right(); ++X) {
                const auto Pixel = Done.image_.pixel(X, Y);
                QVERIFY(qIsGray(Pixel));
                Largest = std::max(Largest, std::abs(qRed(Pixel) - uchar(Reference[At++])));
            }
        }
        QCOMPARE(Engine.Slow(), Device.isEmpty()); // 준비 시간이 섞인 첫 조각만으로 그래픽 장치를 느리다고 보지 않는다.
        qInfo() << Device << "largest" << Largest << "ms" << Done.milliseconds_;
        QVERIFY(Largest <= 1); // 두 GPU 와 CPU 에서 0. 반올림 경계의 차이만 허용한다.
    }
};
QTEST_GUILESS_MAIN(ImageFillTests)
#include "tstImageFill.moc"
