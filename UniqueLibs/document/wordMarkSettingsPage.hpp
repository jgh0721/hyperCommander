#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일
#include "text/WordMarkSettings.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class ScintillaQtDirectBackend;
class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QPushButton;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QList>
#include <QWidget>
#include <array>

namespace hc::document {

// 텍스트 편집기 › 단어 강조: 같은 단어 강조 and 색 표시 side by side, the preview below them.
class WordMarkSettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit WordMarkSettingsPage(QWidget* Parent);
    // The textView/wordMarks object.
    void Load(const QJsonObject& Data);
    QJsonObject Save() const { return style_.ToJson(); }

protected:
    void showEvent(QShowEvent* Event) override;

private:
    void refresh();
    void createPreview();
    void updatePreview();

    WordMarkSettings style_;
    QCheckBox *occurrence_, *occurrenceCase_, *occurrenceWord_, *occurrenceMap_;
    QCheckBox *markCase_, *markWord_, *markMap_, *markBar_;
    QComboBox *target_, *shape_, *markShape_, *theme_;
    QPushButton* ink_;
    std::array<QPushButton*, WordMarkSettings::SlotCount> colors_{};
    QLabel* note_;
    QHBoxLayout* previewLayout_;
    ScintillaQtDirectBackend* preview_ = nullptr;
};

}
