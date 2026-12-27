#define NOMINMAX
#include <QtTest>
#include <QAction>
#include <QCheckBox>
#include <QColorSpace>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fmwidgets/SegmentedControl.h>
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "UniqueLibs/document/documentStatusBar.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/imageAdjustment.hpp"
#include "UniqueLibs/document/imageBook.hpp"
#include "UniqueLibs/document/imageExport.hpp"
#include "UniqueLibs/document/imageExportDialog.hpp"
#include "UniqueLibs/document/imageExportPicker.hpp"
#include "UniqueLibs/document/imageQuality.hpp"
#include "UniqueLibs/document/imageQualityPanel.hpp"
#include "UniqueLibs/document/imageReadingView.hpp"
#include "UniqueLibs/document/imageResampler.hpp"
#include "UniqueLibs/document/imageUpscaler.hpp"
#include "core/AppSettings.h"
#include "image/QImageView.h"
using namespace hc::document;
namespace
{
    QImage Flat(QColor Color, QSize Size)
    {
        QImage Image(Size, QImage::Format_RGBA8888);
        Image.fill(Color);
        return Image;
    }
    // 가는 선 · 넓은 색 · 완만한 변화가 함께 있는 그림
    QImage Drawing(QSize Size)
    {
        QImage Image(Size, QImage::Format_RGB32);
        for (int Y = 0; Y < Size.height(); ++Y)
            for (int X = 0; X < Size.width(); ++X)
                Image.setPixel(X, Y, qRgb(200 + int(40 * std::sin(X / 17.)), 190 + int(40 * std::cos(Y / 13.)), 215 - int(30 * std::sin((X + Y) / 23.))));
        QPainter Pen(&Image);
        for (int I = 0; I < Size.width() / 40 + 1; ++I) {
            Pen.setPen(QPen(QColor(20, 30, 60), 1 + I % 3));
            Pen.drawEllipse(QPoint(I * 40 + 14, Size.height() / 2 + I % 5 * 9 - 18), 12 + I % 4, 16);
            Pen.drawLine(I * 40, 0, I * 40 + 60, Size.height());
        }
        return Image;
    }
    int Largest(const QImage& Left, const QImage& Right)
    {
        if (Left.size() != Right.size() || Left.isNull()) return 999;
        const auto A = Left.convertToFormat(QImage::Format_RGBA8888), B = Right.convertToFormat(QImage::Format_RGBA8888);
        int Result = 0;
        for (int Y = 0; Y < A.height(); ++Y)
            for (int X = 0; X < A.width() * 4; ++X) Result = std::max(Result, std::abs(A.constScanLine(Y)[X] - B.constScanLine(Y)[X]));
        return Result;
    }
    double Average(const QImage& Left, const QImage& Right)
    {
        const auto A = Left.convertToFormat(QImage::Format_RGBA8888), B = Right.convertToFormat(QImage::Format_RGBA8888);
        qint64 Sum = 0;
        for (int Y = 0; Y < A.height(); ++Y)
            for (int X = 0; X < A.width() * 4; ++X) Sum += std::abs(A.constScanLine(Y)[X] - B.constScanLine(Y)[X]);
        return double(Sum) / (qint64(A.width()) * A.height() * 4);
    }
    ImageRenderRequest Request(const QImage& Source, QSize Output, const QString& Filter)
    {
        ImageRenderRequest Result;
        Result.source_ = Source; Result.sourceRect_ = Source.rect(); Result.outputSize_ = Output; Result.filter_ = Filter;
        Result.sourceToOutput_ = QTransform::fromScale(double(Output.width()) / Source.width(), double(Output.height()) / Source.height());
        return Result;
    }
    ImageExportSource FromImage(const QImage& Image, const QString& Name, int Number = 1)
    {
        ImageExportSource Source;
        Source.name_ = Name; Source.number_ = Number;
        Source.read_ = [Image](std::stop_token) { return ImageExportRead{Image, {}}; };
        return Source;
    }
    ImageExportOptions Plain(const QString& Folder)
    {
        auto Options = ImageExportOptions::FromJson({});
        Options.model_ = QStringLiteral("none"); Options.folder_ = Folder; Options.name_ = QStringLiteral("{이름}");
        return Options;
    }
    QJsonObject Document(const DocumentWorkspaceWidget& Workspace)
    {
        const auto Documents = Workspace.Snapshot()["documents"].toArray();
        return Documents.isEmpty() ? QJsonObject{} : Documents.first().toObject();
    }
    // 눈으로 볼 그림. 환경 변수가 없으면 남기지 않는다.
    void Shot(QWidget* Widget, const QString& Name)
    {
        const auto Folder = qEnvironmentVariable("HC_QUALITY_SHOTS");
        if (!Folder.isEmpty()) Widget->grab().save(Folder + '/' + Name + ".png");
    }
}
class ImageQualityTests : public QObject
{
    Q_OBJECT
    QTemporaryDir settings_;
    QByteArray device_;
    bool run(ImageExportJob& Job, int Limit = 60000)
    {
        QSignalSpy Done(&Job, &ImageExportJob::Finished);
        Job.Start();
        return Done.count() || Done.wait(Limit);
    }
private slots:
    void initTestCase()
    {
        QVERIFY(settings_.isValid());
        qApp->setProperty("documentViewsConfigDir", settings_.path());
        device_ = qgetenv("HC_IMAGE_UPSCALE_DEVICE");
        // waifu2x 의 엔진. 제품은 내려받지만 시험은 빌드가 확인한 파일을 쓴다. 다른 컴퓨터에서는 폴더를 환경 변수로 준다.
        if (!qEnvironmentVariableIsSet("HC_IMAGE_UPSCALE_RUNTIME_DIR")) {
            qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", HC_UPSCALE_RUNTIME);
            QVERIFY(QDir().mkpath(ImageUpscaleRuntime::Directory()));
            const auto Sources = QStringLiteral(HC_UPSCALE_LIBRARIES).split('|');
            for (const auto& File : ImageUpscaleRuntime::Files()) {
                const auto Target = QDir(ImageUpscaleRuntime::Directory()).filePath(File.name_);
                for (const auto& Source : Sources) if (!QFile::exists(Target)) QFile::copy(Source + File.name_, Target);
                QVERIFY2(QFile::exists(Target), qPrintable(File.name_));
            }
        }
        QCOMPARE(ImageUpscaleRuntime::Instance().Current(), ImageUpscaleRuntime::State::Ready);
    }
    void cleanup()
    {
        // 한 시험이 바꾼 설정이 다음 시험에 남지 않게 한다.
        AppSettings Settings;
        Settings.remove(QStringLiteral("imageView/upscale"));
        Settings.remove(QStringLiteral("imageView/export"));
        Settings.remove(QStringLiteral("imageView/adjustmentPresets"));
        Settings.sync();
        ImageUpscaleSettings::Instance().Reload();
        ReloadImageAdjustmentPresets();
        if (device_.isEmpty()) qunsetenv("HC_IMAGE_UPSCALE_DEVICE"); else qputenv("HC_IMAGE_UPSCALE_DEVICE", device_);
    }

    void adjustmentValues()
    {
        const auto Source = Drawing({90, 70}).convertToFormat(QImage::Format_RGBA8888);
        auto Image = Source;
        ImageAdjustment{}.Apply(Image, 1);
        QCOMPARE(Image, Source);
        const auto Applied = [](QColor Color, const std::function<void(ImageAdjustment&)>& Edit) {
            ImageAdjustment Value; Edit(Value);
            auto Image = Flat(Color, {8, 8}); Value.Apply(Image, 1);
            return Image.pixelColor(4, 4);
        };
        // 밝기와 대비는 0을 가운데 두고 양쪽으로 같은 세기로 움직인다. 대비는 중간 회색을 지킨다.
        QCOMPARE(Applied(QColor(100, 100, 100), [](auto& V) { V.brightness_ = 20; }).red(), 126);
        QCOMPARE(Applied(QColor(100, 100, 100), [](auto& V) { V.brightness_ = -20; }).red(), 75);
        QVERIFY(std::abs(Applied(QColor(128, 128, 128), [](auto& V) { V.contrast_ = 80; }).red() - 128) <= 1);
        QVERIFY(Applied(QColor(180, 180, 180), [](auto& V) { V.contrast_ = 40; }).red() > 180);
        QVERIFY(Applied(QColor(80, 80, 80), [](auto& V) { V.contrast_ = 40; }).red() < 80);
        QVERIFY(Applied(QColor(80, 80, 80), [](auto& V) { V.gamma_ = 2; }).red() > 80);
        QCOMPARE(Applied(QColor(10, 60, 250), [](auto& V) { V.invert_ = true; }), QColor(245, 195, 5));
        const auto Gray = Applied(QColor(200, 80, 20), [](auto& V) { V.grayscale_ = true; });
        QVERIFY(Gray.red() == Gray.green() && Gray.green() == Gray.blue());
        QCOMPARE(Applied(QColor(200, 80, 20, 90), [](auto& V) { V.contrast_ = 50; V.sharpness_ = 80; }).alpha(), 90);
    }
    void sharpeningActsOnEdges()
    {
        // 고른 면은 그대로, 경계는 세기에 따라 뚜렷해지고, 경계값보다 작은 차이는 건드리지 않는다.
        QImage Edge(60, 30, QImage::Format_RGBA8888);
        Edge.fill(QColor(100, 100, 100));
        QPainter(&Edge).fillRect(30, 0, 30, 30, QColor(160, 160, 160));
        const auto Step = [&](double Amount, double Radius, double Threshold, const QImage& Source) {
            ImageAdjustment Value; Value.sharpness_ = Amount; Value.radius_ = Radius; Value.threshold_ = Threshold;
            auto Image = Source; Value.Apply(Image, 1);
            return Image;
        };
        const auto Soft = Step(30, 1, 0, Edge), Strong = Step(90, 1, 0, Edge);
        QCOMPARE(Soft.pixelColor(5, 15).red(), 100);
        QCOMPARE(Soft.pixelColor(55, 15).red(), 160);
        const auto Rise = [](const QImage& Image) { return Image.pixelColor(30, 15).red() - Image.pixelColor(29, 15).red(); };
        QVERIFY(Rise(Soft) > 60);
        QVERIFY(Rise(Strong) > Rise(Soft) + 20);
        // 반경이 크면 더 먼 화소까지 바뀐다.
        QCOMPARE(Step(60, .5, 0, Edge).pixelColor(26, 15).red(), 100);
        QVERIFY(Step(60, 3, 0, Edge).pixelColor(26, 15).red() < 100);
        auto Noise = Flat(QColor(120, 120, 120), {40, 40});
        for (int Y = 0; Y < 40; ++Y) for (int X = (Y & 1); X < 40; X += 2) Noise.setPixelColor(X, Y, QColor(124, 124, 124));
        QCOMPARE(Step(80, 1, 6, Noise), Noise);
        QVERIFY(Largest(Step(80, 1, 0, Noise), Noise) > 1);
        // 색이 다른 두 면의 경계에서도 색이 물들지 않는다: 세 색이 같은 만큼 움직인다.
        QImage Color(40, 20, QImage::Format_RGBA8888);
        Color.fill(QColor(150, 90, 90));
        QPainter(&Color).fillRect(20, 0, 20, 20, QColor(180, 120, 120));
        const auto Sharp = Step(80, 1, 0, Color).pixelColor(20, 10);
        QVERIFY(Sharp.red() > 180);
        QVERIFY(std::abs((Sharp.red() - 180) - (Sharp.green() - 120)) <= 1);
    }
    void adjustmentTilesMatchWhole()
    {
        const auto Source = Drawing({260, 190}).convertToFormat(QImage::Format_RGBA8888);
        ImageAdjustment Value; Value.sharpness_ = 70; Value.radius_ = 2.5; Value.contrast_ = 25; Value.gamma_ = .8;
        for (const double Scale : {.4, 1., 3.}) {
            auto Whole = Source; Value.Apply(Whole, Scale);
            auto Fast = Source; Value.Apply(Fast, Scale, true);
            QCOMPARE(Fast, Whole);
            const int Halo = Value.Halo(Scale);
            for (const QRect Tile : {QRect(0, 0, 100, 90), QRect(100, 40, 97, 101), QRect(170, 120, 90, 70)}) {
                const auto Area = Tile.adjusted(-Halo, -Halo, Halo, Halo).intersected(Source.rect());
                auto Part = Source.copy(Area); Value.Apply(Part, Scale);
                QCOMPARE(Part.copy(Tile.translated(-Area.topLeft())), Whole.copy(Tile));
            }
        }
        // 큰 그림은 512줄씩 나눠 계산한다. 나눈 자리에 이음매가 없어야 한다.
        const auto Tall = Drawing({90, 1300}).convertToFormat(QImage::Format_RGBA8888);
        auto Whole = Tall; Value.Apply(Whole, 1);
        auto Fast = Tall; Value.Apply(Fast, 1, true);
        QCOMPARE(Fast, Whole);
        const int Halo = Value.Halo(1);
        for (int Top = 0; Top < Tall.height(); Top += 170) {
            const auto Tile = QRect(0, Top, 90, 170).intersected(Tall.rect()), Area = Tile.adjusted(0, -Halo, 0, Halo).intersected(Tall.rect());
            auto Part = Tall.copy(Area); Value.Apply(Part, 1);
            QCOMPARE(Part.copy(Tile.translated(-Area.topLeft())), Whole.copy(Tile));
        }
        std::stop_source Stop; Stop.request_stop();
        auto Stopped = Tall; Value.Apply(Stopped, 1, false, Stop.get_token());
        QCOMPARE(Stopped, Tall);
    }
    void oldReadingValuesKeepTheirStrength()
    {
        const auto Old = ImageAdjustment::FromLegacy({{"brightness", .05}, {"contrast", 1.12}, {"gamma", .85}, {"sharpness", .5}, {"grayscale", true}});
        QCOMPARE(Old.brightness_, 10.); QCOMPARE(Old.contrast_, 10.); QCOMPARE(Old.gamma_, .85); QCOMPARE(Old.sharpness_, 30.); QVERIFY(Old.grayscale_);
        QCOMPARE(ImageAdjustment::FromLegacy({}), ImageAdjustment{});
        // 옛 계산: ((v - .5) * 대비 + .5 + 밝기) ^ (1 / 감마)
        for (const double Contrast : {.5, 1.12, 2.}) for (const double Brightness : {-.2, .05}) {
            auto Value = ImageAdjustment::FromLegacy({{"brightness", Brightness}, {"contrast", Contrast}, {"gamma", 1.4}});
            for (const int Tone : {30, 128, 220}) {
                auto Image = Flat(QColor(Tone, Tone, Tone), {4, 4}); Value.Apply(Image, 1);
                const double Before = std::pow(std::clamp((Tone / 255. - .5) * Contrast + .5 + Brightness, 0., 1.), 1 / 1.4) * 255;
                QVERIFY2(std::abs(Image.pixelColor(1, 1).red() - Before) <= 2, qPrintable(QString("%1 %2 %3").arg(Contrast).arg(Brightness).arg(Tone)));
            }
        }
        const auto Wild = ImageAdjustment::FromJson({{"brightness", 9e9}, {"contrast", -900}, {"gamma", 0}, {"radius", 40}});
        QCOMPARE(Wild.brightness_, 100.); QCOMPARE(Wild.contrast_, -100.); QCOMPARE(Wild.gamma_, .2); QCOMPARE(Wild.radius_, 3.);
        QCOMPARE(ImageAdjustment::FromJson(Old.Json()), Old);
    }
    void adjustmentPresets()
    {
        const auto BuiltIn = ImageAdjustmentPresets();
        QCOMPARE(BuiltIn.size(), hc::defaults::edit::ImageAdjustmentPresets().size());
        QCOMPARE(ImageAdjustmentStatus({}), QStringLiteral("보정 없음"));
        QCOMPARE(ImageAdjustmentName(BuiltIn[0].value_), BuiltIn[0].name_);
        ImageAdjustment Mine; Mine.contrast_ = 24;
        QCOMPARE(ImageAdjustmentStatus(Mine), QStringLiteral("보정: 대비 +24"));
        SaveImageAdjustmentPreset(QStringLiteral("내 스캔본"), Mine);
        QCOMPARE(ImageAdjustmentPresets().size(), BuiltIn.size() + 1);
        QCOMPARE(ImageAdjustmentName(Mine), QStringLiteral("내 스캔본"));
        Mine.brightness_ = 5;
        SaveImageAdjustmentPreset(QStringLiteral("내 스캔본"), Mine);
        ReloadImageAdjustmentPresets();
        QCOMPARE(ImageAdjustmentPresets().size(), BuiltIn.size() + 1);
        QCOMPARE(ImageAdjustmentPresets().back().value_, Mine);
        SetUserImageAdjustmentPresets({});
        QCOMPARE(ImageAdjustmentPresets().size(), BuiltIn.size());
    }

    void filtersLookDifferent()
    {
        // 고른 필터가 화면에 나온다: 줄일 때와 키울 때 모두 서로 다른 화소가 된다.
        const auto Source = Drawing({240, 160});
        for (const QSize Size : {QSize(130, 87), QSize(600, 400)}) {
            QList<QImage> Seen;
            for (const auto* Id : {"lanczos3", "mitchellNetravali", "bilinear"}) {
                const auto Image = ResampleImage(Request(Source, Size, QLatin1String(Id))).image_;
                for (const auto& Other : Seen) QVERIFY2(Largest(Image, Other) > 12, Id);
                Seen.append(Image);
            }
        }
        // '픽셀 그대로': 정수배면 화소가 네모로 남고, 새 색이 생기지 않는다.
        const auto Blocks = ResampleImage(Request(Source, Source.size() * 3, "pixels")).image_;
        for (const QPoint At : {QPoint(0, 0), QPoint(37, 51), QPoint(239, 159)})
            for (int Y = 0; Y < 3; ++Y) for (int X = 0; X < 3; ++X) QCOMPARE(Blocks.pixelColor(At * 3 + QPoint(X, Y)).rgb(), Source.pixelColor(At).rgb());
        // 자동: 줄일 때 Lanczos3, 키울 때 Mitchell-Netravali
        QCOMPARE(ImageFilterRegistry::Resolve("auto", QTransform::fromScale(.5, .5)).id_, QStringLiteral("lanczos3"));
        QCOMPARE(ImageFilterRegistry::Resolve("auto", QTransform::fromScale(1.5, 1.5)).id_, QStringLiteral("mitchellNetravali"));
    }

    void upscaleMatchesReference_data()
    {
        QTest::addColumn<QString>("Model");
        QTest::addColumn<bool>("Processor");
        for (const auto& Model : ImageUpscaler::Models()) {
            QTest::addRow("%s-device", qPrintable(Model)) << Model << false;
            QTest::addRow("%s-processor", qPrintable(Model)) << Model << true;
        }
    }
    void upscaleMatchesReference()
    {
        QFETCH(QString, Model);
        QFETCH(bool, Processor);
        if (Processor) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        else if (ImageUpscaler::Devices().isEmpty()) QSKIP("No GPU on this computer.");
        const auto Fixtures = qEnvironmentVariable("HC_UPSCALE_FIXTURES", QStringLiteral(HC_UPSCALE_FIXTURES));
        const QImage Source(Fixtures + "/source.png"), Expected(Fixtures + '/' + Model + "-x2.png");
        QVERIFY(!Source.isNull() && !Expected.isNull());
        const auto Upscaler = ImageUpscaler::Shared();
        const auto Result = Upscaler->Enlarge(Source, {}, {Model, 2, {}, true}, {});
        QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_));
        const int Difference = Largest(Result.image_, Expected);
        const double Mean = Average(Result.image_, Expected);
        qInfo() << Model << "difference: largest" << Difference << "mean" << Mean;
        // GPU 의 waifu2x 는 16비트 실수로 계산한다. 몇 화소가 조금 달라도 평균은 거의 같다.
        QVERIFY(Difference <= (Model == "waifu2x" && !Processor ? 8 : 2));
        QVERIFY(Mean < .25);
    }
    void upscaleScalesAndTiles()
    {
        if (ImageUpscaler::Devices().isEmpty()) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        const auto Upscaler = ImageUpscaler::Shared();
        // 칸( 1072 )의 경계를 지나는 그림을 한 번에 키운 것과, 화면 조각으로 나눠 키운 것이 같다.
        const auto Source = Drawing({1180, 150});
        for (const int Scale : {2, 3, 4}) {
            const ImageUpscaleOptions Options{"anime4k", Scale, {}, true};
            const auto Whole = Upscaler->Enlarge(Source, {}, Options, {});
            QVERIFY2(Whole.error_.isEmpty(), qPrintable(Whole.error_));
            QCOMPARE(Whole.image_.size(), Source.size() * Scale);
            auto Part = Request(Source, Source.size() * Scale, "auto");
            for (const QRect Tile : {QRect(1000 * Scale, 0, 180 * Scale, 150 * Scale), QRect(1071 * Scale, 20, 5 * Scale, 40)}) {
                Part.tile_ = Tile;
                const auto Shown = Upscaler->Render(Part, Options);
                QVERIFY2(Shown.error_.isEmpty(), qPrintable(Shown.error_));
                QVERIFY2(Largest(Shown.image_, Whole.image_.copy(Tile)) <= 1, qPrintable(QString::number(Scale)));
            }
            // 이음매: 경계 앞뒤의 변화가 원본을 부드럽게 키웠을 때보다 튀지 않는다.
            const auto Region = Upscaler->Enlarge(Source, QRect(1040, 0, 100, 150), Options, {});
            QVERIFY(Largest(Region.image_, Whole.image_.copy(1040 * Scale, 0, 100 * Scale, 150 * Scale)) <= 2);
            // 전체 색은 그대로다.
            const auto Before = Source.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0);
            const auto After = Whole.image_.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0);
            QVERIFY(std::abs(Before.red() - After.red()) <= 3 && std::abs(Before.green() - After.green()) <= 3 && std::abs(Before.blue() - After.blue()) <= 3);
        }
        // 화면 크기에 맞추는 필터는 키운 그림 위에서 돈다.
        const auto Fitted = Upscaler->Render(Request(Source, {2000, 254}, "lanczos3"), {"anime4k", 3, {}, true});
        QVERIFY(Fitted.error_.isEmpty());
        QCOMPARE(Fitted.image_.size(), QSize(2000, 254));
    }
    void upscaleKeepsAlphaAndColor()
    {
        if (ImageUpscaler::Devices().isEmpty()) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        auto Source = Drawing({64, 48}).convertToFormat(QImage::Format_ARGB32);
        for (int Y = 0; Y < 48; ++Y) for (int X = 32; X < 64; ++X) Source.setPixel(X, Y, Source.pixel(X, Y) & 0x00ffffff);
        Source.setColorSpace(QColorSpace::DisplayP3);
        const auto Result = ImageUpscaler::Shared()->Enlarge(Source, {}, {"anime4k", 3, {}, true}, {});
        QVERIFY2(Result.error_.isEmpty(), qPrintable(Result.error_));
        QCOMPARE(Result.image_.pixelColor(20, 60).alpha(), 255);
        QCOMPARE(Result.image_.pixelColor(170, 60).alpha(), 0);
        QCOMPARE(Result.image_.colorSpace(), QColorSpace(QColorSpace::DisplayP3));
    }
    void upscaleWithoutDevice()
    {
        qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        const auto Upscaler = ImageUpscaler::Shared();
        QVERIFY(ImageUpscaler::Devices().isEmpty());
        const auto Shown = Upscaler->Render(Request(Drawing({60, 40}), {180, 120}, "auto"), {"anime4k", 3, {}, false});
        QCOMPARE(Shown.error_, QStringLiteral("image-upscale-no-device"));
        QCOMPARE(ImageUpscaleErrorState(Shown.error_), ImageUpscaleState::NoDevice);
    }
    void upscaleStops()
    {
        if (ImageUpscaler::Devices().isEmpty()) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        std::stop_source Stop; Stop.request_stop();
        const auto Result = ImageUpscaler::Shared()->Enlarge(Drawing({300, 200}), {}, {"anime4k", 2, {}, true}, Stop.get_token());
        QCOMPARE(Result.error_, QStringLiteral("image-upscale-cancelled"));
    }

    void pageNumbers()
    {
        QCOMPARE(ParseImagePages("3-8, 12", 48), (QList<int>{2, 3, 4, 5, 6, 7, 11}));
        QCOMPARE(ParseImagePages(" 5 , 1~2,5 ", 9), (QList<int>{0, 1, 4}));
        for (const auto* Wrong : {"", "0", "8-3", "49", "3-", "a", "1,,2", "99999999999", "-3"}) QVERIFY2(ParseImagePages(QLatin1String(Wrong), 48).isEmpty(), Wrong);
        QCOMPARE(FormatImagePages({11, 2, 3, 4, 5, 5, 6, 7}), QStringLiteral("3-8, 12"));
        QCOMPARE(FormatImagePages({}), QString());
    }
    void exportSizesAndNames()
    {
        auto Options = ImageExportOptions::FromJson({{"model", "anime4k"}, {"scale", 3}});
        const QSize Page(800, 1200);
        QCOMPARE(Options.OutputSize(Page), QSize(2400, 3600));
        Options.size_ = "width"; Options.width_ = 1600; QCOMPARE(Options.OutputSize(Page), QSize(1600, 2400));
        Options.size_ = "height"; Options.height_ = 600; QCOMPARE(Options.OutputSize(Page), QSize(400, 600));
        Options.size_ = "box"; Options.width_ = 1000; Options.height_ = 1000; QCOMPARE(Options.OutputSize(Page), QSize(667, 1000));
        Options.size_ = "original"; QCOMPARE(Options.OutputSize(Page), Page); QVERIFY(Options.Enlarges());
        QCOMPARE(Options.FileName("001", 7, 48, Page), QStringLiteral("001_x1"));
        QCOMPARE(ImageExportOptions::FromJson(Options.Json()).size_, QStringLiteral("original"));
        QVERIFY(!Options.NeedsFill()); Options.watermark_ = true; QVERIFY(Options.NeedsFill()); Options.aiFill_ = false; QVERIFY(!Options.NeedsFill());
        QCOMPARE(ImageExportOptions::FromJson(Options.Json()).Json(), Options.Json());
        Options.size_ = "percent"; Options.percent_ = 150; QCOMPARE(Options.OutputSize(Page), QSize(1200, 1800));
        QCOMPARE(Options.FileName("001", 7, 48, Page), QStringLiteral("001_x1.5"));
        Options.name_ = "{번호} {이름}:?"; QCOMPARE(Options.FileName("a", 7, 48, Page), QStringLiteral("007 a__"));
        Options.name_ = "CON"; QCOMPARE(Options.FileName("a", 1, 1, Page), QStringLiteral("_CON"));
        Options.percent_ = 0; QCOMPARE(Options.Problem(Page), QStringLiteral("image-export-number"));
        Options.size_ = "width"; Options.width_ = 65501; Options.model_ = "none"; QCOMPARE(Options.Problem({100, 100}), QStringLiteral("image-export-side"));
        Options.width_ = 17000; Options.format_ = "webp"; QCOMPARE(Options.Problem({100, 1}), QStringLiteral("image-export-side"));
        Options.format_ = "png"; QVERIFY(Options.Problem({100, 1}).isEmpty());
        Options.model_ = "anime4k"; Options.scale_ = 4; QCOMPARE(Options.Problem({7000, 7000}), QStringLiteral("image-export-pixels"));
        const auto Bad = ImageExportOptions::FromJson({{"model", "x"}, {"scale", 9}, {"format", 3}, {"quality", 500}});
        QCOMPARE(Bad.model_, QStringLiteral("anime4k")); QCOMPARE(Bad.scale_, 4); QCOMPARE(Bad.format_, QStringLiteral("png")); QCOMPARE(Bad.quality_, 100);
        Bad.Store();
        QCOMPARE(ImageExportOptions::Load().Json(), Bad.Json());
    }
    void previewIsTheSavedPicture_data()
    {
        QTest::addColumn<QString>("Model");
        QTest::addColumn<QString>("Size");
        QTest::newRow("filter") << "none" << "percent";
        QTest::newRow("ai-scale") << "anime4k" << "scale";
        QTest::newRow("ai-width") << "anime4k" << "width";
        QTest::newRow("ai-original") << "anime4k" << "original";
    }
    void previewIsTheSavedPicture()
    {
        QFETCH(QString, Model);
        QFETCH(QString, Size);
        if (ImageUpscaler::Devices().isEmpty()) qputenv("HC_IMAGE_UPSCALE_DEVICE", "none");
        const auto Source = Drawing({220, 160});
        auto Options = ImageExportOptions::FromJson({{"model", Model}, {"scale", 2}, {"size", Size}, {"width", 700}, {"percent", 150}});
        ImageAdjustment Adjustment; Adjustment.contrast_ = 20; Adjustment.sharpness_ = 50;
        const auto Upscaler = ImageUpscaler::Shared();
        const auto Whole = RenderImageExport(*Upscaler, Source, Options, Adjustment, {});
        QVERIFY2(Whole.error_.isEmpty(), qPrintable(Whole.error_));
        QCOMPARE(Whole.image_.size(), Options.OutputSize(Source.size()));
        const auto Area = QRect(60, 40, 210, 130).intersected({QPoint(), Whole.image_.size()});
        const auto Part = RenderImageExportPart(*Upscaler, Source, Area, Options, Adjustment, {});
        QVERIFY2(Part.error_.isEmpty(), qPrintable(Part.error_));
        QCOMPARE(Part.image_.size(), Area.size());
        QVERIFY(Largest(Part.image_, Whole.image_.copy(Area)) <= 1);
        Options.adjust_ = false;
        QVERIFY(Largest(RenderImageExport(*Upscaler, Source, Options, Adjustment, {}).image_, Whole.image_) > 5);
    }
    void originalSizeGoesThroughTheEngine()
    {
        // 원본 크기로 저장해도 AI 가 키운 화소를 줄인 것이어야 한다. AI 를 쓰지 않으면 원본 그대로다.
        const auto Source = Drawing({220, 160});
        const auto Upscaler = ImageUpscaler::Shared();
        auto Options = ImageExportOptions::FromJson({{"model", "none"}, {"size", "original"}, {"adjust", false}});
        const auto Same = RenderImageExport(*Upscaler, Source, Options, {}, {});
        QCOMPARE(Same.image_.size(), Source.size()); QCOMPARE(Largest(Same.image_, Source), 0);
        if (ImageUpscaler::Devices().isEmpty()) QSKIP("No graphics device");
        Options.model_ = "anime4k"; Options.scale_ = 3;
        const auto Small = RenderImageExport(*Upscaler, Source, Options, {}, {});
        QVERIFY2(Small.error_.isEmpty(), qPrintable(Small.error_));
        QCOMPARE(Small.image_.size(), Source.size());
        QVERIFY(Largest(Small.image_, Source) > 3);
        QVERIFY(Average(Small.image_, Source) < 12); // 같은 그림이다
    }
    void originalSizeIsOfferedOnce()
    {
        // 키우지 않으면 '키운 크기'와 '원본 크기'가 같은 뜻이므로 하나만 보인다. 고른 값은 바뀌지 않는다.
        ImageExportInput Input;
        Input.title_ = "그림"; Input.folder_ = QDir::tempPath();
        Input.now_ << FromImage(Drawing({90, 60}), "그림");
        ImageExportDialog Dialog(Input, nullptr);
        Dialog.show();
        auto* Model = Dialog.findChild<QComboBox*>("imageExport.model"); auto* Size = Dialog.findChild<QComboBox*>("imageExport.size");
        auto* Facts = Dialog.findChild<QLabel*>("imageExport.facts"); QVERIFY(Model && Size && Facts);
        QVERIFY(!Dialog.findChild<QCheckBox*>("imageExport.watermark")); // 만화 · 웹툰에만 있다
        const auto Offered = [&] {
            const auto* View = qobject_cast<QListView*>(Size->view());
            QStringList Result;
            for (int Row = 0; Row < Size->count(); ++Row)
                if (!View->isRowHidden(Row) && (Size->model()->flags(Size->model()->index(Row, 0)) & Qt::ItemIsEnabled)) Result << Size->itemText(Row);
            return Result.mid(0, Result.size() - 4); // 뒤의 넷은 늘 같다
        };
        for (const auto* Id : {"original", "scale"}) {
            Model->setCurrentIndex(Model->findData("anime4k"));
            QCOMPARE(Offered(), (QStringList{"키운 크기 그대로", "원본 크기 (키운 뒤 줄이기)"}));
            Size->setCurrentIndex(Size->findData(QLatin1String(Id)));
            QTRY_VERIFY(Facts->text().contains(QLatin1String(Id) == QLatin1String("original") ? "저장 90 × 60" : "저장 270 × 180"));
            Model->setCurrentIndex(Model->findData("none"));
            QCOMPARE(Offered(), QStringList{"원본 크기 그대로"});
            QCOMPARE(Dialog.Options().size_, QLatin1String(Id)); QCOMPARE(Size->currentText(), QStringLiteral("원본 크기 그대로"));
            QTRY_VERIFY(Facts->text().contains("저장 90 × 60"));
        }
        Model->setCurrentIndex(Model->findData("anime4k")); Size->setCurrentIndex(Size->findData("original"));
        QTRY_VERIFY(!Dialog.findChild<QWidget*>("imageExport.preview")->property("busy").toBool());
        Shot(&Dialog, "export-original");
    }
    void exportFilesAndConflicts()
    {
        QTemporaryDir Root;
        const auto Original = Root.filePath("1.png");
        const auto Picture = Drawing({80, 60});
        QVERIFY(Picture.save(Original));
        QFile File(Original); QVERIFY(File.open(QIODevice::ReadOnly)); const auto Bytes = File.readAll(); File.close();
        auto Source = FromImage(Picture, "1"); Source.origin_ = Original;
        auto Options = Plain(Root.path());
        {   // 덮어쓰기를 골라도 원본은 바꾸지 않는다.
            Options.conflict_ = "overwrite";
            ImageExportJob Job({Source}, Options, {}, "book"); QVERIFY(run(Job));
            QCOMPARE(Job.Report().saved_, 1); QCOMPARE(Job.Report().files_, QStringList{Root.filePath("1 (2).png")});
            QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Bytes); File.close();
        }
        const auto Folder = Root.filePath("변환/안쪽");
        Options.folder_ = Folder; Options.conflict_ = "number";
        for (const auto* Expected : {"1.png", "1 (2).png"}) {
            ImageExportJob Job({Source}, Options, {}, "book"); QVERIFY(run(Job));
            QCOMPARE(Job.Report().files_, QStringList{Folder + '/' + QLatin1String(Expected)});
            QVERIFY(Largest(QImage(Job.Report().files_.front()), Picture) == 0);
        }
        Options.conflict_ = "skip";
        { ImageExportJob Job({Source}, Options, {}, "book"); QVERIFY(run(Job)); QCOMPARE(Job.Report().skipped_, 1); QCOMPARE(Job.Report().saved_, 0); }
        // 한 작업 안에서 이름이 같으면 덮어쓰기에서도 서로를 지우지 않는다.
        Options.conflict_ = "overwrite"; Options.format_ = "jpeg";
        ImageExportJob Job({Source, Source, Source}, Options, {}, "book"); QVERIFY(run(Job));
        QCOMPARE(Job.Report().saved_, 3);
        QCOMPARE(QDir(Folder).entryList({"*.jpg"}).size(), 3);
        // 일부 실패: 나머지는 저장하고, 실패한 것과 까닭을 남긴다.
        auto Broken = Source; Broken.name_ = "broken"; Broken.read_ = [](std::stop_token) { return ImageExportRead{{}, "image-decode-failed"}; };
        Options.folder_ = Root.filePath("part");
        ImageExportJob Part({Source, Broken, Source}, Options, {}, "book"); QVERIFY(run(Part));
        QCOMPARE(Part.Report().saved_, 2); QCOMPARE(Part.Report().failures_.size(), 1);
        QCOMPARE(Part.Report().failures_[0].item_, 1); QVERIFY(!ImageExportErrorText(Part.Report().failures_[0].error_).isEmpty());
        // 손상된 파일에서 일부만 읽은 것은 저장하되 알린다. 읽다가 난 예외는 그 그림의 실패로 끝난다.
        auto Damaged = Source; Damaged.name_ = "damaged"; Damaged.read_ = [Picture](std::stop_token) { return ImageExportRead{Picture, {}, "partial"}; };
        auto Thrown = Source; Thrown.name_ = "thrown"; Thrown.read_ = [](std::stop_token) -> ImageExportRead { throw std::bad_alloc(); };
        Options.folder_ = Root.filePath("damaged");
        ImageExportJob Warned({Source, Damaged, Thrown}, Options, {}, "book"); QVERIFY(run(Warned));
        QCOMPARE(Warned.Report().saved_, 2); QCOMPARE(Warned.Report().warnings_.size(), 1); QCOMPARE(Warned.Report().warnings_[0].item_, 1);
        QCOMPARE(Warned.Report().failures_.size(), 1); QCOMPARE(Warned.Report().failures_[0].error_, QStringLiteral("image-export-memory"));
        // 쓸 수 없는 폴더
        Options.folder_ = Original + "/x";
        ImageExportJob Wrong({Source}, Options, {}, "book"); QVERIFY(run(Wrong));
        QCOMPARE(Wrong.Report().error_, QStringLiteral("image-export-folder"));
    }
    void exportKeepsOtherPages()
    {
        // 고르지 않은 쪽의 파일 이름과 결과의 이름이 같아도 그 쪽을 덮어쓰지 않는다.
        QTemporaryDir Root;
        for (int Page = 0; Page < 6; ++Page) QVERIFY(Flat(QColor::fromHsv(Page * 40, 200, 200), {40, 60}).save(Root.filePath(QString("%1.png").arg(Page, 3, 10, QChar('0')))));
        const auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        const auto Before = QImage(Root.filePath("004.png"));
        auto Options = Plain(Root.path()); Options.name_ = QStringLiteral("{번호}"); Options.conflict_ = "overwrite"; Options.size_ = "percent"; Options.percent_ = 200;
        ImageExportJob Job({ImageBookExportSource(Book.Value(), 3)}, Options, {}, "book"); QVERIFY(run(Job)); // 넷째 쪽의 이름은 004
        QCOMPARE(Job.Report().files_, QStringList{Root.filePath("004 (2).png")});
        QCOMPARE(QImage(Root.filePath("004.png")), Before);
        // 압축 파일 안의 이름은 폴더 밖을 가리킬 수 없다. 책 이름의 배율은 대표 쪽의 크기로 셈한다.
        auto Outside = FromImage(Before, "1"); Outside.entry_ = QStringLiteral("../..\\C:/ a?/1.jpg");
        Options.folder_ = Root.filePath("cbz"); Options.container_ = "cbz"; Options.name_ = QStringLiteral("{이름}_x{배율}"); Options.sample_ = Before.size();
        ImageExportJob Archive({Outside}, Options, {}, "book"); QVERIFY(run(Archive));
        QCOMPARE(Archive.Report().files_, QStringList{Root.filePath("cbz/book_x2.cbz")});
        QZipReader Reader(Archive.Report().files_.front());
        QCOMPARE(Reader.fileInfoList().front().filePath, QStringLiteral("C_/a_/1.png"));
    }
    void exportFormats()
    {
        const auto Gray = Flat(QColor(90, 90, 90), {40, 30});
        auto Options = Plain({});
        const auto Saved = [&](const QImage& Image, const QString& Format) { Options.format_ = Format; return QImage::fromData(EncodeImageExport(Image, Options)); };
        QVERIFY(Saved(Gray, "png").isGrayscale());
        QCOMPARE(Saved(Gray, "png").format(), QImage::Format_Grayscale8);
        auto Clear = Flat(QColor(200, 30, 30, 0), {40, 30});
        QCOMPARE(Saved(Clear, "png").pixelColor(3, 3).alpha(), 0);
        QVERIFY(Saved(Clear, "jpeg").pixelColor(3, 3).lightness() > 250); // 투명한 곳은 흰 바탕
        QCOMPARE(Saved(Drawing({40, 30}), "webp").size(), QSize(40, 30));
        auto Wide = Drawing({40, 30}); Wide.setColorSpace(QColorSpace::DisplayP3);
        QCOMPARE(Saved(Wide, "png").colorSpace(), QColorSpace(QColorSpace::DisplayP3));
    }
    void exportBook()
    {
        QTemporaryDir Root;
        const auto Path = Root.filePath("원본 책.cbz");
        QStringList Names;
        {
            QZipWriter Zip(Path);
            for (int Page = 0; Page < 23; ++Page) {
                QByteArray Bytes; QBuffer Buffer(&Bytes); Buffer.open(QIODevice::WriteOnly);
                Flat(QColor::fromHsv(Page * 15, 200, 220), {60 + Page, 90}).save(&Buffer, "PNG");
                // QZipReader::fileData 는 UTF-8 이름을 이 컴퓨터의 코드 페이지로 읽어 한글 폴더의 내용을 못 찾는다. 한글 쪽은 제품의 책 읽기로 확인한다.
                Names << QString("%1/%2.png").arg(Page < 11 ? "1" : "2장").arg(Page, 3, 10, QChar('0'));
                Zip.addFile(Names.back(), Bytes);
            }
            Zip.close(); QCOMPARE(Zip.status(), QZipWriter::NoError);
        }
        const auto Book = OpenImageBook(Path); QVERIFY(Book.HasValue());
        QList<ImageExportSource> Items;
        for (int Page = 0; Page < Book.Value()->pages_.size(); ++Page) Items << ImageBookExportSource(Book.Value(), Page);
        auto Options = Plain(Root.filePath("out"));
        Options.container_ = "cbz"; Options.size_ = "percent"; Options.percent_ = 200; Options.format_ = "webp";
        ImageExportJob Job(Items, Options, {}, "원본 책");
        QSignalSpy Progress(&Job, &ImageExportJob::Progress);
        QVERIFY(run(Job));
        QVERIFY2(Job.Report().error_.isEmpty(), qPrintable(Job.Report().error_));
        QCOMPARE(Job.Report().saved_, 23); QCOMPARE(Job.Report().files_, QStringList{Root.filePath("out/원본 책.cbz")});
        QVERIFY(Progress.count() >= 1);
        // 다른 ZIP 읽기 코드와 제품의 책 읽기가 모두 순서 · 폴더 · 화소를 그대로 본다.
        QZipReader Reader(Job.Report().files_.front());
        QStringList Saved; for (const auto& Entry : Reader.fileInfoList()) Saved << Entry.filePath;
        auto Expected = Names; for (auto& Name : Expected) Name.replace(".png", ".webp");
        QCOMPARE(Saved, Expected);
        QCOMPARE(QImage::fromData(Reader.fileData(Saved[5])).size(), QSize(130, 180));
        const auto Again = OpenImageBook(Job.Report().files_.front()); QVERIFY(Again.HasValue());
        QCOMPARE(Again.Value()->pages_.size(), qsizetype(23));
        const auto Page = ReadImagePage(Again.Value(), 17); QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().image_.size(), QSize(154, 180));
        // 취소하면 만들던 책을 남기지 않는다.
        QSemaphore Started, Go;
        auto Slow = Items; const auto Read = Slow[4].read_;
        Slow[4].read_ = [&, Read](std::stop_token Stop) { Started.release(); Go.acquire(); return Read(Stop); };
        Options.folder_ = Root.filePath("cancelled");
        ImageExportJob Cancelled(Slow, Options, {}, "책");
        QSignalSpy Done(&Cancelled, &ImageExportJob::Finished);
        Cancelled.Start(); QVERIFY(Started.tryAcquire(1, 20000));
        Cancelled.Cancel(); Go.release();
        QVERIFY(Done.count() || Done.wait(20000));
        QVERIFY(Cancelled.Report().cancelled_); QCOMPARE(Cancelled.Report().saved_, 0);
        QVERIFY(QDir(Options.folder_).entryList(QDir::Files).isEmpty());
        // 저장하는 중에 탭이 닫혀도 기다렸다가 멈춘다.
        { ImageExportJob Closed(Items, Options, {}, "닫힘"); Closed.Start(); }
        QVERIFY(QDir(Options.folder_).entryList(QDir::Files).isEmpty());
    }
    void exportSceneAcrossPages()
    {
        const auto First = Drawing({200, 300}), Second = Flat(QColor(20, 120, 60), {100, 200});
        // 웹툰: 너비를 맞춰 이어 붙이면 둘째 그림은 두 배로 놓인다. 결과는 더 촘촘한 쪽의 화소 수를 따른다.
        const QList<ImageScenePart> Parts{{FromImage(First, "a"), QRect(20, 200, 160, 100), QRectF(20, 200, 160, 100)},
                                          {FromImage(Second, "b"), QRect(10, 0, 80, 50), QRectF(20, 300, 160, 100)}};
        QCOMPARE(ImageSceneSize(Parts), QSize(160, 200));
        const auto Scene = ImageSceneExportSource(Parts).read_({});
        QVERIFY(Scene.error_.isEmpty());
        QCOMPARE(Scene.image_.size(), QSize(160, 200));
        QCOMPARE(Largest(Scene.image_.copy(0, 0, 160, 100), First.copy(20, 200, 160, 100)), 0);
        QCOMPARE(Scene.image_.pixelColor(80, 150).green(), 120);
        const auto Single = ImageSceneExportSource({Parts[0]}).read_({});
        QCOMPARE(Largest(Single.image_, First.copy(20, 200, 160, 100)), 0);
    }

    void largeWindowsSettle_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("comic") << int(ImageReadingView::Comic);
        QTest::newRow("webtoon") << int(ImageReadingView::Webtoon);
    }
    void largeWindowsSettle()
    {
        // 4K 창에서 보정과 AI 를 켜면 화면과 앞뒤 쪽의 그림이 보관할 자리보다 크다. 서로 밀어내며 끝없이 다시 만들지 않아야 한다.
        QFETCH(int, mode);
        QTemporaryDir Root;
        for (int Page = 1; Page <= 8; ++Page) QVERIFY(Drawing({700, 1000}).save(Root.filePath(QString("%1.png").arg(Page))));
        const auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImageReadingView View; View.SetPrivate(true); View.resize(3840, 2160);
        View.Load(Book.Value()); View.SetMode(ImageReadingView::Mode(mode)); View.SetFit(mode == ImageReadingView::Webtoon ? 2 : 1); View.show();
        ImageAdjustment Value; Value.brightness_ = 10; Value.sharpness_ = 40; View.SetAdjustment(Value);
        QTRY_VERIFY_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1) == 0 && !View.IsBusy(), 30000);
        View.GoTo(2);
        QTRY_VERIFY_WITH_TIMEOUT(View.State()["presentedPage"].toInt(-1) == 2 && !View.IsBusy(), 30000);
        const auto Settled = [&] {
            const auto Before = View.State()["renderRequests"].toDouble();
            QTest::qWait(700);
            return !View.IsBusy() && View.State()["renderRequests"].toDouble() == Before;
        };
        bool Quiet = false;
        for (int Try = 0; Try < 20 && !Quiet; ++Try) Quiet = Settled();
        QVERIFY(Quiet);
    }
    void comicReloadsSavedUpscaleModel()
    {
        QTemporaryDir Root;
        QVERIFY(Drawing({360, 420}).save(Root.filePath("1.png")));
        const auto Book = OpenImageBook(Root.path());
        QVERIFY(Book.HasValue());
        ImageReadingView View;
        View.SetPrivate(true);
        auto& Upscale = ImageUpscaleSettings::Instance();
        QCOMPARE(Upscale.Options().model_, QStringLiteral("anime4k"));
        // 설정 창처럼 파일에만 저장해 기존 리더가 가진 선택과 다르게 만든다.
        for (const auto& Model : QStringList{"waifu2x", "anime4k"}) {
            AppSettings Preferences;
            Preferences.setValue("imageView/upscale/model", Model);
            Preferences.sync();
            QCOMPARE(Preferences.status(), QSettings::NoError);
            QVERIFY(Upscale.Options().model_ != Model);
            View.Load(Book.Value());
            QCOMPARE(Upscale.Options().model_, Model);
        }
    }
    void upscaleSettingsAreSeparate()
    {
        auto& Settings = ImageUpscaleSettings::Instance();
        QVERIFY(Settings.Enabled(true)); QVERIFY(!Settings.Enabled(false));
        QCOMPARE(Settings.Options().model_, QStringLiteral("anime4k")); QCOMPARE(Settings.Options().scale_, 3);
        QSignalSpy Changed(&Settings, &ImageUpscaleSettings::Changed);
        Settings.SetEnabled(false, true); Settings.SetEnabled(true, false); Settings.SetModel("waifu2x"); Settings.SetScale(4);
        QCOMPARE(Changed.count(), 4);
        Settings.Reload();
        QVERIFY(!Settings.Enabled(true)); QVERIFY(Settings.Enabled(false));
        QCOMPARE(Settings.Options().model_, QStringLiteral("waifu2x")); QCOMPARE(Settings.Options().scale_, 4);
    }
    void workspace_data()
    {
        QTest::addColumn<QString>("Kind");
        for (const auto* Kind : {"image", "comic", "webtoon"}) QTest::newRow(Kind) << QString(Kind);
    }
    // 보기 방식과 상관없이 보기 품질 · AI 업스케일 · 화질 보정 · 변환해서 저장이 같은 자리에 있고 실제로 화면을 바꾼다.
    void workspace()
    {
        QFETCH(QString, Kind);
        const bool Book = Kind != "image";
        QTemporaryDir Root;
        const auto Folder = Root.filePath("책");
        QVERIFY(QDir().mkpath(Folder));
        for (int Page = 1; Page <= 4; ++Page) QVERIFY(Drawing({360, 420}).save(Folder + QString("/%1.png").arg(Page)));
        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));
        Workspace.resize(1300, 900); Workspace.show();
        const auto Reply = Workspace.Handle({{"action", "open"}, {"path", Book ? Folder : Folder + "/1.png"}});
        QVERIFY(!Reply.contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Document(Workspace)["lifecycle"] == "ready", 20000);
        auto* Pane = Workspace.findChild<DocumentViewPane*>(); QVERIFY(Pane);
        auto* Reader = Pane->findChild<ImageReadingView*>(); auto* Image = Pane->findChild<QImageView*>();
        if (Book) { QVERIFY(Reader); Reader->SetMode(Kind == "webtoon" ? ImageReadingView::Webtoon : ImageReadingView::Comic); }
        ImageQualityTarget* Target = Book ? static_cast<ImageQualityTarget*>(Reader) : Image;
        QVERIFY(Target); QCOMPARE(Target->IsBook(), Book);
        const auto Busy = [&] { return Book ? Reader->IsBusy() : Image->IsRendering(); };
        QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);

        // 메뉴
        auto* Menu = Workspace.findChild<QMenu*>("documentViewMenu"); QVERIFY(Menu);
        emit Menu->aboutToShow();
        QStringList Shown; for (const auto* Action : Menu->actions()) if (Action->isVisible()) Shown << Action->text();
        for (const auto* Text : {"보기 품질", "AI 업스케일", "화질 보정"})
            QVERIFY2(std::any_of(Shown.begin(), Shown.end(), [&](const QString& Item) { return Item.startsWith(QString::fromUtf8(Text)); }), qPrintable(Text + QString(" : ") + Shown.join(" | ")));
        for (const auto* Name : {Book ? "readingMenu.export" : "imageMenu.export", "imageUpscaleButton", "imageQualityButton"}) { auto* Action = Pane->findChild<QAction*>(Name); QVERIFY2(Action && Action->isVisible(), Name); }

        // 화질 패널: 어느 방식에서든 열리고, 막대를 움직이면 바로 화면이 바뀐다.
        auto* Panel = Pane->findChild<ImageQualityPanel*>(); QVERIFY(Panel);
        QVERIFY(!Panel->isVisible());
        Pane->findChild<QAction*>("imageQualityButton")->trigger();
        QTRY_VERIFY(Panel->isVisible()); QCOMPARE(Panel->width(), ImageQualityPanel::PanelWidth);
        QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);
        auto& Settings = ImageUpscaleSettings::Instance();
        Settings.SetEnabled(Book, false);
        QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);
        auto* View = Target->SceneViewport(); QVERIFY(View);
        // 그림만 찍는다. 만화 위에 겹치는 읽기 도구 막대는 잠시 뒤 저절로 숨어 같은 그림을 다르게 만든다.
        const auto Screen = [&] {
            if (!Book) return View->grab().toImage();
            QImage Image(View->size(), QImage::Format_RGB32);
            Image.fill(Qt::black);
            View->render(&Image, {}, {}, QWidget::DrawWindowBackground);
            return Image;
        };
        // 패널을 연 직후에는 그림 칸의 크기가 한 번 더 바뀔 수 있다. 화면이 멈춘 뒤의 그림을 기준으로 삼는다.
        QImage Before;
        for (int Same = 0, Turn = 0; Same < 5 && Turn < 200; ++Turn) {
            const auto Now = Screen();
            Same = !Busy() && Now == Before ? Same + 1 : 0;
            Before = Now;
            QTest::qWait(100);
        }
        auto* Contrast = Panel->findChild<QWidget*>("imageAdjustment.contrast"); QVERIFY(Contrast);
        auto* Slider = Panel->findChild<QSlider*>("imageAdjustment.contrast.slider"); QVERIFY(Slider);
        Slider->setValue(Slider->maximum() / 2);
        QVERIFY(Target->Adjustment().contrast_ > 0);
        const auto Field = [&](const char* Id) {
            auto* Bar = static_cast<DocumentStatusBar*>(Workspace.findChild<QWidget*>("documentStatusBar"));
            if (Bar) for (const auto& Item : Bar->Fields()) if (Item.id_ == QLatin1String(Id)) return Item.text_;
            return QString();
        };
        QTRY_COMPARE(Field("adjustment"), ImageAdjustmentStatus(Target->Adjustment()));
        QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(Largest(Screen(), Before) > 10, 10000);
        Shot(&Workspace, Kind + "-panel");
        // 막대의 되돌리기
        auto* Reset = Panel->findChild<QToolButton*>("imageAdjustment.contrast.reset"); QVERIFY(Reset);
        Reset->click(); QVERIFY(Target->Adjustment().IsNeutral());
        const bool Restored = QTest::qWaitFor([&] { return !Busy() && Largest(Screen(), Before) == 0; }, 20000);
        if (const auto Folder = qEnvironmentVariable("HC_QUALITY_SHOTS"); !Restored && !Folder.isEmpty()) { Before.save(Folder + "/restore-before.png"); Screen().save(Folder + "/restore-after.png"); }
        QVERIFY(Restored);

        // 보기 품질: 고른 필터가 화면에 나온다.
        Target->SetQualityFilter("pixels");
        QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);
        // 상태 표시줄이 고른 필터를 따라온다.

        QTRY_VERIFY2(Field("resample").contains("픽셀 그대로"), qPrintable(Field("resample")));
        const auto Status = Target->QualityStatus();
        QCOMPARE(Status.filter_, QStringLiteral("pixels")); QCOMPARE(Status.source_, QSize(360, 420));
        if (Status.output_.width() > Status.source_.width()) QTRY_VERIFY(Largest(Screen(), Before) > 10);
        Target->SetQualityFilter("auto");

        // AI 업스케일: 장치가 있으면 화면이 원본보다 클 때 저절로 바뀐다.
        Settings.SetEnabled(Book, true);
        if (Status.output_.width() > Status.source_.width()) {
            const auto Expected = ImageUpscaler::Devices().isEmpty() ? ImageUpscaleState::NoDevice : ImageUpscaleState::Applied;
            QTRY_COMPARE_WITH_TIMEOUT(Target->QualityStatus().upscale_, Expected, 30000);
            QTRY_VERIFY_WITH_TIMEOUT(!Busy(), 20000);
            if (Expected == ImageUpscaleState::Applied) QVERIFY(Largest(Screen(), Before) > 5);
        } else QTRY_COMPARE_WITH_TIMEOUT(Target->QualityStatus().upscale_, ImageUpscaleState::LargeEnough, 20000);
        QTRY_COMPARE(Field("upscale"), ImageUpscaleStatus(Target->QualityStatus()));
        QTRY_VERIFY2(Field("resample").contains("자동"), qPrintable(Field("resample")));
        QTRY_COMPARE(Field("adjustment"), ImageAdjustmentStatus(Target->Adjustment()));
        Shot(&Workspace, Kind + "-upscaled");
        Workspace.Handle({{"action", "close"}, {"documentId", Reply["documentId"]}, {"discard", true}});
        QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(), 20000);
    }
    void plainImagesShareTheWindowValues()
    {
        QTemporaryDir Root;
        for (int Page = 1; Page <= 2; ++Page) QVERIFY(Drawing({300, 200}).save(Root.filePath(QString("%1.png").arg(Page))));
        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));
        Workspace.resize(1100, 800); Workspace.show();
        const auto Reply = Workspace.Handle({{"action", "open"}, {"path", Root.filePath("1.png")}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(Workspace)["lifecycle"] == "ready", 20000);
        auto* Image = Workspace.findChild<QImageView*>(); QVERIFY(Image);
        ImageAdjustment Value; Value.contrast_ = 30;
        Image->SetAdjustment(Value); Image->SetQualityFilter("lanczos3");
        Workspace.Handle({{"action", "command"}, {"command", "image.next"}});
        const auto Second = Workspace.Handle({{"action", "open"}, {"path", Root.filePath("2.png")}});
        QVERIFY(!Second.contains("error"));
        const auto Current = [&]() -> QImageView* { for (auto* View : Workspace.findChildren<QImageView*>()) if (View->isVisible()) return View; return nullptr; };
        QTRY_VERIFY_WITH_TIMEOUT(Current() && Document(Workspace)["lifecycle"] == "ready", 20000);
        QTRY_COMPARE(Current()->QualityFilter(), QStringLiteral("lanczos3"));
        QCOMPARE(Current()->Adjustment(), Value);
        QVERIFY(!Current()->isModified());
        Q_UNUSED(Reply);
    }
    void exportDialogWritesAScene()
    {
        // 임시 폴더의 그림은 사진 폴더에 저장하므로, 시험 자료를 실행 폴더에 둔다.
        QTemporaryDir Root(QCoreApplication::applicationDirPath() + "/image-quality-XXXXXX");
        const auto Folder = Root.filePath("웹툰");
        QVERIFY(QDir().mkpath(Folder));
        for (int Page = 1; Page <= 5; ++Page) QVERIFY(Drawing({400, 700}).save(Folder + QString("/%1.png").arg(Page)));
        DocumentWorkspaceWidget Workspace(Root.filePath("recovery"));
        Workspace.resize(1200, 850); Workspace.show();
        Workspace.Handle({{"action", "open"}, {"path", Folder}});
        QTRY_VERIFY_WITH_TIMEOUT(Document(Workspace)["lifecycle"] == "ready", 20000);
        auto* Pane = Workspace.findChild<DocumentViewPane*>(); QVERIFY(Pane);
        auto* Reader = Pane->findChild<ImageReadingView*>(); QVERIFY(Reader);
        Reader->SetMode(ImageReadingView::Webtoon);
        QTRY_VERIFY_WITH_TIMEOUT(!Reader->IsBusy(), 20000);
        QVERIFY(Pane->CanRunViewCommand("image.export"));
        Pane->RunViewCommand("image.export");
        auto* Dialog = Pane->findChild<ImageExportDialog*>(); QVERIFY(Dialog); QTRY_VERIFY(Dialog->isVisible());
        QCOMPARE(QDir::fromNativeSeparators(Dialog->findChild<QLineEdit*>("imageExport.folder")->text()), Folder + QStringLiteral("/변환"));
        auto* Model = Dialog->findChild<QComboBox*>("imageExport.model"); Model->setCurrentIndex(Model->findData("none"));
        auto* Size = Dialog->findChild<QComboBox*>("imageExport.size"); Size->setCurrentIndex(Size->findData("percent"));
        auto* Preview = Dialog->findChild<QWidget*>("imageExport.preview"); QVERIFY(Preview);
        auto* Facts = Dialog->findChild<QLabel*>("imageExport.facts");
        QTRY_VERIFY_WITH_TIMEOUT(Facts->text().contains(QStringLiteral("원본 400 × 700")) && Facts->text().contains(QStringLiteral("저장 800 × 1400")), 10000);
        // 전후 미리 보기 두 칸에 그림이 나온다.
        const auto Colors = [&] {
            const auto Image = Preview->grab().toImage();
            QSet<QRgb> Left, Right;
            for (int Y = 10; Y < Image.height() - 40; Y += 3) for (int X = 10; X < Image.width() / 2 - 10; X += 3) { Left.insert(Image.pixel(X, Y)); Right.insert(Image.pixel(X + Image.width() / 2, Y)); }
            return std::min(Left.size(), Right.size());
        };
        QTRY_VERIFY_WITH_TIMEOUT(Colors() > 100, 10000);
        Shot(Dialog, "export-now");

        // 쪽 번호
        auto* Range = Dialog->findChild<fm::ui::SegmentedControl*>("imageExport.range");
        auto* Pages = Dialog->findChild<QLineEdit*>("imageExport.pages");
        auto* Save = [&] { for (auto* Button : Dialog->findChildren<QPushButton*>()) if (Button->text().startsWith(QStringLiteral("저장(&S)"))) return Button; return static_cast<QPushButton*>(nullptr); }();
        QVERIFY(Range && Pages && Save);
        Range->setCurrentIndex(ImageExportDialog::Pages);
        QVERIFY(Pages->isVisible());
        Pages->setText("2-9"); QVERIFY(!Save->isEnabled());
        QVERIFY(Dialog->findChild<QLabel*>("imageExport.warning")->text().contains(QStringLiteral("1~5")));
        Pages->setText("2-3, 5"); QVERIFY(Save->isEnabled()); QCOMPARE(Dialog->Items().size(), qsizetype(3));

        // 장면 고르기: 창이 비켜나고 그림 위에서 끈다. 두 그림에 걸칠 수 있다.
        const auto Selector = [&] { return Pane->findChild<ImageSceneSelector*>("imageSceneSelector"); };
        Range->setCurrentIndex(ImageExportDialog::Scene);
        QVERIFY(Selector()); QTRY_VERIFY(!Dialog->isVisible());
        QVERIFY(Pane->PickingScene());
        QTest::keyClick(Selector(), Qt::Key_Escape);
        QTRY_VERIFY(Dialog->isVisible()); QVERIFY(!Pane->PickingScene());
        QCOMPARE(Range->currentIndex(), int(ImageExportDialog::Pages)); // 취소하면 이전 대상
        Range->setCurrentIndex(ImageExportDialog::Scene);
        QVERIFY(Selector());

        // 고르기 전에 굴리면 고른 영역도 보이는 부분을 따라간다.
        const auto Start = Selector()->Scene();
        for (int Step = 0; Step < 5; ++Step) {
            QWheelEvent Wheel({300, 300}, Selector()->mapToGlobal(QPointF(300, 300)), {}, {0, -120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(Selector(), &Wheel);
        }
        QTRY_VERIFY(!Reader->IsBusy());
        QVERIFY(Selector()->Scene().top() > Start.top() + 300);
        const auto Places = Reader->SceneSlices(QRectF(Reader->viewport()->rect()).translated(Reader->SceneOrigin()));
        QVERIFY(Places.size() >= 2);
        const auto Join = Places[0].shown_.bottom() - Reader->SceneOrigin().y();
        const QPoint From(int(Places[0].shown_.left()) + 40, int(Join) - 60), To(From.x() + 200, int(Join) + 90);
        QTest::mousePress(Selector(), Qt::LeftButton, {}, From);
        QTest::mouseMove(Selector(), (From + To) / 2); QTest::mouseMove(Selector(), To);
        QTest::mouseRelease(Selector(), Qt::LeftButton, {}, To);
        QCOMPARE(Selector()->Slices().size(), qsizetype(2));
        QVERIFY(std::abs(Selector()->Scene().width() - 200) <= 1 && std::abs(Selector()->Scene().height() - 150) <= 1);
        const auto Scene = Selector()->Scene();
        QTest::keyClick(Selector(), Qt::Key_Right);
        QVERIFY(Selector()->Scene().left() > Scene.left());
        // 고른 뒤에는 안을 끌면 옮기고, 굴려도 그림의 같은 자리를 지킨다.
        const auto Kept = Selector()->Scene();
        QWheelEvent Back({300, 300}, Selector()->mapToGlobal(QPointF(300, 300)), {}, {0, 120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(Selector(), &Back);
        QCOMPARE(Selector()->Scene(), Kept);
        const auto Middle = (Kept.center() - Reader->SceneOrigin()).toPoint();
        QTest::mousePress(Selector(), Qt::LeftButton, {}, Middle);
        QTest::mouseMove(Selector(), Middle + QPoint(10, 12));
        QTest::mouseRelease(Selector(), Qt::LeftButton, {}, Middle + QPoint(10, 12));
        QCOMPARE(Selector()->Scene().size(), Kept.size());
        QVERIFY(std::abs(Selector()->Scene().top() - Kept.top() - 12) < 1.5);
        Shot(&Workspace, "scene");
        QTest::keyClick(Selector(), Qt::Key_Return);
        QTRY_VERIFY(Dialog->isVisible());
        QCOMPARE(Range->currentIndex(), int(ImageExportDialog::Scene));
        const auto Expected = Dialog->Items().front().read_({}).image_;
        QVERIFY(!Expected.isNull() && Expected.height() > 100);
        QTRY_VERIFY_WITH_TIMEOUT(Facts->text().contains(QString("%1 × %2").arg(Expected.width()).arg(Expected.height())), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!Preview->property("busy").toBool(), 10000);
        Shot(Dialog, "export-scene");
        const auto Out = Root.filePath("결과");
        Dialog->findChild<QLineEdit*>("imageExport.folder")->setText(QDir::toNativeSeparators(Out));
        Size->setCurrentIndex(Size->findData("scale"));
        QSignalSpy Finished(Pane, &DocumentViewPane::ImageExportFinished);
        QTest::mouseClick(Save, Qt::LeftButton);
        QVERIFY(Finished.count() || Finished.wait(20000));
        const auto Files = QDir(Out).entryList(QDir::Files); QCOMPARE(Files.size(), qsizetype(1));
        QCOMPARE(Largest(QImage(Out + '/' + Files.front()), Expected), 0);
        QTRY_VERIFY(!Pane->findChild<ImageExportDialog*>());
        QCOMPARE(QDir(Folder).entryList(QDir::Files).size(), 5); // 원본 폴더는 그대로

        // 다음에 열면 마지막 값으로 시작한다.
        QCOMPARE(ImageExportOptions::Load().model_, QStringLiteral("none"));
        QCOMPARE(QDir::fromNativeSeparators(ImageExportOptions::Load().folder_), Out);
        Workspace.Handle({{"action", "close"}, {"documentId", Document(Workspace)["documentId"]}, {"discard", true}});
        QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(), 20000);
    }
    void missingEngineIsShown()
    {
        auto& Runtime = ImageUpscaleRuntime::Instance();
        const auto File = QDir(ImageUpscaleRuntime::Directory()).filePath(ImageUpscaleRuntime::Files().last().name_), Away = File + ".away";
        QVERIFY(QFile::rename(File, Away)); // 이미 불러온 DLL 도 이름은 바꿀 수 있다
        const auto Restore = qScopeGuard([&] { QFile::rename(Away, File); Runtime.Ensure(); });
        Runtime.Ensure();
        QCOMPARE(Runtime.Current(), ImageUpscaleRuntime::State::Missing);
        ImageQualityStatus Status; Status.upscale_ = ImageUpscaleState::EngineMissing;
        QCOMPARE(ImageUpscaleStatus(Status), QStringLiteral("AI 업스케일: waifu2x 엔진이 없음"));

        QTemporaryDir Root;
        DocumentSettingsDialog Preferences(Root.filePath("settings.json"), {});
        auto* Engine = Preferences.findChild<QLabel*>("upscaleEngineStatus"); auto* Again = Preferences.findChild<QPushButton*>("upscaleEngineRetry");
        QVERIFY(Engine && Again); QCOMPARE(Engine->text(), QStringLiteral("없음")); QVERIFY(Again->isHidden());
        ImageExportInput Input;
        Input.title_ = "그림"; Input.folder_ = Root.path();
        Input.now_ << ImageExportSource{"그림", {}, {}, 1, [](std::stop_token) { return ImageExportRead{Drawing({90, 60})}; }};
        ImageExportDialog Dialog(Input, nullptr);
        Dialog.show();
        auto* Model = Dialog.findChild<QComboBox*>("imageExport.model"); auto* Warning = Dialog.findChild<QLabel*>("imageExport.warning");
        auto* Save = [&] { for (auto* Button : Dialog.findChildren<QPushButton*>()) if (Button->text().startsWith(QStringLiteral("저장(&S)"))) return Button; return static_cast<QPushButton*>(nullptr); }();
        QVERIFY(Model && Warning && Save);
        const auto Pick = [&](const char* Id) { Model->setCurrentIndex(Model->findData(QString::fromLatin1(Id))); emit Model->activated(Model->currentIndex()); };
        Pick("none"); QTRY_VERIFY(Save->isEnabled()); QVERIFY(Warning->text().isEmpty());
        auto* Facts = Dialog.findChild<QLabel*>("imageExport.facts"); QVERIFY(Facts);
        QTRY_VERIFY_WITH_TIMEOUT(Facts->text().contains(QStringLiteral("90 × 60")), 10000);
        Pick("waifu2x"); QVERIFY(!Save->isEnabled()); QVERIFY(Warning->text().contains(QStringLiteral("waifu2x 엔진이 없음")));
        QTest::qWait(300); // 미리 보기도 안내로 바뀐다
        Shot(&Dialog, "export-engine-missing");
        // 다 받으면 저장이 저절로 풀리고, 엔진이 없어 필터로 그린 화면을 다시 그리게 알린다.
        ImageUpscaleSettings::Instance().SetModel("waifu2x");
        QSignalSpy Redraw(&ImageUpscaleSettings::Instance(), &ImageUpscaleSettings::Changed);
        QVERIFY(QFile::rename(Away, File));
        Runtime.Ensure();
        QCOMPARE(Runtime.Current(), ImageUpscaleRuntime::State::Ready);
        QCOMPARE(Redraw.count(), 1);
        QVERIFY(Save->isEnabled()); QVERIFY(Warning->text().isEmpty());
        QCOMPARE(Engine->text(), QStringLiteral("준비됨"));
        QVERIFY(ImageUpscaleStatus(Status).contains(QStringLiteral("엔진을 열지 못함")));
        if (qEnvironmentVariableIsSet("HC_QUALITY_SHOTS")) {
            for (QWidget* Page = Engine; Page && Page != &Preferences; Page = Page->parentWidget())
                if (auto* Stack = qobject_cast<QStackedWidget*>(Page->parentWidget())) Stack->setCurrentWidget(Page);
            Preferences.resize(1000, 900); Preferences.show(); QTest::qWait(200);
            Shot(&Preferences, "settings");
        }
    }
    void pagePicker()
    {
        QTemporaryDir Root;
        for (int Page = 1; Page <= 12; ++Page) QVERIFY(Drawing({120, 160}).save(Root.filePath(QString("%1.png").arg(Page))));
        const auto Book = OpenImageBook(Root.path()); QVERIFY(Book.HasValue());
        ImagePagePicker Picker(Book.Value(), {2, 3}, 0, false, nullptr);
        Picker.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Picker));
        auto* List = Picker.findChild<QListWidget*>("imagePages.list"); auto* Range = Picker.findChild<QLineEdit*>("imagePages.range");
        auto* Count = Picker.findChild<QLabel*>("imagePages.count"); QVERIFY(List && Range && Count);
        QCOMPARE(List->count(), 12); QCOMPARE(Range->text(), QStringLiteral("3-4")); QCOMPARE(Count->text(), QStringLiteral("2쪽 고름"));
        const auto Click = [&](int Row, Qt::KeyboardModifiers Keys = {}) {
            List->scrollToItem(List->item(Row));
            QTest::mouseClick(List->viewport(), Qt::LeftButton, Keys, List->visualItemRect(List->item(Row)).center());
        };
        Click(5); Click(8, Qt::ShiftModifier);
        QCOMPARE(Picker.Pages(), (QList<int>{2, 3, 5, 6, 7, 8})); QCOMPARE(Range->text(), QStringLiteral("3-4, 6-9"));
        Click(6); QCOMPARE(Range->text(), QStringLiteral("3-4, 6, 8-9"));
        Range->setFocus(); Range->selectAll(); QTest::keyClicks(Range, "1-2,12");
        QCOMPARE(Picker.Pages(), (QList<int>{0, 1, 11})); QCOMPARE(Range->text(), QStringLiteral("1-2,12"));
        Picker.findChild<QPushButton*>("imagePages.none")->click(); QVERIFY(Picker.Pages().isEmpty());
        Picker.findChild<QPushButton*>("imagePages.all")->click(); QCOMPARE(Picker.Pages().size(), qsizetype(12)); QCOMPARE(Range->text(), QStringLiteral("1-12"));
        // 작은 그림은 자리 그림을 대신한다.
        const auto Waiting = List->item(11)->icon().cacheKey();
        List->scrollToBottom();
        QTRY_VERIFY_WITH_TIMEOUT(List->item(11)->icon().cacheKey() != Waiting || List->item(0)->icon().cacheKey() != List->item(11)->icon().cacheKey(), 10000);
        QTest::qWait(300);
        Shot(&Picker, "pages");
    }
};
QTEST_MAIN(ImageQualityTests)
#include "tstImageQuality.moc"
