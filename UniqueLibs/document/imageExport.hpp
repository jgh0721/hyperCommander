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
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <functional>
#include <memory>
#include <stop_token>
#include <thread>
#include <vector>
#include "imageAdjustment.hpp"
#include "imageWatermarkRepair.hpp"

namespace hc::document
{
    struct ImageBook;
    class ImageUpscaler;
    // 변환해서 저장 창의 값. 마지막에 쓴 값을 설정에 기억한다.
    struct ImageExportOptions
    {
        QString model_;         // anime4k · waifu2x · none( AI 없이 필터만 )
        int scale_ = 3;
        QString size_;          // scale( 키운 크기 그대로 ) · original( 키운 뒤 원본 크기로 줄인다 ) · width · height · box · percent
        int width_ = 0, height_ = 0;
        double percent_ = 100;
        bool watermark_ = false; // 만화 · 웹툰에서만 쓴다.
        bool aiFill_ = true;     // 되살릴 수 없는 곳을 AI 로 채운다.
        QString filter_;        // auto · lanczos3 · mitchellNetravali
        bool adjust_ = true;
        QString format_;        // png · jpeg · webp
        int quality_ = 92;
        QString container_;     // files · cbz
        QString name_, conflict_, folder_; // conflict: number · skip · overwrite
        // 아래 둘은 기억하지 않고 시작할 때 화면 스레드가 채운다.
        QString device_;        // AI 를 계산할 장치. 빈 글이면 가장 빠른 것
        QSize sample_;          // 책 이름의 {배율} 을 셈할 대표 쪽의 크기

        bool Enlarges() const { return model_ != QLatin1String("none"); }
        // 따로 받는 엔진( ImageUpscaleRuntime )이 있어야 한다
        bool NeedsEngine() const { return model_ == QLatin1String("waifu2x"); }
        // 만화용 LaMa 모델과 그 엔진이 있어야 한다
        bool NeedsFill() const { return watermark_ && aiFill_; }
        QJsonObject Json() const;
        static ImageExportOptions FromJson(const QJsonObject& Object);
        static ImageExportOptions Load();
        void Store() const;
        // 원본 Source 를 저장할 크기. 만들 수 없으면 빈 크기.
        QSize OutputSize(QSize Source) const;
        // 저장할 수 없는 까닭의 코드. 없으면 빈 글.
        QString Problem(QSize Source) const;
        int SideLimit() const { return format_ == QLatin1String("webp") ? 16383 : 65500; }
        // Name 은 원본 이름( 확장자 없이 ), Number 는 1부터 세는 쪽 번호.
        QString FileName(const QString& Name, int Number, int Count, QSize Source) const;
        QString Suffix() const { return format_ == QLatin1String("jpeg") ? QStringLiteral("jpg") : format_; }
    };
    struct ImageExportRead { QImage image_; QString error_, warning_; }; // warning: 손상된 파일에서 일부만 읽었다.
    struct ImageExportSource
    {
        QString name_;    // 확장자를 뺀 이름
        QString origin_;  // 원본 파일. 결과가 이 파일을 덮어쓰지 못하게 한다.
        QString entry_;   // 책 안의 이름( 폴더 포함 ). CBZ 에서 순서와 폴더를 지킨다.
        int number_ = 0;  // 1부터 세는 쪽 번호
        std::function<ImageExportRead(std::stop_token)> read_;
        std::shared_ptr<ImageBook> book_; // 고르지 않은 쪽의 파일도 결과가 덮어쓰지 못하게 한다.
        // 장면이면 걸친 쪽들과, 그 쪽들을 받아 장면 하나로 잇는 함수. 쪽을 고친 뒤에 이어야 워터마크를 쪽 전체에서 찾는다.
        std::vector<ImageExportSource> parts_;
        std::function<ImageExportRead(const std::function<ImageExportRead(int)>&, std::stop_token)> join_;
    };
    // 책의 한 쪽을 원본 크기로 읽는다.
    ImageExportSource ImageBookExportSource(const std::shared_ptr<ImageBook>& Book, int Page);
    // 화면에서 고른 장면: 한 쪽의 일부이거나, 이어진 여러 쪽에 걸친 부분이다.
    struct ImageScenePart
    {
        ImageExportSource source_;
        QRect region_;   // 원본 화소
        QRectF shown_;   // 화면 위의 자리. 서로의 배율과 놓인 방향만 쓴다.
    };
    ImageExportSource ImageSceneExportSource(const QList<ImageScenePart>& Parts);
    // 장면의 화소 수. 여러 쪽에 걸치면 가장 촘촘한 쪽의 배율로 맞춘다.
    QSize ImageSceneSize(const QList<ImageScenePart>& Parts);

    // 그림 하나( 장면이면 걸친 쪽 모두 )의 워터마크 보정. 읽기는 차례로, 고치기는 나란히, 채우기는 장치 하나로 하도록 단계를 나눈다.
    // 단계는 순서대로 부르되 저마다 다른 스레드여도 된다.
    class ImageExportRepair final
    {
    public:
        ImageExportRepair(ImageExportSource Source, std::shared_ptr<ImageWatermarkCleaner> Cleaner);
        void Read(bool Filling, std::stop_token Stop);
        void Repair(std::stop_token Stop);
        bool HasHoles() const;
        void Fill(ImageFiller& Filler, const QString& Device, std::stop_token Stop);
        ImageExportRead Original(std::stop_token Stop) const;
        ImageExportRead Result(std::stop_token Stop) const;
        int Repaired() const { return repaired_; } // 고친 곳. 채운 곳도 센다.
        int Filled() const { return filled_; }     // 그 가운데 AI 로 채운 곳
        int Covered() const { return covered_; }   // 완전히 가려져 AI 로 채워야 하는 곳
        int Kept() const { return kept_; }         // 밑에 글자가 있어 일부를 남긴 곳
        QString FillError() const { return fillError_; }
        QRect Area() const { return area_; }       // 처음 고친 곳. 장면이면 비어 있다.
    private:
        struct Part
        {
            int index_ = -1;
            ImageExportRead read_;
            std::optional<watermark::RepairTask> task_;
            watermark::RepairOutcome outcome_;
            QImage result_;
        };
        ImageExportRead joined(bool Repaired, std::stop_token Stop) const;
        const ImageExportSource source_;
        const std::shared_ptr<ImageWatermarkCleaner> cleaner_;
        std::vector<Part> parts_;
        int repaired_ = 0, filled_ = 0, covered_ = 0, kept_ = 0;
        QString fillError_;
        QRect area_;
    };

    // '3-8, 12' ↔ 0부터 세는 쪽 번호. 잘못 적었으면 빈 목록.
    QList<int> ParseImagePages(const QString& Text, int Count);
    QString FormatImagePages(QList<int> Pages);

    // 저장할 그림 하나를 만든다. 창의 미리 보기와 저장이 함께 쓴다. Upscaler 는 화면 스레드가 소유한 것을 빌려 준다.
    ImageExportRead RenderImageExport(ImageUpscaler& Upscaler, const QImage& Source, const ImageExportOptions& Options, const ImageAdjustment& Adjustment,
        std::stop_token Stop, const std::function<void(double)>& Progress = {});
    // 미리 보기: 결과의 Area 부분만 만든다.
    ImageExportRead RenderImageExportPart(ImageUpscaler& Upscaler, const QImage& Source, const QRect& Area, const ImageExportOptions& Options, const ImageAdjustment& Adjustment, std::stop_token Stop);
    QByteArray EncodeImageExport(QImage Image, const ImageExportOptions& Options, std::stop_token Stop = {});
    QString ImageExportErrorText(const QString& Code);

    struct ImageExportFailure { int item_ = 0; QString name_, error_; };
    struct ImageExportReport
    {
        int saved_ = 0, skipped_ = 0;
        QList<ImageExportFailure> failures_;
        QList<ImageExportFailure> warnings_; // 저장했지만 원본이 손상돼 일부만 담겼거나 가려진 곳을 채우지 못한 것
        QStringList files_;
        QString error_;       // 저장 폴더에 쓸 수 없는 것처럼 전체를 멈춘 까닭
        bool cancelled_ = false;
    };
    // 창을 닫은 뒤에도 이어지는 저장. 없애면 멈추고, 끝낸 파일은 남긴다.
    class ImageExportJob final : public QObject
    {
        Q_OBJECT
    public:
        // Cleaner 는 Options 가 워터마크 보정을 고른 때에만 쓴다.
        ImageExportJob(QList<ImageExportSource> Items, ImageExportOptions Options, ImageAdjustment Adjustment, QString BookName,
            std::shared_ptr<ImageWatermarkCleaner> Cleaner = {}, QObject* Parent = nullptr);
        ~ImageExportJob() override;
        // Filler 를 주지 않으면 화면과 같은 것을 쓴다.
        void Start(std::shared_ptr<ImageFiller> Filler = {});
        void Cancel();
        const QList<ImageExportSource>& Items() const { return items_; }
        const ImageExportOptions& Options() const { return options_; }
        const ImageAdjustment& Adjustment() const { return adjustment_; }
        QString BookName() const { return bookName_; }
        const std::shared_ptr<ImageWatermarkCleaner>& Cleaner() const { return cleaner_; }
        const ImageExportReport& Report() const { return report_; }
        int Count() const { return int(items_.size()); }
    signals:
        // RemainingMs 는 아직 모르면 -1.
        void Progress(double Fraction, int Done, qint64 RemainingMs);
        void Finished();
    private:
        void run(std::stop_token Stop);
        const QList<ImageExportSource> items_;
        const ImageExportOptions options_;
        const ImageAdjustment adjustment_;
        const QString bookName_;
        const std::shared_ptr<ImageWatermarkCleaner> cleaner_;
        QSet<QString> originals_; // 어떤 결과도 덮어쓰지 않을 파일
        ImageExportReport report_;
        // 작업 스레드가 마지막 소유자가 되지 않게 붙잡는다.
        std::shared_ptr<ImageUpscaler> upscaler_;
        std::shared_ptr<ImageFiller> filler_;
        std::unique_ptr<std::jthread> thread_;
    };
}
