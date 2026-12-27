#include "stdafx.h"
#include "imageQuality.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "core/AppSettings.h"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <chrono>
#include <cmath>
#include <tuple>
#include <QCoreApplication>
#include <QFontMetricsF>
#include <QPainter>
#include <QWidget>

namespace hc::document
{
    namespace
    {
        constexpr char AdjustmentProperty[] = "hc.imageAdjustment", FilterProperty[] = "hc.imageFilter";
        QString Tr(const char* Text) { return QCoreApplication::translate("ImageQuality", Text); }
    }
    ImageUpscaleSettings::ImageUpscaleSettings()
    {
        connect(&ImageUpscaleRuntime::Instance(), &ImageUpscaleRuntime::Changed, this, [this] {
            if (options_.model_ != QLatin1String("waifu2x")) return;
            // 엔진이 없어 필터로 그린 그림을 다시 그린다.
            if (ImageUpscaleRuntime::Instance().Current() == ImageUpscaleRuntime::State::Ready) emit Changed(); else emit EngineChanged();
        });
        read();
    }
    ImageUpscaleSettings& ImageUpscaleSettings::Instance()
    {
        static ImageUpscaleSettings Settings;
        return Settings;
    }
    bool ImageUpscaleSettings::read()
    {
        const AppSettings Settings;
        const auto Value = [&](const char* Name) { return Settings.value(QStringLiteral("imageView/upscale/") + QLatin1String(Name)); };
        const auto Before = std::tuple(books_, images_, prefetch_, showTool_, options_.Key(), options_.device_);
        aiFill_ = Settings.value("imageView/watermark/aiFill").toBool();
        books_ = Value("books").toBool(); images_ = Value("images").toBool();
        prefetch_ = Value("prefetch").toBool(); showTool_ = Value("showTool").toBool();
        options_.model_ = ImageUpscaler::Models().contains(Value("model").toString()) ? Value("model").toString()
            : hc::defaults::edit::ViewValue("imageView/upscale/model").toString();
        options_.scale_ = std::clamp(Value("scale").toInt(), 2, 4);
        options_.device_ = Value("device").toString();
        if (options_.model_ == QLatin1String("waifu2x") && (books_ || images_)) ImageUpscaleRuntime::Instance().Ensure();
        return Before != std::tuple(books_, images_, prefetch_, showTool_, options_.Key(), options_.device_);
    }
    void ImageUpscaleSettings::Reload()
    {
        const auto Device = options_.device_;
        const bool Previous = aiFill_;
        if (read()) emit Changed();
        if (Previous != aiFill_) ImageUpscaleRuntime::EnsureAll(aiFill_);
        if (Previous != aiFill_ || Device != options_.device_) emit FillChanged();
    }
    void ImageUpscaleSettings::store(const QString& Key, const QVariant& Value)
    {
        { AppSettings Settings; Settings.setValue(QStringLiteral("imageView/upscale/") + Key, Value); }
        Reload();
    }
    void ImageUpscaleSettings::SetAiFill(bool On)
    {
        { AppSettings Settings; Settings.setValue(QStringLiteral("imageView/watermark/aiFill"), On); }
        Reload();
    }
    void ImageUpscaleSettings::SetEnabled(bool Books, bool On) { store(Books ? QStringLiteral("books") : QStringLiteral("images"), On); }
    void ImageUpscaleSettings::SetModel(const QString& Model) { store(QStringLiteral("model"), Model); }
    void ImageUpscaleSettings::SetScale(int Scale) { store(QStringLiteral("scale"), Scale); }

    ImageUpscaleState ImageUpscaleErrorState(const QString& Error)
    {
        if (Error == QLatin1String("image-upscale-no-device")) return ImageUpscaleState::NoDevice;
        if (Error == QLatin1String("image-upscale-engine-missing")) return ImageUpscaleState::EngineMissing;
        if (Error == QLatin1String("image-upscale-memory")) return ImageUpscaleState::Memory;
        return ImageUpscaleState::Failed;
    }
    QString ImageUpscaleEngineStatus()
    {
        const auto& Runtime = ImageUpscaleRuntime::Instance();
        switch (Runtime.Current()) {
        case ImageUpscaleRuntime::State::Ready: return {};
        case ImageUpscaleRuntime::State::Downloading:
            return Runtime.Percent() < 0 ? Tr("waifu2x 엔진을 받는 중") : Tr("waifu2x 엔진을 받는 중 · %1%").arg(Runtime.Percent());
        case ImageUpscaleRuntime::State::Failed: return Tr("waifu2x 엔진을 받지 못함");
        case ImageUpscaleRuntime::State::Missing: break;
        }
        return Tr("waifu2x 엔진이 없음");
    }
    QString ImageFillEngineStatus()
    {
        using State = ImageUpscaleRuntime::State;
        const auto& Model = ImageUpscaleRuntime::FillModel();
        const auto& Engine = ImageUpscaleRuntime::Instance();
        if (Model.Current() == State::Ready && Engine.Current() == State::Ready) return {};
        if (Model.Current() == State::Downloading)
            return Model.Percent() < 0 ? Tr("AI 모델을 받는 중") : Tr("AI 모델을 받는 중 · %1%").arg(Model.Percent());
        if (Engine.Current() == State::Downloading) return Tr("AI 엔진을 받는 중");
        for (const auto* Part : {&Model, &Engine})
            if (Part->Current() == State::Failed) return Tr("AI를 쓸 수 없음 · %1").arg(Part->Error());
        return Model.Current() != State::Ready ? Tr("AI를 쓸 수 없음 · 모델 없음") : Tr("AI를 쓸 수 없음 · 엔진 없음");
    }
    QString ImageFilterName(const QString& Id)
    {
        if (Id.isEmpty() || Id == QLatin1String("auto")) return Tr("자동");
        if (Id == QLatin1String("lanczos3")) return Tr("선명하게");
        if (Id == QLatin1String("mitchellNetravali")) return Tr("부드럽게");
        for (const auto& Filter : ImageFilterRegistry::Filters()) if (Filter.id_ == Id) return Filter.label_;
        return Id;
    }
    QString ImageFilterStatus(const ImageQualityStatus& Status)
    {
        const auto Name = ImageFilterName(Status.filter_);
        const bool Automatic = Status.filter_.isEmpty() || Status.filter_ == QLatin1String("auto");
        if (!Status.source_.isEmpty() && Status.source_ == Status.output_ && Status.scale_ == 0) return Tr("보기 품질: %1 · 원래 크기").arg(Name);
        return Automatic && !Status.applied_.isEmpty() ? Tr("보기 품질: %1 · %2").arg(Name, Status.applied_) : Tr("보기 품질: %1").arg(Name);
    }
    QString ImageUpscaleStatus(const ImageQualityStatus& Status)
    {
        const auto& Options = ImageUpscaleSettings::Instance().Options();
        const auto Model = ImageUpscaler::ModelName(Options.model_);
        switch (Status.upscale_) {
        case ImageUpscaleState::Off: return Tr("AI 업스케일 끔");
        case ImageUpscaleState::Pending: return Tr("AI 업스케일: %1 %2배").arg(Model).arg(Options.scale_);
        case ImageUpscaleState::Working: return Tr("AI 업스케일: 처리 중…");
        case ImageUpscaleState::Applied:
            return Status.scale_ < Options.scale_ ? Tr("AI 업스케일: %1 %2배 · 메모리 부족").arg(Model).arg(Status.scale_)
                                                  : Tr("AI 업스케일: %1 %2배").arg(Model).arg(Status.scale_);
        case ImageUpscaleState::LargeEnough: return Tr("AI 업스케일: 켬 · 원본이 충분히 큼");
        case ImageUpscaleState::Pixels: return Tr("AI 업스케일: 픽셀 그대로라 쓰지 않음");
        case ImageUpscaleState::Animated: return Tr("AI 업스케일: 움직이는 이미지라 쓰지 않음");
        case ImageUpscaleState::Editing: return Tr("AI 업스케일: 편집 중이라 쓰지 않음");
        case ImageUpscaleState::NoDevice: return Tr("AI 업스케일: 쓸 수 없음 · GPU 없음");
        case ImageUpscaleState::EngineMissing: {
            const auto Engine = ImageUpscaleEngineStatus();
            return Engine.isEmpty() ? Tr("AI 업스케일: 쓸 수 없음 · 엔진을 열지 못함") : Tr("AI 업스케일: %1").arg(Engine);
        }
        case ImageUpscaleState::Memory: return Tr("AI 업스케일: 쓰지 않음 · 메모리 부족");
        case ImageUpscaleState::Failed: return Tr("AI 업스케일: 이 이미지는 처리하지 못함");
        }
        return {};
    }

    ImageAdjustment WindowImageAdjustment(const QWidget* View)
    {
        const auto Value = View->window()->property(AdjustmentProperty);
        return Value.isValid() ? ImageAdjustment::FromJson(Value.toJsonObject()) : ImageAdjustment{};
    }
    void SetWindowImageAdjustment(QWidget* View, const ImageAdjustment& Value)
    {
        View->window()->setProperty(AdjustmentProperty, Value == ImageAdjustment{} ? QVariant{} : QVariant(Value.Json()));
    }
    QString WindowImageFilter(const QWidget* View) { return View->window()->property(FilterProperty).toString(); }
    void SetWindowImageFilter(QWidget* View, const QString& Id) { View->window()->setProperty(FilterProperty, Id); }

    ImageUpscalerKeeper::ImageUpscalerKeeper(QObject* Parent) : QObject(Parent)
    {
        timer_.setSingleShot(true);
        timer_.setInterval(std::chrono::minutes(1));
        connect(&timer_, &QTimer::timeout, this, [this] { value_.reset(); });
    }
    void ImageUpscalerKeeper::Hold()
    {
        if (auto Value = ImageUpscaler::Existing()) { value_ = std::move(Value); timer_.start(); }
    }

    void PaintImageCompareLine(QPainter& Painter, const QRectF& Area)
    {
        const qreal X = std::round(Area.center().x());
        Painter.save();
        Painter.setRenderHint(QPainter::Antialiasing, false);
        Painter.fillRect(QRectF(X - 2, Area.top(), 4, Area.height()), QColor(0, 0, 0, 110));
        Painter.fillRect(QRectF(X - 1, Area.top(), 2, Area.height()), Qt::white);
        Painter.setRenderHint(QPainter::Antialiasing);
        const QFontMetricsF Metrics(Painter.font());
        for (const bool Before : {true, false}) {
            const auto Text = Before ? Tr("보정 전") : Tr("보정 후");
            const QSizeF Size(Metrics.horizontalAdvance(Text) + 16, Metrics.height() + 6);
            const QRectF Label(QPointF(Before ? X - 10 - Size.width() : X + 10, Area.top() + 10), Size);
            Painter.setPen(Qt::NoPen);
            Painter.setBrush(QColor(0, 0, 0, 170));
            Painter.drawRoundedRect(Label, 4, 4);
            Painter.setPen(Qt::white);
            Painter.drawText(Label, Qt::AlignCenter, Text);
        }
        Painter.restore();
    }
}
