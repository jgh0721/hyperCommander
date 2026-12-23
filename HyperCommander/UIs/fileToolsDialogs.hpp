#pragma once
#include "dialogShell.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "UniqueLibs/renameMask.hpp"
#include "UniqueLibs/batchRenameJournal.hpp"
#include "UniqueLibs/renameJobController.hpp"
#include <QtWidgets>
#include <QFutureWatcher>
#include <functional>
#include "commonLibs/storage/entryIndex.hpp"
#include "commonLibs/operations/archiveOperation.hpp"
namespace fm::ui { class RenameComparisonView; class SegmentedControl; class MaskEdit; class RenamePlanView; class RenameStepStrip; class TokenPalette; }
namespace hc::ui {
class JobProgressRow;
class NewFileDialog final : public DialogShell {
public:
    explicit NewFileDialog(const QString& Folder, bool Supported, QWidget* Parent = nullptr);
    QString CreatedPath() const { return createdPath_; }
    bool OpenEditor() const;
    QString EditorProgram() const;
    QStringList EditorArguments() const;
    void SetProvider(std::shared_ptr<storage::IWritableStorage> Writer, storage::Locator Location,
        std::function<storage::Result<operations::JobHandle>(operations::PreparedJob)> Submit,
        std::function<void(const std::string&)> Cancel);
protected:
    void done(int Result) override;
    void accept() override;
    void reject() override;
    void closeEvent(QCloseEvent* Event) override;
private:
    void validate();
    QString folder_, createdPath_;
    bool supported_, busy_ = false;
    int type_ = 0;
    QLineEdit* name_;
    QCheckBox *bom_, *open_;
    QWidget* controls_;
    QComboBox* editor_;
    std::shared_ptr<storage::IWritableStorage> writer_;
    storage::Locator location_;
    std::function<storage::Result<operations::JobHandle>(operations::PreparedJob)> submit_;
    std::function<void(const std::string&)> cancel_;
    std::string jobId_;
};
class BatchRenameDialog final : public DialogShell {
public:
    struct ArchiveInput {
        operations::ArchiveOperationRequest request_;
        std::function<storage::Result<operations::JobHandle>(operations::ArchiveOperationRequest, bool)> submit_;
        // Answers once the panel has read the changed archive: the same request for the new
        // file without sources, or nothing when the panel does not show it any more.
        std::function<void(std::function<void(std::optional<operations::ArchiveOperationRequest>)>)> refresh_;
    };
    explicit BatchRenameDialog(const QStringList& Paths, bool Supported, QWidget* Parent = nullptr,
        std::shared_ptr<storage::ISelectionManifest> Selection = {}, filetools::RenameJobController* Jobs = nullptr,
        std::optional<ArchiveInput> Archive = {});
    ~BatchRenameDialog() override;
    std::function<void()> onChanged_;
    std::function<void(const std::string&)> onSubmitted_;
    // Panel selection order, first selected first. Entries it does not list follow in the scanned (display) order.
    void SetSelectionOrder(const QStringList& Paths);
    // A stored preset by name, or "!last" for the most recent rule set. False when there is none.
    bool ApplyPreset(const QString& Name);
    // rename/restoreLast: the most recent rule set when the setting is on.
    bool ApplyStartRules();
    // Command preset=…: plans without showing the dialog and submits in the background when the plan has
    // changes and no errors. False means the caller shows the dialog (errors, conflicts or nothing to do).
    bool RunWithoutDialog();
    static QJsonObject RulesToJson(const filetools::Rules& Rule);
    static filetools::Rules RulesFromJson(const QJsonObject& Object);
protected:
    void accept() override;
    void reject() override;
    void closeEvent(QCloseEvent* Event) override;
    void showEvent(QShowEvent* Event) override;
    void resizeEvent(QResizeEvent* Event) override;
    bool eventFilter(QObject* Watched, QEvent* Event) override;
private:
    void buildMaskRow();
    void buildRules();
    void buildPreview();
    void buildTokens();
    void buildFooter();
    void buildHeader();
    void setupTabOrder();
    void moveZone(int Delta);
    void updateLayout();
    void fitDefaultSize();
    void setControlsEnabled(bool Enabled);
    void applySelectionOrder();
    void computeStemLengths();
    void updateSummaryHeader();
    void preview(const QString& ExecutionError = {});
    void applyPlan(QList<filetools::RenameRow> Rows);
    void loadDates();
    void updateDescription();
    void updateTokens();
    void updatePresetState();
    void reloadPresets(const QString& Select = {});
    void savePreset(bool Overwrite);
    void applyRules(const filetools::Rules& Rule);
    void rememberRules();
    void nextError(int Direction);
    void setCounterOrder(int Order);
    void moveRow(int Source, int Delta);
    void exampleEdit(int Source, const QString& Leaf, int Mode);
    void showNameListMenu();
    void editAffixes();
    void done(int Result) override;
    void run(bool Undo, bool Background = false);
    void finish(const filetools::BatchResult& Result, const QList<filetools::RenameRow>& Plan, bool Undo);
    void beginRun(const QString& Stage);
    void endRun();
    void revealProgress();
    void showResult(bool Success, const QString& Text, const QString& Detail);
    void watch(const operations::JobHandle& Handle, std::function<void(const operations::JobResult&)> Finished);
    void finishArchive(const operations::JobResult& Result, const QStringList& Names);
    void notifyAuto();
    QList<int> currentOrder() const;
    filetools::Rules rules() const;
    QList<filetools::Entry> sources_;
    std::optional<ArchiveInput> archive_;
    QList<filetools::RenameRow> plan_, undo_;
    QHash<QString,meta::FileKey> tagKeys_;
    QList<filetools::MaskCatalogItem> tagTokens_;
    QSet<QString> existing_;
    QStringList selectionOrder_;
    QList<int> displayOrder_, manualOrder_;
    QSet<int> excluded_;
    QHash<int, QString> manual_;
    QHash<int, QPair<QString, QString>> affix_;
    fm::ui::MaskEdit *mask_ = nullptr, *extension_ = nullptr, *find_ = nullptr, *replace_ = nullptr;
    // Each field's compiled mask; the fields only paint the spans handed to them.
    QHash<const QObject*, filetools::MaskProgram> programs_;
    filetools::Entry sampleEntry_;
    filetools::MaskEnvironment sampleEnvironment_;
    QString sampleKey_;
    QPointer<fm::ui::MaskEdit> lastInput_, fixField_;
    filetools::MaskFix fixValue_;
    int diagnosticAt_ = 0;
    QList<int> stemLengths_, planRow_;
    const filetools::RenameRow* planRowOf(int Source) const;
    void compileField(fm::ui::MaskEdit* Field);
    const filetools::MaskProgram& programOf(const fm::ui::MaskEdit* Field) const;
    void showRows();
    QLineEdit* date_;
    QCheckBox *regex_, *sensitive_, *includeExtension_, *firstOnly_, *pairs_, *dateFallback_;
    fm::ui::SegmentedControl *nameCase_, *extensionCase_, *filter_, *modes_;
    QComboBox *preset_, *dateSource_, *counterOrder_, *conflict_;
    QSpinBox *start_, *step_, *digits_, *dateOffset_;
    QWidget *controls_, *maskRow_, *rulesPanel_, *previewPanel_, *tokenPanel_;
    fm::ui::RenameStepStrip* applyOrder_ = nullptr;
    QBoxLayout* columns_;
    QLabel *description_, *presetState_;
    QPushButton *fix_, *recent_, *nextError_, *orderButton_, *nameList_, *presetMenu_, *tokenToggle_, *historyButton_;
    QPushButton *undoButton_, *redoButton_;
    fm::ui::RenamePlanView* comparison_;
    fm::ui::TokenPalette* tokens_;
    QLabel* summary_;
    QList<QList<QWidget*>> zones_;
    QHash<int, QPointer<QWidget>> zoneFocus_;
    QJsonObject loadedPreset_;
    quint64 generation_ = 0;
    std::stop_source scanStop_, planStop_, metadataStop_;
    filetools::RenameJobController* jobs_;
    QPointer<QObject> jobOwner_;
    QString recordId_, pendingRecordId_, executionError_;
    std::string jobId_;
    QPushButton* background_;
    QStackedWidget* noteRow_;
    JobProgressRow* progress_;
    QEventLoop* autoLoop_ = nullptr;
    bool cancelWhenReady_ = false;
    bool metadataLoading_ = false, exifUsed_ = false;
    bool scanStarted_ = false, scanFailed_ = false, planReady_ = false, finished_ = false;
    // The size saved under the current key is the user's; otherwise the first show grows the window to its default.
    bool geometryRestored_ = false, defaultSized_ = false;
    QTimer* previewTimer_;
    bool ready_ = false, busy_ = false, undone_ = false, allowExecute_ = true, applying_ = false;
};
class RenameHistoryDialog final : public DialogShell {
public:
    explicit RenameHistoryDialog(filetools::RenameJobController* Jobs, QWidget* Parent = nullptr);
private:
    void reload();
    void select();
    void submit(int Action);
    bool active(const QString& Id) const;
    std::optional<operations::JobSnapshot> activeJob(const QString& Id) const;
    filetools::RenameJobController* jobs_;
    QPointer<QObject> jobOwner_;
    QTreeWidget* list_;
    fm::ui::RenameComparisonView* comparison_;
    QPushButton *undo_, *resume_, *restore_, *refresh_;
    QCheckBox* background_;
    QLabel* selectionSummary_;
    QList<filetools::RenameRecord> records_;
    quint64 generation_ = 0;
    bool loading_ = false;
};
}
