#pragma once

/// 모듈
#include "text/currentLineStyle.hpp"

/// 선언 헤더파일들
class ScintillaQtDirectBackend;
class QCheckBox;
class QComboBox;
class QSlider;
class QLabel;
class QVBoxLayout;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

namespace hc::document {

class CurrentLineSettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit CurrentLineSettingsPage(QWidget* Parent);
    void Load(const QJsonObject& Text);
    QJsonObject Save() const { return style_.Save(); }
    void SetPreviewCaret(int Shape, int Width, int Height, bool Hidden);

protected:
    void showEvent(QShowEvent* Event) override;

private:
    void refresh();
    void updatePreview();
    void selectExample();
    CurrentLineStyle style_;
    QCheckBox *enabled_, *ruler_, *focused_, *selection_, *wrap_;
    QComboBox *preset_, *fill_, *shape_, *edge_, *tone_, *bar_, *gutter_, *number_, *inactive_, *theme_;
    QSlider *alpha_, *strength_;
    QLabel *amount_, *opacity_, *status_;
    QWidget* fields_;
    QVBoxLayout* previewLayout_;
    ScintillaQtDirectBackend* preview_ = nullptr;
    int caretShape_ = 1, width_ = 1, height_ = 2;
    bool hiddenCaret_ = false;
};

}
