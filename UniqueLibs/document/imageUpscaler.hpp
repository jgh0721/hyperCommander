#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QList>
#include <QMutex>
#include <QString>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>
#include "imageResampler.hpp"

namespace hc::document
{
    struct ImageUpscaleOptions
    {
        QString model_ = "anime4k"; // anime4k · waifu2x
        int scale_ = 3;             // 2 · 3 · 4
        QString device_;            // 빈 글 = 가장 빠른 GPU, 그 밖에는 ImageUpscaler::Devices() 의 id
        // GPU 가 없을 때 프로세서로 계산한다. 화면 표시에는 느려서 쓰지 않고, 변환해서 저장할 때만 켠다.
        bool processor_ = false;
        QString Key() const { return model_ + QLatin1Char('x') + QString::number(scale_); }
    };
    struct ImageUpscaleDevice { QString id_, name_; };
    struct ImageUpscaleResult
    {
        QImage image_;
        // image-upscale-cancelled · -no-device · -engine-missing · -memory · -failed, 또는 리샘플러의 오류.
        QString error_;
        int scale_ = 0; // 실제로 쓴 배율. 메모리가 모자라면 고른 값보다 작다.
    };
    class ImageUpscaleEngine;
    // 원본을 2 · 3 · 4배로 키운다. 원본 좌표의 정해진 칸으로 나눠 계산하고 키운 칸을 기억하므로,
    // 확대 비율 · 필터를 바꾸거나 조금 스크롤해도 다시 계산하지 않는다.
    class ImageUpscaler final
    {
    public:
        // 뷰( 화면 스레드 )만 소유하며, 마지막 뷰가 닫히면 GPU 자원을 놓는다. Pool() 의 작업은 소유하지 않는다:
        // 작업 스레드가 마지막 소유자면 자기 자신이 끝나기를 기다리게 된다.
        static std::shared_ptr<ImageUpscaler> Shared();
        static std::shared_ptr<ImageUpscaler> Existing();
        ImageUpscaler();
        ~ImageUpscaler();
        static QList<ImageUpscaleDevice> Devices();
        static QString ModelName(const QString& Model);
        static QStringList Models();
        // 화면 조각 하나: 필요한 부분을 키운 뒤 Request 의 필터로 화면 크기에 맞춘다. 회전 · 기울임은 다루지 않는다.
        ImageUpscaleResult Render(const ImageRenderRequest& Request, const ImageUpscaleOptions& Options);
        // 원본의 Region 전체를 배율대로 키운다. 저장할 때 쓰며 칸을 기억하지 않는다.
        ImageUpscaleResult Enlarge(const QImage& Source, const QRect& Region, const ImageUpscaleOptions& Options, std::stop_token Stop,
            const std::function<void(double)>& Progress = {});
        // 화면용 계산은 GPU 하나를 차례로 쓴다.
        QThreadPool* Pool() const { return pool_.get(); }
        void ClearCache();
        static constexpr int Block = 1072;
    private:
        std::shared_ptr<ImageUpscaleEngine> engine(const ImageUpscaleOptions& Options);
        QImage block(const QImage& Source, const QRect& Core, const ImageUpscaleOptions& Options, std::stop_token Stop,
            const std::function<void(double)>& Progress);
        QImage block(const QImage& Source, const QRect& Core, int Scale, ImageUpscaleEngine& Engine, std::stop_token Stop,
            const std::function<void(double)>& Progress);
        struct Private;
        std::unique_ptr<Private> d_;
        std::unique_ptr<QThreadPool> pool_;
    };
}
