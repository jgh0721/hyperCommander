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
#include <QObject>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QTimer>
#include <memory>
#include "imageAdjustment.hpp"
#include "imageUpscaler.hpp"
#include "imageUpscaleRuntime.hpp"

class QPainter;
class QWidget;
namespace hc::document
{
    // 모든 이미지 뷰가 함께 쓰는 AI 업스케일 설정. 켜고 끈 상태만 책( 만화 · 웹툰 )과 일반 이미지가 따로 가진다.
    class ImageUpscaleSettings final : public QObject
    {
        Q_OBJECT
    public:
        static ImageUpscaleSettings& Instance();
        bool Enabled(bool Books) const { return Books ? books_ : images_; }
        void SetEnabled(bool Books, bool On);
        void SetModel(const QString& Model);
        void SetScale(int Scale);
        const ImageUpscaleOptions& Options() const { return options_; }
        bool AiFill() const { return aiFill_; }
        void SetAiFill(bool On);
        bool Prefetch() const { return prefetch_; }
        bool ShowTool() const { return showTool_; }
        // 설정 창이 저장한 값을 다시 읽는다.
        void Reload();
    signals:
        void Changed();
        // waifu2x 를 받는 상태가 바뀌었다. 상태 글만 고치면 된다. 다 받으면 Changed 가 온다.
        void EngineChanged();
        void FillChanged();
    private:
        ImageUpscaleSettings();
        void store(const QString& Key, const QVariant& Value);
        bool read();
        bool aiFill_ = true;
        bool books_ = true, images_ = false, prefetch_ = true, showTool_ = true;
        ImageUpscaleOptions options_;
    };

    enum class ImageUpscaleState
    {
        Off,          // 이 보기 방식에서는 껐다
        Pending,      // 곧 시작하거나 방금 시작했다
        Working,      // 0.3초 넘게 계산하고 있다
        Applied,
        LargeEnough,  // 원본이 화면보다 크거나 같다
        Pixels,       // '픽셀 그대로'
        Animated,
        Editing,
        NoDevice,
        EngineMissing,
        Memory,
        Failed
    };
    ImageUpscaleState ImageUpscaleErrorState(const QString& Error);
    // 'waifu2x 엔진을 받는 중 · 43%'. 준비되었으면 빈 글
    QString ImageUpscaleEngineStatus();
    // 'AI 모델을 받는 중 · 43%'. AI 로 채울 준비가 되었으면 빈 글
    QString ImageFillEngineStatus();

    // 화면에 나온 그림 하나( 만화는 현재 쪽 )의 상태.
    struct ImageQualityStatus
    {
        QSize source_, output_;  // 원본과 화면의 화소 수
        QString filter_;         // 고른 필터
        QString applied_;        // 지금 쓰는 필터의 이름
        ImageUpscaleState upscale_ = ImageUpscaleState::Off;
        int scale_ = 0;          // 실제로 쓴 AI 배율
    };
    // '자동 · Lanczos3', '선명하게' 처럼 고른 필터를 사람이 읽는 말로 바꾼다.
    QString ImageFilterName(const QString& Id);
    // 상태 표시줄 칸
    QString ImageFilterStatus(const ImageQualityStatus& Status);
    QString ImageUpscaleStatus(const ImageQualityStatus& Status);

    enum class ImageCompare { Adjusted, Original, Split };

    // 고른 장면이 걸친 그림 하나. shown_ 은 내용 좌표( 뷰포트 좌표 + SceneOrigin ).
    struct ImageSceneSlice
    {
        int page_ = 0;
        QRect source_;   // 원본 화소
        QRectF shown_;
    };

    // 화질 패널 · 메뉴 · 상태 표시줄이 읽기 뷰와 일반 이미지 뷰를 같은 방법으로 다룬다.
    class ImageQualityTarget
    {
    public:
        virtual ~ImageQualityTarget() = default;
        // 책은 보정 값을 읽기 기록에 저장하고, 일반 이미지는 창을 닫을 때까지만 가지고 있는다.
        virtual bool IsBook() const = 0;
        virtual QString QualityFilter() const = 0;
        virtual void SetQualityFilter(const QString& Id) = 0;
        virtual ImageAdjustment Adjustment() const = 0;
        virtual void SetAdjustment(const ImageAdjustment& Value) = 0;
        virtual ImageCompare Compare() const = 0;
        virtual void SetCompare(ImageCompare Value) = 0;
        virtual ImageQualityStatus QualityStatus() const = 0;
        // 화면 가운데에 보이는 원본 화소. 보기 품질 비교 창이 쓴다.
        virtual QImage QualitySample(QSize Size) const = 0;
        // 장면 고르기: 그림이 놓인 위젯, 스크롤한 만큼, 내용 좌표의 Area 에 걸린 그림들( 읽는 순서 )
        virtual QWidget* SceneViewport() const = 0;
        virtual QPointF SceneOrigin() const = 0;
        virtual QList<ImageSceneSlice> SceneSlices(const QRectF& Area) const = 0;
        virtual void ScrollScene(double Distance) = 0;
    };

    // 일반 이미지의 보정 값과 보기 품질은 창( 최상위 위젯 )마다 하나다. 이미지를 넘기면 뷰가 새로 만들어진다.
    ImageAdjustment WindowImageAdjustment(const QWidget* View);
    void SetWindowImageAdjustment(QWidget* View, const ImageAdjustment& Value);
    QString WindowImageFilter(const QWidget* View); // 고른 적이 없으면 빈 글
    void SetWindowImageFilter(QWidget* View, const QString& Id);

    // 이미지를 넘길 때마다 뷰가 새로 만들어져도 GPU 자원을 다시 만들지 않도록 잠시 붙잡는다.
    class ImageUpscalerKeeper final : public QObject
    {
    public:
        explicit ImageUpscalerKeeper(QObject* Parent);
        void Hold();
    private:
        std::shared_ptr<ImageUpscaler> value_;
        QTimer timer_;
    };

    // '반반' 비교의 나눔선과 양쪽 이름표
    void PaintImageCompareLine(QPainter& Painter, const QRectF& Area);
}
