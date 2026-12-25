#pragma once
#include "runtime/session.hpp"
#include "runtime/mergeWork.hpp"
#include "runtime/inputEditing.hpp"
#include "runtime/compareLanguage.hpp"
#include <QTimer>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QFutureWatcher>
#include <QFont>
#include <QVector>
#include <functional>
#include <QPointer>

class ScintillaEditBase;
class QTreeWidget;
class QTableView;
class QLabel;
class QSplitter;
class QAction;
class QCloseEvent;
class QComboBox;
class QTabWidget;
class QMenu;
namespace fm::ui { class ErrorPanel; }

namespace hc::compare
{
    // Application-owned indicator; separate from lexer styles, line marker 8,
    // and Scintilla's selection elements. Reserve other IDs for future search.
    inline constexpr int sourceDifferenceIndicator = 20;
    // Function definition names from structure analysis. Below the changed-line
    // text indicators (22..26), which therefore keep their glyph color.
    inline constexpr int functionNameIndicator = 18;
    class MergeController;
    class ChunkGutter;
    class ScrollSynchronizer;
    class MultiPaneAlignment;
    class FindBar;
    class OverviewBar;
    class DirectoryView;
    class DirectoryMergeDialog;
    class SaveRecoveryDialog;
    class SemanticView;
    class ExtensionView;
    class HexCompareView;
    class ComparisonPreviewView;
    class CompareWindow final : public QMainWindow
    {
    public:
        explicit CompareWindow(Request Input);
        ~CompareWindow() override;
        int ExitCode() const { return exitCode_; }
        void BindRequest(std::function<void(int)> Completed);
        void CancelRemoteRequest();
        void SaveWork(const QString& Path, bool ReplaceExisting = false);
        void LoadWork(const QString& Path);
        void RecoverWork(const QString& Path);
        void ImportDecisions(const QString& Path);
        void ExportDecisions(const QString& Path, bool ReplaceExisting = false);
        QJsonObject ReviewSession() const;
        static CompareWindow* OpenReviewSession(const QJsonObject& Session);
        void ExportReport(const QString& Path, bool ReplaceExisting = false);
    protected:
        void closeEvent(QCloseEvent* Event) override;
    private:
        void start(bool Preserve = false, bool Reintegrate = false);
        void openConnections(QStringList Ids, bool Preserve, bool Reintegrate);
        quint64 opening_ = 0;
        void setupReview();
        void openReview();
        void updatePairVisibility();
        void setupExchange(QMenu* Menu);
        void restoreReview();
        QJsonObject reviewOptions_, resume_;
        void setupInputEditing();
        void bindInputEditors();
        void invalidateInputComparison();
        void compareInputBuffers();
        void updateInputState();
        void saveInput(int Index);
        void applyInputChunk(std::uint64_t Id, std::uint64_t Revision, Resolution Choice);
        bool applySelectedChunk(ScintillaEditBase* Source, ScintillaEditBase* Target,
            std::intptr_t SourceBegin, std::intptr_t SourceEnd, std::intptr_t TargetBegin, std::intptr_t TargetEnd,
            std::uint64_t Id, std::uint64_t Revision);
        void inputUndo(bool Redo);
        bool busy() const;
        void transferWork(const QString& Path, bool Loading, bool ReplaceExisting, bool Decisions = false, bool RecoverText = false);
        void display();
        void finishComparison();
        void drainDirectory();
        QTimer directoryPump_;
        void prepareEditors();
        void tracePhase(const char* Phase) const;
        bool eventFilter(QObject* Watched, QEvent* Event) override;
        void markChanges(std::uint64_t Generation, std::size_t Change, std::size_t Offset);
        void selectVirtualChange(int Row);
        QElapsedTimer elapsed_;
        quint64 traceId_ = 0, decorationGeneration_ = 0;
        bool tracePaint_ = false, traceInput_ = false, finishing_ = false, awaitingResult_ = false;
        std::shared_ptr<void> editorReservation_;
        QVector<ScintillaEditBase*> prepared_;
        qsizetype loadingOffset_ = 0;
        QTableView* virtualChanges_ = nullptr;
        std::array<bool, 3> changedInputs_{};
        void applyPairView();
        const PairComparison* currentPair() const
        { return result_.completion_ == "Complete" && (!sourceEditing_ || (!sourcePending_ && sourceValid_)) ? result_.pairViews_[std::size_t(pairIndex_)].get() : nullptr; }
        void refresh(Result Value);
        void showBlocks();
        void openInputs();
        // 비교 실패(Carbon 시안 er-20 · er-21): 도구 모음 아래 알림 띠(공용 오류 패널) + 상태 줄 한 줄 요약.
        void showCompareError();
        void placeErrorBanner();
        void openDirectories(bool Three = false);
        void applyAppearance(bool SelectTheme = true);
        void saveAppearance();
        void syncThemeActions();
        void updateFormats();
        void rebuildMultiAlignment();
        void updateAlignmentView();
        void rebuildGutters();
        void updateGutters();
        void chooseGutter(std::uint64_t Id, std::uint64_t Revision, Resolution Choice);
        void applyInlineHighlights();
        void showSettings();
        void chooseFont(const QString& Role);
        void save();
        void chooseSide(int Index);
        void chooseBlock(Resolution Choice);
        void updateMerge();
        void navigateBlock(int Direction);
        void selectBlock();
        ScintillaEditBase* addPane(const QString& Title, const QString& Path, const QByteArray& Text, bool ReadOnly, const CompareLanguage& Language);
        CompareLanguageResolver paneLanguages() const;
        void setPaneLanguage(ScintillaEditBase* Editor, const CompareLanguage& Language);
        void applySyntax(const QString& Override, bool Reanalyze = true);
        // " · C++ (자동)" for the format label of pane Index.
        QString syntaxLabel(int Index) const;
        void applyFunctionMarks();
        void updateCurrentFunction(ScintillaEditBase* Editor);
        void syncSyntaxActions();
        Request request_;
        Result result_;
        QFutureWatcher<Result> watcher_;
        struct BufferComparison { Result result_; std::uint64_t generation_ = 0; };
        QFutureWatcher<BufferComparison> bufferWatcher_;
        QFutureWatcher<InputSaveResult> inputSaveWatcher_;
        QTimer bufferTimer_, directoryTimer_;
        bool directoryStreaming_ = false;
        bool notifyEqual_ = false;
        std::shared_ptr<std::atomic_bool> bufferCanceled_;
        std::uint64_t bufferGeneration_ = 0;
        bool sourceEditing_ = false, sourcePending_ = false, sourceValid_ = true;
        int activeInput_ = 0, savingInput_ = -1;
        QString inputError_, inputSaveError_;
        QVector<QAction*> inputSaveActions_;
        struct WorkTransfer { MergeWorkFile file_; QString path_, error_; bool loading_ = false, decisions_ = false; };
        QFutureWatcher<WorkTransfer> workWatcher_;
        struct ReportTransfer { ReportFile file_; QString path_, error_; };
        QFutureWatcher<ReportTransfer> reportWatcher_;
        QAction* exportReport_ = nullptr;
        QString workPath_;
        std::optional<storage::DestinationExpectation> workExpected_;
        std::shared_ptr<std::atomic_bool> canceled_ = std::make_shared<std::atomic_bool>(false);
        // This window's inputs in the resident source worker; requests copied from
        // another window must not reuse that window's documents.
        std::shared_ptr<SourceDocuments> sourceDocuments_;
        QVector<ScintillaEditBase*> editors_;
        ScintillaEditBase* output_ = nullptr;
        MergeController* merge_ = nullptr;
        ScrollSynchronizer* scroll_ = nullptr;
        MultiPaneAlignment* multi_ = nullptr;
        FindBar* find_ = nullptr;
        OverviewBar* overview_ = nullptr;
        DirectoryView* directory_ = nullptr;
        QPointer<DirectoryMergeDialog> directoryMerge_;
        QPointer<SaveRecoveryDialog> recoveryDialog_;
        QAction* recoveryAction_ = nullptr;
        SemanticView* semantic_ = nullptr;
        QTabWidget* details_ = nullptr;
        QWidget* sources_ = nullptr;
        ExtensionView* extensionView_ = nullptr;
        HexCompareView* hexPreview_ = nullptr;
        ComparisonPreviewView* comparisonPreview_ = nullptr;
        QSplitter* panes_ = nullptr;
        QTreeWidget* changes_ = nullptr;
        QLabel* state_ = nullptr;
        QLabel* inlineStatus_ = nullptr;
        QLabel* alignmentStatus_ = nullptr;
        QAction* save_ = nullptr;
        QAction* openFiles_ = nullptr;
        QAction* openFolders_ = nullptr;
        std::function<void(int)> completed_;
        QAction* saveWork_ = nullptr;
        QAction* loadWork_ = nullptr;
        QAction* recoverWork_ = nullptr;
        QAction* reintegrate_ = nullptr;
        QAction* importDecisions_ = nullptr;
        QAction* exportDecisions_ = nullptr;
        QAction* cancel_ = nullptr;
        QAction* undo_ = nullptr;
        QAction* redo_ = nullptr;
        QAction* baseChoice_ = nullptr;
        QAction* syncScroll_ = nullptr;
        QAction* alignRows_ = nullptr;
        QAction* alignAll_ = nullptr;
        QAction* inlineHighlights_ = nullptr;
        QAction* showOverview_ = nullptr;
        QAction* pairSelectorAction_ = nullptr;
        QComboBox* pairSelector_ = nullptr;
        int pairIndex_ = 0;
        QVector<QAction*> blockActions_;
        QVector<QAction*> wholeActions_;
        QVector<QAction*> findActions_;
        QVector<QAction*> encodingActions_;
        std::array<QMenu*, 3> encodingMenus_{};
        fm::ui::ErrorPanel* errorBanner_ = nullptr;
        // 실패했을 때의 FILE 머리 줄(시안 er-20 · er-21) — 본문 없는 머리 칸. 다음 display() 가 칸과 함께 지운다.
        QList<QPointer<QWidget>> failureHeaders_;
        int errorSide_ = 0;
        QVector<QAction*> syntaxActions_;
        QVector<QLabel*> formatLabels_;
        QVector<QLabel*> functionLabels_;
        QVector<ChunkGutter*> gutters_;
        QFont uiFont_, listFont_, textFont_;
        QString themeMode_ = "product";
        bool dark_ = false, dirty_ = false, unresolved_ = false, closing_ = false, saving_ = false;
        bool refreshing_ = false;
        int exitCode_ = 3;
    };
}
