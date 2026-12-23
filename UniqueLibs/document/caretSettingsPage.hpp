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
class QGridLayout;
class QLabel;
class QSpinBox;
class QStackedWidget;
namespace fm::ui { class SegmentedControl; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QList>
#include <QWidget>

namespace hc::document {

// 텍스트 편집기 › 캐럿 설정: 삽입 · 덮어쓰기 모드 and IME side by side, the preview below them.
class CaretSettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit CaretSettingsPage(QWidget* Parent);
    // The settings fields. Each object name is the JSON path of its value (documentViews/textView/caret*).
    const QList<QWidget*>& Fields() const { return fields_; }

private:
    class Preview;
    struct Mode {
        QString title_;
        QComboBox* shape_ = nullptr;
        QSpinBox* line_ = nullptr;
        QSpinBox* bar_ = nullptr;
        fm::ui::SegmentedControl* segments_ = nullptr;
        QStackedWidget* sizes_ = nullptr;
        QLabel *name_ = nullptr, *thickness_ = nullptr;
    };
    template<class T> T* field(T* Field, const char* Suffix);
    void addMode(QGridLayout* Grid, Mode& Target, const QString& Title, const char* Key);
    void refreshGlyphs();
    void refresh();

    QList<QWidget*> fields_;
    Mode insert_, overwrite_;
    QCheckBox *after_, *hidden_, *korean_, *selection_;
    QComboBox *hangul_, *language_, *theme_;
    QLabel *hangulName_, *languageName_;
    QList<QCheckBox*> programs_;
    Preview* preview_;
};

}
