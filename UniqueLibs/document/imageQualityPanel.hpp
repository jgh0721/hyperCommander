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
class QLabel;
class QPushButton;
class QToolButton;
namespace fm::ui { class SegmentedControl; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <QWidget>
#include <functional>
#include "imageQualityMenus.hpp"

namespace hc::document
{
    // 그림 옆에 붙는 화질 패널: 보기 품질 · AI 업스케일 · 화질 보정. 창을 막지 않고 바로 그림에 적용한다.
    // 값은 언제나 Target 이 가진다. 패널은 보여 주고 바꾸기만 한다.
    class ImageQualityPanel final : public QWidget
    {
        Q_OBJECT
    public:
        static constexpr int PanelWidth = 320;
        ImageQualityPanel(std::function<ImageQualityTarget*()> Target, ImageQualityCommand Command, QWidget* Parent);
        // 메뉴나 상태 표시줄에서 바꾼 값을 따라간다. 보이지 않을 때는 아무 일도 하지 않는다.
        void Refresh();
    signals:
        void CloseRequested();
    protected:
        void showEvent(QShowEvent* Event) override;
        bool eventFilter(QObject* Watched, QEvent* Event) override;
    private:
        class ValueRow;
        ValueRow* addRow(QWidget* Parent, double ImageAdjustment::*Member, const QString& Name, const QString& Label);
        void change(const std::function<void(ImageAdjustment&)>& Edit);
        void setCompare(int Index);
        void fillPresets();

        std::function<ImageQualityTarget*()> target_;
        ImageQualityCommand command_;
        QList<ValueRow*> rows_;
        QComboBox *filter_ = nullptr, *model_ = nullptr, *presets_ = nullptr;
        QLabel *applied_ = nullptr, *upscaleState_ = nullptr, *scope_ = nullptr;
        QCheckBox *upscale_ = nullptr, *grayscale_ = nullptr, *invert_ = nullptr;
        QWidget *upscaleOptions_ = nullptr, *detail_ = nullptr;
        QToolButton* detailToggle_ = nullptr;
        QPushButton* reset_ = nullptr;
        fm::ui::SegmentedControl *scale_ = nullptr, *compare_ = nullptr;
        QElapsedTimer originalHeld_;
        int compareBefore_ = 0;
        bool refreshing_ = false;
    };
}
