#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
namespace fm::ui { class SegmentedControl; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QTimer>
#include <memory>
#include <stop_token>
#include "imageExport.hpp"

namespace hc::document
{
    struct ImageExportInput
    {
        bool book_ = false;                 // 만화 · 웹툰( 쪽 ) / 일반 이미지( 파일 )
        QString title_;                     // 책이나 파일의 이름
        std::shared_ptr<ImageBook> pages_;  // 일반 이미지는 폴더를 읽은 뒤에 채운다.
        QString file_;                      // 일반 이미지의 파일. 비어 있으면 지금 이미지와 장면만 저장한다.
        int current_ = 0;
        QList<ImageExportSource> now_;      // 지금 쪽. 두 쪽을 펼쳐 보면 둘이다.
        QString folder_;                    // 처음 저장 폴더
        ImageAdjustment adjustment_;
        bool private_ = false;              // 시크릿 읽기에서는 고른 값을 기억하지 않는다.
        std::shared_ptr<ImageWatermarkCleaner> cleaner_; // 만화 · 웹툰의 워터마크 보정. 쓸 수 없으면 비어 있다.
        QString cleanerReason_;             // 쓸 수 없는 까닭
    };
    // 변환해서 저장. 값을 고르면 결과와 똑같은 화소를 미리 보여 준다. 저장은 창을 닫은 뒤 ImageExportJob 이 한다.
    class ImageExportDialog final : public QDialog
    {
        Q_OBJECT
    public:
        enum Range { Now, Scene, Pages, All };
        ImageExportDialog(ImageExportInput Input, QWidget* Parent);
        ~ImageExportDialog() override;
        ImageExportOptions Options() const;
        QList<ImageExportSource> Items() const;
        // 고른 장면. 비어 있으면 장면 고르기를 취소한 것이다.
        void SetScene(const QList<ImageScenePart>& Parts);
        void SelectRange(Range Value);
        ImageExportSource NowSource() const { return input_.now_.value(0); }
        // 미리 보기가 배운 표식을 저장할 때에도 그대로 쓴다.
        const std::shared_ptr<ImageWatermarkCleaner>& Cleaner() const { return input_.cleaner_; }
    signals:
        // 창이 비켜나고 그림 위에서 장면을 고른다. 끝나면 SetScene 을 부른다.
        void SceneRequested();
        void ExportRequested();
    protected:
        void accept() override;
        void done(int Result) override;
    private:
        class Preview;
        void build();
        void load(const ImageExportOptions& Options);
        void listFolder();
        void rangeChanged(int Index);
        void changed();
        void refresh();
        void showPart();
        QList<int> pages() const;
        QString problem() const;
        void openPreviewSource();
        ImageExportSource previewItem() const;
        void repairPreview();
        void fillPreview(const std::shared_ptr<ImageExportRepair>& Repair, const QString& Key);
        void showRepair(const ImageExportRepair& Repair, const QImage& Image, bool Filling);
        ImageExportInput input_;
        QList<ImageScenePart> scene_;
        QString preferredFolder_;
        QImage source_;             // 미리 보기가 쓰는 원본
        QImage repaired_;           // 그 원본의 워터마크를 고친 그림. 고친 곳이 없으면 비어 있다.
        QString repairKey_, repairText_;
        bool follow_ = true;        // 고친 곳을 미리 보기 한가운데에 둔다. 사용자가 그림을 끌면 그 자리를 지킨다.
        int sourceItem_ = -1;       // 그 원본이 지금 쪽( 0 )인지 장면( 1 )인지
        QTimer refresh_;
        std::shared_ptr<std::stop_source> stop_ = std::make_shared<std::stop_source>(), repairStop_ = std::make_shared<std::stop_source>();
        std::shared_ptr<ImageUpscaler> upscaler_;
        std::shared_ptr<ImageFiller> filler_;
        quint64 generation_ = 0;
        double cost_ = 0;           // 원본 백만 화소의 AI 계산 시간( ms )
        QString costKey_;
        int range_ = Now;
        bool loading_ = true; // 칸을 다 만들고 값을 채울 때까지 신호를 무시한다.
        fm::ui::SegmentedControl *target_ = nullptr, *scaleChoice_ = nullptr, *container_ = nullptr;
        QWidget *pagesRow_ = nullptr, *sceneRow_ = nullptr;
        QLineEdit *pagesText_ = nullptr, *folder_ = nullptr, *name_ = nullptr;
        QLabel *pagesCount_ = nullptr, *sceneText_ = nullptr, *facts_ = nullptr, *warning_ = nullptr, *example_ = nullptr;
        QPushButton *pick_ = nullptr, *save_ = nullptr;
        QComboBox *model_ = nullptr, *size_ = nullptr, *filter_ = nullptr, *format_ = nullptr, *conflict_ = nullptr;
        QSpinBox *width_ = nullptr, *height_ = nullptr, *quality_ = nullptr;
        QDoubleSpinBox* percent_ = nullptr;
        QLabel *times_ = nullptr, *qualityLabel_ = nullptr;
        QCheckBox *adjust_ = nullptr, *watermark_ = nullptr, *aiFill_ = nullptr; // 뒤의 둘은 만화 · 웹툰에만 있다.
        Preview* preview_ = nullptr;
    };
}
