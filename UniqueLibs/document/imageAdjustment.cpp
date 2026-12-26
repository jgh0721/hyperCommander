#include "stdafx.h"
#include "imageAdjustment.hpp"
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
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtConcurrent>
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <optional>
#include <vector>

namespace hc::document
{
    namespace
    {
        const QString PresetKey = QStringLiteral("imageView/adjustmentPresets");
        QString Tr(const char* Text) { return QCoreApplication::translate("ImageAdjustment", Text); }
        // 확대해 볼 때는 원본 화소의 폭을 따라가되 계산량이 끝없이 늘지 않게 한다.
        double Sigma(double Radius, double Scale) { return .8 * Radius * std::clamp(Scale, 1., 4.); }
        std::vector<float> Gaussian(double Sigma, int Radius)
        {
            std::vector<float> Result(size_t(Radius) * 2 + 1);
            double Total = 0;
            for (int I = -Radius; I <= Radius; ++I) Total += std::exp(-I * I / (2 * Sigma * Sigma));
            for (int I = -Radius; I <= Radius; ++I) Result[size_t(I + Radius)] = float(std::exp(-I * I / (2 * Sigma * Sigma)) / Total);
            return Result;
        }
        template <class Function> void ForRows(int Height, bool Parallel, Function Work)
        {
            constexpr int Band = 64;
            const int Bands = (Height + Band - 1) / Band;
            const auto Run = [&](int Index) { Work(Index * Band, std::min(Height, (Index + 1) * Band)); };
            if (!Parallel || Bands < 4) { for (int I = 0; I < Bands; ++I) Run(I); return; }
            QList<int> Order(Bands);
            std::iota(Order.begin(), Order.end(), 0);
            QtConcurrent::blockingMap(Order, [&](int& Index) { Run(Index); });
        }
    }
    ImageAdjustment::ImageAdjustment()
    {
        const auto Value = hc::defaults::edit::ImageAdjustment();
        brightness_ = Value["brightness"].toDouble(); contrast_ = Value["contrast"].toDouble(); gamma_ = Value["gamma"].toDouble();
        sharpness_ = Value["sharpness"].toDouble(); radius_ = Value["radius"].toDouble(); threshold_ = Value["threshold"].toDouble();
        grayscale_ = Value["grayscale"].toBool(); invert_ = Value["invert"].toBool();
    }
    bool ImageAdjustment::IsNeutral() const
    {
        return brightness_ == 0 && contrast_ == 0 && gamma_ == 1 && sharpness_ == 0 && !grayscale_ && !invert_;
    }
    ImageAdjustment ImageAdjustment::Bounded() const
    {
        auto Value = *this;
        const auto Bound = [](double Number, double Low, double High, double Fallback) { return std::isfinite(Number) ? std::clamp(Number, Low, High) : Fallback; };
        Value.brightness_ = Bound(brightness_, -100, 100, 0);
        Value.contrast_ = Bound(contrast_, -100, 100, 0);
        Value.gamma_ = Bound(gamma_, .2, 5, 1);
        Value.sharpness_ = Bound(sharpness_, 0, 100, 0);
        Value.radius_ = Bound(radius_, .5, 3, 1);
        Value.threshold_ = Bound(threshold_, 0, 20, 1);
        return Value;
    }
    QStringList ImageAdjustment::Changes() const
    {
        const auto Signed = [](double Value) { return (Value > 0 ? QStringLiteral("+") : QString()) + QString::number(qRound(Value)); };
        QStringList Result;
        if (brightness_ != 0) Result << Tr("밝기 %1").arg(Signed(brightness_));
        if (contrast_ != 0) Result << Tr("대비 %1").arg(Signed(contrast_));
        if (gamma_ != 1) Result << Tr("감마 %1").arg(gamma_, 0, 'f', 2);
        if (sharpness_ != 0) Result << Tr("선명화 %1").arg(qRound(sharpness_));
        if (grayscale_) Result << Tr("회색조");
        if (invert_) Result << Tr("색 반전");
        return Result;
    }
    QJsonObject ImageAdjustment::Json() const
    {
        return {{"brightness", brightness_}, {"contrast", contrast_}, {"gamma", gamma_}, {"sharpness", sharpness_},
                {"radius", radius_}, {"threshold", threshold_}, {"grayscale", grayscale_}, {"invert", invert_}};
    }
    ImageAdjustment ImageAdjustment::FromJson(const QJsonObject& Object)
    {
        ImageAdjustment Value;
        Value.brightness_ = Object["brightness"].toDouble(Value.brightness_);
        Value.contrast_ = Object["contrast"].toDouble(Value.contrast_);
        Value.gamma_ = Object["gamma"].toDouble(Value.gamma_);
        Value.sharpness_ = Object["sharpness"].toDouble(Value.sharpness_);
        Value.radius_ = Object["radius"].toDouble(Value.radius_);
        Value.threshold_ = Object["threshold"].toDouble(Value.threshold_);
        Value.grayscale_ = Object["grayscale"].toBool(Value.grayscale_);
        Value.invert_ = Object["invert"].toBool(Value.invert_);
        return Value.Bounded();
    }
    ImageAdjustment ImageAdjustment::FromLegacy(const QJsonObject& Entry)
    {
        ImageAdjustment Value;
        Value.brightness_ = std::round(Entry["brightness"].toDouble(0) * 200);
        const double Contrast = Entry["contrast"].toDouble(1);
        Value.contrast_ = Contrast > 0 ? std::round(100 * std::log(Contrast) / std::log(3.)) : -100;
        Value.gamma_ = Entry["gamma"].toDouble(1);
        Value.sharpness_ = std::round(Entry["sharpness"].toDouble(0) * 60);
        Value.grayscale_ = Entry["grayscale"].toBool();
        Value.invert_ = Entry["invert"].toBool();
        return Value.Bounded();
    }
    QString ImageAdjustment::Key() const
    {
        if (IsNeutral()) return {};
        QString Key;
        for (const double Value : {brightness_, contrast_, gamma_, sharpness_, sharpness_ > 0 ? radius_ : 0., sharpness_ > 0 ? threshold_ : 0.})
            Key += QString::number(Value, 'g', 17) + QLatin1Char(':');
        return Key + (grayscale_ ? QLatin1Char('g') : QLatin1Char('c')) + (invert_ ? QLatin1Char('i') : QLatin1Char('n'));
    }
    int ImageAdjustment::Halo(double Scale) const
    {
        return sharpness_ > 0 ? std::min(MaxHalo, int(std::ceil(3 * Sigma(radius_, Scale)))) : 0;
    }
    void ImageAdjustment::Apply(QImage& Image, double Scale, bool Parallel, std::stop_token Stop) const
    {
        if (IsNeutral() || Image.isNull()) return;
        if (Image.format() != QImage::Format_RGBA8888) Image.convertTo(QImage::Format_RGBA8888);
        auto* Bits = Image.bits(); // 다른 그림과 나눠 쓰던 화소는 여기서 한 번만 갈라놓는다.
        if (!Bits) { Image = {}; return; } // 메모리가 모자라다.
        const auto Stride = Image.bytesPerLine();
        const int Width = Image.width(), Height = Image.height();

        std::array<uchar, 256> Tone;
        const double Slope = std::pow(3., contrast_ / 100), Offset = .5 + brightness_ / 200;
        for (int I = 0; I < 256; ++I) {
            double Value = std::pow(std::clamp((I / 255. - .5) * Slope + Offset, 0., 1.), 1 / gamma_);
            if (invert_) Value = 1 - Value;
            Tone[size_t(I)] = uchar(qRound(Value * 255));
        }
        const auto Luma = [](const uchar* Pixel) { return .2126f * Pixel[0] + .7152f * Pixel[1] + .0722f * Pixel[2]; };

        // 선명화는 밝기에만 건다. 색마다 따로 걸면 색 경계에 물든 테두리가 생긴다.
        const int Radius = Halo(Scale);
        const float Amount = float(sharpness_ / 50), Threshold = float(threshold_);
        const auto Weights = Radius > 0 ? Gaussian(Sigma(radius_, Scale), Radius) : std::vector<float>{};
        // 저장할 큰 그림에서도 흐린 밝기는 띠 하나와 그 위아래 Radius 줄만 들고 있는다.
        const int Band = Radius > 0 ? std::max(512, 2 * Radius) : Height;
        std::vector<float> Blurred(Radius > 0 ? size_t(std::min(Height, Band) + 2 * Radius) * Width : 0);
        for (int Top = 0; Top < Height && !Stop.stop_requested(); Top += Band) {
            const int Bottom = std::min(Height, Top + Band);
            const auto Soft = [&](int Row) { return Blurred.data() + size_t(Row - Top + Radius) * Width; };
            if (Radius > 0) {
                // 앞 띠에서 아래로 넘겨 계산한 줄을 이어 쓴다. 그 줄의 위쪽 화소는 이미 보정한 값으로 바뀌었다.
                if (Top > 0) std::copy_n(Blurred.data() + size_t(Band) * Width, size_t(2 * Radius) * Width, Blurred.data());
                const int From = Top > 0 ? std::min(Height, Top + Radius) : 0, To = std::min(Height, Bottom + Radius);
                ForRows(To - From, Parallel, [&](int First, int Last) {
                    std::vector<float> Line(size_t(Width) + 2 * size_t(Radius));
                    for (int Y = From + First; Y < From + Last; ++Y) {
                        const auto* Row = Bits + Y * Stride;
                        auto* Out = Line.data() + Radius;
                        for (int X = 0; X < Width; ++X) Out[X] = Luma(Row + 4 * X);
                        std::fill_n(Line.data(), Radius, Out[0]);
                        std::fill_n(Out + Width, Radius, Out[Width - 1]);
                        auto* Sum = Soft(Y);
                        std::fill_n(Sum, Width, 0.f);
                        for (int I = 0; I <= 2 * Radius; ++I) {
                            const float Weight = Weights[size_t(I)];
                            const auto* Source = Line.data() + I;
                            for (int X = 0; X < Width; ++X) Sum[X] += Weight * Source[X];
                        }
                    }
                });
            }
            ForRows(Bottom - Top, Parallel, [&](int First, int Last) {
                std::vector<float> Detail(Radius > 0 ? size_t(Width) : 0);
                for (int Y = Top + First; Y < Top + Last; ++Y) {
                    auto* Row = Bits + Y * Stride;
                    if (Radius > 0) {
                        // 세로 방향은 줄 단위로 더해 가며, 결과는 밝기에서 뺀 차이로 바꾼다.
                        std::fill(Detail.begin(), Detail.end(), 0.f);
                        for (int I = -Radius; I <= Radius; ++I) {
                            const float Weight = Weights[size_t(I + Radius)];
                            const auto* Source = Soft(std::clamp(Y + I, 0, Height - 1));
                            for (int X = 0; X < Width; ++X) Detail[size_t(X)] += Weight * Source[X];
                        }
                        for (int X = 0; X < Width; ++X) {
                            const float Difference = Luma(Row + 4 * X) - Detail[size_t(X)];
                            Detail[size_t(X)] = std::copysign(std::max(0.f, std::abs(Difference) - Threshold) * Amount, Difference);
                        }
                    }
                    for (int X = 0; X < Width; ++X) {
                        auto* Pixel = Row + 4 * X;
                        if (Radius > 0 && Detail[size_t(X)] != 0)
                            for (int C = 0; C < 3; ++C) Pixel[C] = Tone[size_t(std::clamp(int(std::lround(Pixel[C] + Detail[size_t(X)])), 0, 255))];
                        else
                            for (int C = 0; C < 3; ++C) Pixel[C] = Tone[Pixel[C]];
                        if (grayscale_) {
                            const auto Gray = uchar(std::lround(.2126f * Pixel[0] + .7152f * Pixel[1] + .0722f * Pixel[2]));
                            Pixel[0] = Pixel[1] = Pixel[2] = Gray;
                        }
                    }
                }
            });
        }
    }
    namespace
    {
        // 상태 표시줄이 스크롤할 때마다 묻는다. 설정 파일은 바뀌었을 때만 읽는다( 화면 스레드 전용 ).
        std::optional<QList<ImageAdjustmentPreset>>& KnownPresets()
        {
            static std::optional<QList<ImageAdjustmentPreset>> Presets;
            return Presets;
        }
    }
    void ReloadImageAdjustmentPresets() { KnownPresets().reset(); }
    QList<ImageAdjustmentPreset> ImageAdjustmentPresets()
    {
        if (KnownPresets()) return *KnownPresets();
        QList<ImageAdjustmentPreset> Result;
        for (const auto& [Name, Value] : hc::defaults::edit::ImageAdjustmentPresets()) Result.append({Name, ImageAdjustment::FromJson(Value), true});
        const auto Saved = QJsonDocument::fromJson(AppSettings().value(PresetKey).toString().toUtf8()).array();
        for (const auto& Item : Saved) {
            const auto Object = Item.toObject();
            const auto Name = Object["name"].toString().trimmed();
            if (!Name.isEmpty()) Result.append({Name, ImageAdjustment::FromJson(Object["value"].toObject()), false});
        }
        KnownPresets() = Result;
        return Result;
    }
    void SetUserImageAdjustmentPresets(const QList<ImageAdjustmentPreset>& Presets)
    {
        QJsonArray Items;
        for (const auto& Preset : Presets)
            if (!Preset.builtIn_) Items.append(QJsonObject{{"name", Preset.name_}, {"value", Preset.value_.Json()}});
        AppSettings Settings;
        Settings.setValue(PresetKey, QString::fromUtf8(QJsonDocument(Items).toJson(QJsonDocument::Compact)));
        ReloadImageAdjustmentPresets();
    }
    void SaveImageAdjustmentPreset(const QString& Name, const ImageAdjustment& Value)
    {
        auto Presets = ImageAdjustmentPresets();
        const auto Same = std::find_if(Presets.begin(), Presets.end(), [&](const auto& Preset) { return !Preset.builtIn_ && Preset.name_ == Name; });
        if (Same != Presets.end()) Same->value_ = Value; else Presets.append({Name, Value, false});
        SetUserImageAdjustmentPresets(Presets);
    }
    QString ImageAdjustmentName(const ImageAdjustment& Value)
    {
        if (Value.IsNeutral()) return {};
        for (const auto& Preset : ImageAdjustmentPresets()) if (Preset.value_.Key() == Value.Key()) return Preset.name_;
        return Tr("직접 조절");
    }
    QString ImageAdjustmentStatus(const ImageAdjustment& Value)
    {
        const auto Changes = Value.Changes();
        if (Changes.isEmpty()) return Tr("보정 없음");
        const auto Presets = ImageAdjustmentPresets();
        const auto Same = std::find_if(Presets.cbegin(), Presets.cend(), [&](const auto& Preset) { return Preset.value_.Key() == Value.Key(); });
        if (Same != Presets.cend()) return Tr("보정: %1").arg(Same->name_);
        return Changes.size() == 1 ? Tr("보정: %1").arg(Changes.first()) : Tr("보정: %1 외 %2").arg(Changes.first()).arg(Changes.size() - 1);
    }
}
