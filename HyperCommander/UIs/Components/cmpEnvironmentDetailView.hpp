#pragma once
#include "cmpView.hpp"
#include "commonLibs/system/environmentTypes.hpp"
#include <QPointer>
class CEnvironmentView;
class QFormLayout;
class QLabel;
class QTabWidget;
namespace fm::ui { class Button; class Label; }
namespace hc::environment { class EnvironmentValueEditor; }
class CEnvironmentDetailView final : public CViewT
{
    Q_OBJECT
public:
    explicit CEnvironmentDetailView(QWidget* Parent = nullptr);
    void SetSource(CEnvironmentView* Source);
    CEnvironmentView* Source() const;
    void Update();
    bool RequestClose();
    void CloseView() override;
    void EnsureKeyboardFocusOnView() const override;
    void ShowData(bool Focus = true);
    void ShowDescription();
    void SetBusy(bool Busy);
    void SaveFinished(const hc::environment::Value& Value, const QString& Error = {});
    hc::environment::EnvironmentValueEditor* Editor() const { return editor_; }
signals:
    void SaveRequested(const hc::environment::Value& Original, const hc::environment::Value& Draft);
    void FollowRequested();
private:
    void updateExpansion();
    QPointer<CEnvironmentView> source_;
    QLabel* title_;
    fm::ui::Label* notice_;
    QLabel* description_;
    QFormLayout* facts_;
    QLabel* stages_;
    QLabel* origin_;
    QTabWidget* tabs_;
    fm::ui::Button* edit_;
    hc::environment::EnvironmentValueEditor* editor_;
    QString shownId_;
    bool busy_ = false;
};
