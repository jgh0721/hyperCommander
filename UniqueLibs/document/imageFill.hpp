#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImage>
#include <QList>
#include <QRect>
#include <QString>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>

namespace hc::document
{
    struct ImageFillHole
    {
        QRect area_;  // 원본 화소 좌표
        QImage mask_; // area_ 크기의 Grayscale8. 0이 아닌 곳만 채운다.
        // 있으면 mask_ 와 같은 꼴이다. 0이 아닌 곳은 모형에게만 가리고 결과에는 원본을 그대로 둔다. 로고와 겹친 대사처럼 지우면 안 되는 획이다.
        QImage kept_{};
    };
    struct ImageFillOptions
    {
        QString device_;        // ImageUpscaler::Devices() 의 id. 빈 글이면 가장 빠른 GPU
        bool processor_ = true; // GPU 를 쓸 수 없으면 프로세서로 계산한다.
        bool operator==(const ImageFillOptions&) const = default;
    };
    struct ImageFillResult
    {
        QImage image_;
        // image-fill-cancelled · -engine-missing · -model-missing · -no-device · -memory · -too-large · -failed
        QString error_;
        int tiles_ = 0;
        double milliseconds_ = 0; // 세션을 만드는 시간은 뺀다.
    };
    class ImageFiller final
    {
    public:
        // 뷰와 저장 작업( 화면 스레드 )만 소유한다. 화면에 쓸 그림은 ImageUpscaler::Pool() 에서 업스케일과 차례로 채운다.
        // Fill 은 여러 스레드에서 불러도 된다. 한 번에 하나씩 계산한다.
        static std::shared_ptr<ImageFiller> Shared();
        // 시험에서 추론만 바꿔 끼운다. 512×512, RGB 세 평면과 마스크 한 평면, 입출력 모두 0~1.
        using Inference = std::function<void(std::span<const float>, std::span<const float>, std::span<float>)>;
        explicit ImageFiller(Inference Predict = {});
        ~ImageFiller();
        ImageFillResult Fill(const QImage& Source, const QList<ImageFillHole>& Holes, const ImageFillOptions& Options, std::stop_token Stop);
        QString Prepare(const ImageFillOptions& Options, std::stop_token Stop);
        double TileMilliseconds() const;
        bool Slow() const;
    private:
        struct Private;
        std::unique_ptr<Private> d_;
    };
}
