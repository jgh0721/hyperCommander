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
#include <QMutex>
#include <QRect>
#include <QString>
#include <functional>
#include <memory>
#include <stdexcept>
#include <stop_token>

struct IDXGIAdapter1;
namespace hc::document
{
    struct ImageUpscaleError : std::runtime_error
    {
        explicit ImageUpscaleError(const char* Code) : std::runtime_error(Code) {}
    };
    // 한 번에 정확히 2배로 키우는 모델 하나. 결과의 화소는 Context 화소 안의 이웃만 읽는다.
    class ImageUpscaleEngine
    {
    public:
        virtual ~ImageUpscaleEngine() = default;
        virtual int Context() const = 0;
        // Core 는 Input 의 좌표. 그림 밖은 가장자리 화소로 채우며, 결과는 Core 의 두 배 크기다.
        QImage Double(const QImage& Input, const QRect& Core, std::stop_token Stop, const std::function<void(double)>& Progress = {});
    protected:
        virtual QSize coreTile() const = 0;
        // Tile 은 Core 조각의 Input 좌표. Output 은 그 조각의 왼쪽 위 화소를 가리킨다.
        virtual void run(const QImage& Input, const QRect& Tile, uchar* Output, qsizetype Stride) = 0;
    private:
        QMutex mutex_; // GPU 문맥과 DirectML 세션은 한 번에 한 스레드만 쓸 수 있다.
    };
    // DXGI 어댑터 목록. 소프트웨어 어댑터는 넣지 않으며 가장 빠른 것이 앞에 온다.
    struct ImageUpscaleAdapter { QString id_, name_; int index_ = -1; std::shared_ptr<IDXGIAdapter1> adapter_; };
    QList<ImageUpscaleAdapter> ImageUpscaleAdapters();
    // Adapter 가 없으면 Direct3D 의 소프트웨어 장치로 계산한다.
    std::unique_ptr<ImageUpscaleEngine> CreateAnime4kEngine(const ImageUpscaleAdapter* Adapter);
    // Adapter 가 없으면 프로세서로 계산한다.
    std::unique_ptr<ImageUpscaleEngine> CreateWaifu2xEngine(const ImageUpscaleAdapter* Adapter);
}
