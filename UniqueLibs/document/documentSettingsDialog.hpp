#pragma once
#include <QDialog>
#include <QColor>
#include <QJsonObject>
#include <QMap>
class QAction;
class QLabel;
class QWidget;
class QComboBox;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QVBoxLayout;
class ScintillaQtDirectBackend;
namespace hc::epub::poc {class ReadingSettings;}
namespace hc::document::recovery { struct Policy; }
namespace hc::document {
class CurrentLineSettingsPage;
class SearchHighlightPage;
class WordMarkSettingsPage;
class DocumentSettingsDialog final : public QDialog {
    Q_OBJECT
public:
    explicit DocumentSettingsDialog(QString Path, const QList<QAction*>& Actions, QWidget* Parent = nullptr, const QString& InitialShortcutScope = {});
    bool Apply(bool ResolveConflicts = false);
    // Selects a category: "common", "recovery", "text", "shortcuts", "epub", "markdown", "rst", "image".
    void ShowPage(const QString& Key);
signals:
    // '최근 항목 지우기': the workspace owns the recent list and confirms before clearing.
    void ClearRecentRequested();
    void RecoveryManagerRequested();
    void PreferencesSaved();
    void ShortcutsValidated();
protected:
    void showEvent(QShowEvent* Event) override;
private:
    // 기본 크기에서 가장 넓은 페이지도 가로로 잘리지 않게 처음 보일 때 창을 넓힌다.
    void fitDefaultWidth();
    bool fitted_ = false;
    void loadControls();
    void validateShortcuts();
    QJsonObject values() const;
    void populateCaretPage(QVBoxLayout* Layout);
    void populateTextColorPage(QVBoxLayout* Layout);
    void loadTextColors();
    QString textColorMode() const;
    void refreshTextColorRows();
    void refreshTextColorPreview();
    QColor textDraftColor(const QString& Key) const;
    QString path_;
    QJsonObject base_, initial_, imported_;
    QMap<QString, QWidget*> controls_;
    QMap<QString, QAction*> actions_;
    QLabel* error_;
    bool valid_ = false;
    QJsonObject textColors_, legacyTextColors_;
    QComboBox* colorTheme_ = nullptr;
    QComboBox* colorLanguage_ = nullptr;
    QTableWidget* colorTable_ = nullptr;
    CurrentLineSettingsPage* currentLinePage_ = nullptr;
    SearchHighlightPage* searchPage_ = nullptr;
    WordMarkSettingsPage* wordMarkPage_ = nullptr;
    ScintillaQtDirectBackend* colorPreview_ = nullptr;
    hc::epub::poc::ReadingSettings* epubSettings_=nullptr;
    // 세션 · 복구: usage of <config>/recovery under the retention values currently chosen (not yet applied).
    void refreshRecoveryUsage();
    recovery::Policy recoveryPolicy() const;
    QString recoveryRoot_;
    QTableWidget* recoveryUsage_ = nullptr;
    QLabel* recoveryMeter_ = nullptr;
    QLabel* recoveryStatus_ = nullptr;
    QProgressBar* recoveryBar_ = nullptr;
    QPushButton* recoveryPurge_ = nullptr;
    quint64 recoveryGeneration_ = 0;
};
}
