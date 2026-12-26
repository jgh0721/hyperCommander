#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QGridLayout;
class QListWidget;
class QPushButton;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include "imageQuality.hpp"

namespace hc::document
{
    // 보고 있는 그림의 같은 부분을 보기 품질마다 나란히 보여 주고, 고른 품질을 바로 쓴다.
    class ImageQualityCompareDialog final : public QDialog
    {
        Q_OBJECT
    public:
        // Source 는 원본 화소, Scale 은 화면 화소 / 원본 화소( 가로 · 세로 ).
        ImageQualityCompareDialog(const QImage& Source, QSizeF Scale, const QString& Current, QWidget* Parent);
        QString Filter() const { return filter_; }
        // 원본 Source 를 Id 로 그린 결과. 창과 시험이 함께 쓴다.
        static QImage Render(const QImage& Source, QSizeF Scale, const QString& Id);
    private:
        class Sample;
        void choose(const QString& Id);
        QList<Sample*> samples_;
        QString filter_;
    };
    // 지금 값을 이름을 붙여 저장한다. 같은 이름이 있으면 바꿀지 묻는다.
    bool SaveImageAdjustmentAs(QWidget* Parent, const ImageAdjustment& Value);
    // 저장한 보정 모음의 이름 바꾸기 · 지우기.
    class ImageAdjustmentPresetDialog final : public QDialog
    {
        Q_OBJECT
    public:
        explicit ImageAdjustmentPresetDialog(QWidget* Parent);
    private:
        void fill(int Row);
        void rename();
        void erase();
        QListWidget* list_ = nullptr;
        QPushButton *rename_ = nullptr, *erase_ = nullptr;
    };
}
