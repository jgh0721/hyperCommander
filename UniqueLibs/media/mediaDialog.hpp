#pragma once
#include "mediaConversion.hpp"
#include <QDialog>
#include <array>
#include <QSet>
class QComboBox;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QLabel;
class QSpinBox;
class QCheckBox;
class QTabBar;

namespace hc::media
{
class MediaDialog final : public QDialog
{
  public:
    MediaDialog(const QStringList &Paths, QWidget *Parent);
    std::function<void()> onStart_, onDismiss_;
    bool Deferred() const;
    bool event(QEvent *Event) override;
    void reject() override
    {
        if (onDismiss_)
            onDismiss_();
        else
            QDialog::reject();
    }
    std::vector<Output> TakeOutputs()
    {
        return std::move(outputs_);
    }

  private:
    void addFiles(const QStringList &Paths);
    void setMode();
    void setOperation();
    void setFormat();
    void showTracks();
    void setSource();
    void updateStart();
    Output settings() const;
    QString shownSource_;
    QMap<QString, Output> profiles_;
    QMap<QString, QString> operations_;
    void attach();
    void submit();
    QString directory(const QString &Source) const;
    QTabBar *tabs_;
    QComboBox *rate_, *channels_, *schedule_, *action_, *source_, *format_, *codec_, *encoder_;
    int pending_ = 0;
    QMap<QString, Input> linkedInputs_;
    QPushButton *linked_, *attach_, *start_;
    QLineEdit *folder_;
    QLabel *sourceLabel_, *message_, *heading_, *linkedName_, *encoderLabel_, *codecLabel_;
    QTableWidget *tracks_;
    QSpinBox *quality_, *bitrate_;
    QCheckBox *lossless_;
    std::array<std::vector<Input>, 3> inputsByTab_;
    QSet<QString> inputPaths_;
    std::vector<Input> &currentInputs();
    QMap<QString, std::vector<CueTrack>> cues_;
    QMap<QString, QList<bool>> enabledTracks_;
    std::vector<Output> outputs_;
};
} // namespace hc::media
