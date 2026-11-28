#pragma once
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "commonLibs/document/epub/epubEditModel.hpp"
#include "commonLibs/document/epub/epubDraftStore.hpp"
#include "commonLibs/storage/storage.hpp"
#include "documentWebProcess.hpp"
#include "epubLineShifts.hpp"
#include "previewScrollSync.hpp"
#include "documentEditRange.hpp"
#include "commonLibs/document/textSnapshot.hpp"
#include "commonLibs/document/epub/epubSourceMap.hpp"
#include "documentStatusBar.hpp"
#include "documentStorageAdapter.hpp"
#include "documentToolPanel.hpp"
#include <QWidget>
#include <QFutureWatcher>
#include <QTimer>
#include <QPointer>
#include <QElapsedTimer>
#include <QJsonArray>
#include <atomic>
#include <optional>
#include <utility>
class QEvent;class QToolButton;class QProcess;class QTreeWidget;class QTreeWidgetItem;class QTreeView;class QTabBar;class QTabWidget;class QStackedWidget;
class QLabel;class QVBoxLayout;class QPushButton;class QSplitter;class QStackedLayout;class QTemporaryDir;class QLineEdit;class QMenu;class QAction;class QPlainTextEdit;class QTextView;class QModelIndex;
namespace hc::document {
class EpubProcessView;class EpubResourceModel;class EpubResourceFilter;class EpubSplitter;
class EpubSourceEditor final:public QWidget {
    Q_OBJECT
public:
    EpubSourceEditor(QByteArray Bytes,const QString& Path,QWidget* Parent=nullptr,const QByteArray& SourceHash={});
    ~EpubSourceEditor()override;
    QJsonObject Snapshot()const;
    QJsonObject Execute(const QJsonObject& Request);
    // Exact content fingerprint for explicit integrity operations, never the typing path.
    QByteArray Token()const;
    QByteArray RevisionToken()const;
    QByteArray SessionIdentity()const;
    std::function<QJsonArray()> CaptureSearchSources(const QString& Document) const;
    static QJsonArray BuildSearchSources(const epub::EditModel& Model, const QMap<QString, QByteArray>& Draft, const QString& Document);
    QString ApplySearchBatch(const QJsonArray& Changes);
    void SelectSearchRange(const QString& Resource, qint64 Start, qint64 Length);
    storage::Result<QByteArray> Export(const QString& Destination,bool SaveOriginal=false)const;
    bool CanUndo()const;bool CanRedo()const;void Undo();void Redo();
    bool IsReady()const{return ready_;}
    // HotExit (D9): the draft that holds the unsaved edits, whether it is current, and the per-book workspace flush.
    QString DraftPath()const{return recoveryPath_;}
    bool DraftCurrent()const{return !IsModified() || (!recoveryPath_.isEmpty() && draftWrittenToken_==RevisionToken());}
    bool DraftEnabled()const{return recoveryEnabled_;}
    void FlushWorkspace(){saveWorkspace();}
    bool IsModified()const;
    bool IsValidated()const{return ready_ && !draftReader_.isRunning() && !pendingRecovery_ && pendingRecoveryPath_.isEmpty() && !nativeValidating_ && !structuring_ && validatedToken_==RevisionToken() && !validatedBytes_.isEmpty() && checkerState_!="running" && standardValidationAccepted();}
    static QString RecoveryDirectory();
    void Commit(const QString& Path,const QByteArray& Bytes);
    bool PrepareSave(bool SaveAs);
    DocumentEncoder CaptureSave(const QString& Destination, bool SaveOriginal);
    void CommitSaved(const QString& Path, const QByteArray& Content, const QByteArray& Hash);
    void ReportSaveFailure(const QByteArray& Content, const QString& Error);
    bool CanPrepareSave()const{return ready_ && !structuring_ && !draftReader_.isRunning() && !pendingRecovery_ && pendingRecoveryPath_.isEmpty();}
    void ReloadValidationSettings();
    // Applies an already loaded documentViews.epubEditor section without reading the file.
    void ApplyValidationSettings(QJsonObject Section);
    void Checkpoint();
    void DiscardRecovery();
    void SetRecoveryEnabled(bool Enabled);
    void SetReadingLocator(QString Locator){recoveryLocator_=std::move(Locator);}
    void ConfigurePreview(const WebProcessRuntime& Runtime,int Chapter=-1);
    EpubProcessView* PreviewView()const{return previewView_;}
    void SetSourceVisible(bool Visible);
    bool IsSourceVisible()const;
    bool RequestPreviewClose();
    bool IsPreviewClosed()const;
    QTextView* SourceView()const{return text_;}
    // Scintilla ids of the validation marks in the source view (the minimap reads the same problems by line).
    static constexpr int DiagnosticIndicator=26,WarningMarker=10,ErrorMarker=11,DiagnosticMargin=3;
    QWidget* SourceInput()const;
    // Commands shared by the toolbar, menus, context menus and the workspace shortcut router.
    QList<QAction*> ToolbarActions()const;
    QList<QAction*> MenuActions()const;
    QWidget* StatusStrip()const;
    QList<DocumentStatusField> StatusFields()const;
    bool RunCommand(const QString& Id);
    bool CanRunCommand(const QString& Id)const;
    void SetShortcutBindings(const QJsonObject& Bindings);
    // 파일에서 찾기 docks as a tab of the problems panel while this book is edited (plan 8.7).
    // The editor never owns the panel: it hands it back before it is destroyed (SearchPanelReleased).
    void AttachSearchPanel(QWidget* Panel);
    QWidget* DetachSearchPanel();
    void SetSearchPanelTitle(const QString& Title);
    QWidget* AttachedSearchPanel()const{return searchPanel_;}
    // 도킹 작업 공간: 책 구조 · 문제 · EPUBCheck 출력 칸을 넘긴다(한 번만). 넘긴 뒤 패널 켜기 · 끄기는 도구 창을 연다 · 닫는다.
    QList<DocumentToolPanelItem> TakeToolPanels();
signals:void ToolPanelRequested(const QString& Kind);void SearchPanelReleased(QWidget* Panel);void StatusChanged();void Changed();void StateChanged();void SaveRequested(bool SaveAs);void PreviewCommitted();void EscapeRequested();void FullscreenRequested();void SearchRequested(const QString& Query);void HostCommandRequested(const QString& Id);
protected:bool eventFilter(QObject* Object,QEvent* Event)override;
private:
    void load(QByteArray Bytes);void validate(bool SaveAfter,bool Standard=false);void select();bool flush();void importImage();
    QMap<QString,QByteArray> draft()const;
    struct IdentitySnapshot;
    std::shared_ptr<IdentitySnapshot> identitySnapshot() const;
    void startIdentityWorker();
    void retainIdentityAfterFlush();
    void resetIdentityAfterLoad();
    mutable std::shared_ptr<IdentitySnapshot> identity_, identityNext_;
    std::shared_ptr<IdentitySnapshot> savedIdentity_;
    QHash<QByteArray, std::shared_ptr<IdentitySnapshot>> savingIdentities_;
    QFutureWatcher<std::shared_ptr<IdentitySnapshot>> identityWorker_;
    bool identityWorkerActive_ = false, identityLoading_ = false;
    quint64 sourceRevision_ = 0;
    mutable quint64 identitySourceRevision_ = 0;
    mutable QString identityEdition_;
    mutable QMap<QString,QByteArray> identityChanges_;
    mutable QByteArray identityBase_, identityReference_;
    void report(const QString& Text);void reportDraft(const QString& Text);void reportPreview(const QString& Text);
    // Layout, panels and commands.
    void setupLayout();void setupActions();void setupStatus();void setupProblems(QWidget* Panel);void setupResources(QWidget* Panel);
    struct WorkspaceRead {QJsonObject document_;QString error_;};
    struct WorkspaceState;
    static QFuture<WorkspaceRead> readWorkspace(QString FilePath,QString Source);
    void setupWorkspace();void saveWorkspace();bool restoreWorkspace();void scheduleWorkspace();
    std::shared_ptr<WorkspaceState> workspaceState_;QFutureWatcher<QString> workspaceWriter_;
    QTimer workspaceTimer_;QJsonObject workspacePositions_,workspaceSaved_,workspaceLastDocument_;
    QMap<QString,QByteArray> workspaceLastSources_;
    QString workspaceFile_,workspaceError_;bool workspaceRestoring_=false,workspaceRestored_=false;
    // Sessions written before "positionUnits" counted a leading BOM as one unit.
    bool workspaceLegacyUnits_=false;
    void alignPreview();
    void restoreLayout();void saveLayout();void applyOrientation(Qt::Orientation Value,bool Save=true);void setPanelVisible(const QString& Panel,bool Visible);
    QAction* action(const QString& Id)const;void updateActions();void updateStatus();
    // Resource tree, editor tabs and the source buffers.
    void refreshTree();void selectResource(const QString& Path);bool openResource(const QString& Path);QString mediaOf(const QString& Path)const;QString treeResource()const;
    void refreshTabs();void closeTab(int Index);void closeTabs(const QList<int>& Indexes);bool closeResource(const QString& Path,bool Ask);void revertResource(const QString& Path);
    QStringList openResources_;QSet<QString> touchedResources_;
    // Scintilla position helpers: model and draft positions stay UTF-16 offsets of the
    // decoded text, which has no leading BOM; bomBytes() is the BOM kept in the buffer.
    int toUtf16(qintptr Position)const;qintptr fromUtf16(int Offset)const;qintptr bomBytes()const;
    void invalidateSourceCache();
    const epub::SourceMap* sourceMap()const;
    mutable QByteArray sourceBytesCache_;mutable QString sourceTextCache_;
    mutable epub::SourceMap sourceMapCache_;
    mutable bool sourceBytesCached_=false,sourceTextCached_=false,sourceMapCached_=false,sourceMapValid_=false;
    mutable qint64 sourceReads_=0,sourceMapBuilds_=0;
    struct SourcePosition {qintptr byte_=-1;int utf16_=0;};
    mutable SourcePosition sourcePositions_[2];mutable qintptr sourceBom_=-1;
    QByteArray sourceBytes()const;QString sourceText()const;bool sourceModified()const;bool sourceShown()const;
    int sourcePosition()const;int sourceAnchor()const;void setSourceSelection(int Anchor,int Position,bool Reveal=true);
    // The view's top as a document line and a wrapped row inside it. Unlike a display
    // row number it means the same text at another wrap width.
    struct ScrollTop {int line_=0,subLine_=0;};
    int firstVisibleLine()const;int horizontalOffset()const;ScrollTop scrollTop()const;void setScroll(ScrollTop Top,int Offset);void setSourceReadOnly(bool ReadOnly);
    void focusSource();void insertSource(const QString& Text);
    struct StructureOutput {epub::EditModel model_;QString error_,selected_;};
    QFutureWatcher<StructureOutput> structureWorker_;std::shared_ptr<std::atomic_bool> structureCancel_;
    QString structureError_;bool structuring_=false;
    QJsonArray tocDraft_;QByteArray tocDraftToken_;
    void setupStructure();bool structure(QJsonObject Request);QJsonArray editableResources_;
    void refreshEditableResources();
    void refreshResources(const QString& Preferred);
    void addImageResource(const QString& Chapter={});void convertImageResource(const QString& Path);void addChapterResource(const QString& After={});QString nextChapterPath()const;void editNavigation();
    void renameResource(const QString& Path);void removeResource(const QString& Path);void moveChapter(const QString& Path,int Delta);
    void setupValidation();void nativeDiagnostic(const epub::EditOutput& Result);
    void setDiagnostics(QJsonArray Rows);bool selectDiagnostic(int Index);void markDiagnostics();
    bool standardValidationRequired()const;bool standardValidationAccepted()const;
    void startEpubCheck();void cancelEpubCheck(const QString& Reason);void finishEpubCheck(int Code,bool Normal);void stopEpubCheck();
    QJsonObject validationSnapshot()const;
    QProcess* checkerProcess_=nullptr;QTreeWidget* diagnostics_=nullptr;QPlainTextEdit* checkerOutput_=nullptr;QPointer<QWidget> searchPanel_;QTabWidget* problems_=nullptr;QLabel* problemsSummary_=nullptr;QWidget* problemsPanel_=nullptr;
    // 작업 공간에 넘긴 칸(이 편집기가 지울 때 함께 지운다). 문제 칸은 요약 줄과 검사 결과를 묶은 것이다.
    QList<QPointer<QWidget>> takenPanels_;bool panelsTaken_=false;
    QTimer checkerTimer_;QElapsedTimer checkerElapsed_;std::unique_ptr<QTemporaryDir> checkerDirectory_;
    QJsonObject checkerSettings_;QJsonArray diagnosticRows_;QByteArray checkerWorkToken_,checkerVerifiedToken_,checkerLog_;
    QString checkerSettingsFile_;
    // After a save the verdict display follows the policy its worker read, without a GUI-thread file read.
    void reloadValidationSettingsAsync();QFutureWatcher<std::optional<QJsonObject>> validationSettingsReader_;bool validationSettingsAgain_=false;
    QString checkerState_="idle",checkerReason_,checkerVersion_;bool checkerRequested_=false;QStringList problemFilter_;QString problemResource_;
    void setupRecovery();
    void modelLoaded(epub::EditModel Model);
    void refreshRecovery();
    void restoreRecovery(const QString& Path);
    void beginRecoveryRead(const QString& Path);
    void resetRecoverySession();
    void removeRecovery(const QString& Path);
    void protectSourcePath(const QString& Path);
    bool previewOwnerActive()const;
    // No preview exists or is being made. The first one is shown even when live preview is off.
    bool previewMissing()const{return !previewView_ && !previewCandidate_ && !previewWorker_.isRunning();}
    void suspendInactivePreview();
    QMap<QString,QByteArray> previewChanges()const;
    bool patchPreview();void finishPreviewPatch();
    // The helper keeps the text of each chapter it was sent (previewSource in HyperEpubWeb). Per chapter:
    // the revision it accepted and the buffer edits since then, so a patch carries only the changed bytes.
    struct PreviewSync {qint64 revision_=-1;qintptr document_=0;DocumentEditRange range_;};
    QHash<QString,PreviewSync> previewSync_;const EpubProcessView* previewSyncView_=nullptr;
    qint64 previewSourceRevision_=0,previewPatchRevision_=-1,previewPatchEdits_=0;QString previewPatchPath_;
    void previewSourceEdited(qint64 Position,qint64 Removed,qint64 Inserted);
    // After a patch with no edit since, the helper's text is compared with the buffer off the GUI thread.
    void verifyPreviewSource(const QString& Path,qint64 Revision,const QString& Sha256);
    QFutureWatcher<QByteArray> previewVerify_;QString previewVerifyPath_,previewVerifySha_;qint64 previewVerifyRevision_=-1,previewResyncs_=0;
    // A chapter the helper found invalid: the preview waits for the next edit instead of exporting the book.
    QByteArray previewPatchInvalid_;
    // A new export opened in the shown preview's helper, replacing its reader (EpubProcessView::Reload).
    bool reloadPreview(const QByteArray& Bytes);void finishPreviewReload();
    qint64 previewReloadSerial_=0,previewReloadRuns_=0;bool previewReloadPending_=false;QByteArray previewReloadToken_;
    QMap<QString,QByteArray> previewReloadChanges_;QString previewReloadEdition_;
    // Since the last reload began or took over: a focus loss then is repaired like a candidate's.
    QElapsedTimer previewReloadFocus_;
    QMap<QString,QByteArray> previewChanges_,previewWorkChanges_,previewCandidateChanges_,previewPatchChanges_;
    QString previewEdition_,previewWorkEdition_,previewCandidateEdition_;
    QByteArray previewPatchToken_,previewPatchRejected_;
    QMap<QString,qsizetype> previewPatchShiftCounts_;
    qint64 previewPatchSerial_=0,previewPatchRuns_=0;bool previewPatchPending_=false;
    QElapsedTimer previewPatchClock_,previewBuildClock_;
    qint64 previewExportMs_=0,previewReadyMs_=0;
    void requestPreview(bool Force=false);
    void showPreview(const QByteArray& Bytes);
    void admitPreview(EpubProcessView* Candidate);
    void retirePreview(EpubProcessView* View);
    void syncPreviewSource(bool Force=false);
    void previewContextRequest(EpubProcessView* View);
    void saveSourceState();void activateSource(const QByteArray& Data,const QString& Media);void releaseSource(const QString& Path);
    void locateSource(bool Reveal=false);bool selectPreviewSource(const QJsonObject& Anchor={});
    // Scroll synchronisation keeps the editing point, or its nearest visible row, at the same height in both panes.
    void setupScrollSync();bool scrollSyncActive()const;void syncPreviewScroll();void previewScrolled(const QJsonObject& Report);
    QJsonObject sourceScrollTarget(bool Revision)const;QJsonObject sourceAnchor(qintptr Position)const;void placeSourceLine(int Position,double Ratio);int spineIndex(const QString& Path)const;
    double toPreviewLine(double Line)const;double fromPreviewLine(double Line)const;void clearLineShifts();
    // The editor's side of scroll sync: when a preview report is followed, when the editor answers.
    PreviewScrollSync scrollFollow_;
    QTimer scrollRetryTimer_;qint64 previewScrollSeen_=-1,sourceScrollSerial_=0,previewCandidateScrollSerial_=-1;
    double lastScrollLine_=-1,lastScrollRatio_=-1;int lastScrollChapter_=-1;bool lastScrollEnd_=false,scrollSyncPending_=false;QElapsedTimer previewCandidateScrollClock_;
    // The source-map anchor names nodes of the previewed text; it is sent only while that is the current text.
    bool previewMatchesSource_=false;QJsonObject lastScrollTarget_;
    // Both panes share screen coordinates: viewOffset is the height below the preview frame's top.
    double previewViewOffset(double SourceY)const;double sourceYForViewOffset(double Offset)const;void placeSourceRow(qintptr Position,double Y);
    // A replacement preview re-requests the latest anchor at most this many times while input moves it.
    static constexpr int CandidateScrollRetries=3;int previewCandidateScrollRetries_=0;QTimer previewCandidateScrollTimer_;
    void editMetadata();void inspectImage(const QString& Path);void editImageProperties(const QJsonObject& Inspection);
    // Context menus and source tools.
    void showTreeMenu(const QPoint& Position);void showSourceMenu(const QPoint& Position);void showTabMenu(const QPoint& Position);void showProblemMenu(const QPoint& Position);
    struct ContextHints {QByteArray token_;int position_=-1;bool quickFix_=false,link_=false;};
    void setupContextHints();void scheduleContextHints();
    QTimer contextTimer_;QFutureWatcher<ContextHints> contextWorker_;bool contextWorkerActive_=false;
    QByteArray contextToken_;int contextPosition_=-1;ContextHints contextHints_;
    void quickFix();QJsonObject quickFixAt(int Position)const;QString linkAt(int Position)const;bool openLink();void wrapSelection(const QString& Tag);
    void findInResources(const QString& Text);void findSelectionInSource(const QString& Text);void copyPath(const QString& Path,bool Relative);
    void insertImageReference(const QString& Path);void exportResource(const QString& Path);void duplicateResource(const QString& Path);void importResources();
    // shifts_: line changes since the shown preview was built, so scroll positions map onto it.
    // line_/subLine_: ScrollTop of the buffer when it was last shown.
    struct SourceState {qintptr document_=0;QByteArray applied_;int position_=0,anchor_=0,line_=0,subLine_=0,offset_=0;quint64 serial_=0;QList<LineShift> shifts_;bool shiftsOverflow_=false;};
    QMap<QString,SourceState> sourceBuffers_;QString bufferResource_;quint64 bufferSerial_=0;
    QTimer sourceSyncTimer_;bool sourceSyncPending_=false,sourceSyncReveal_=false;int sourceSyncAttempts_=0;qint64 sourceSelectionSerial_=-1;qint64 contextRequestSerial_=-1;
    QFutureWatcher<QJsonObject> imageInspection_;QByteArray imageInspectionToken_;
    QJsonObject previewSnapshot()const;
    epub::EditOutput cachedExport_;QByteArray cachedExportToken_;
    QByteArray savedToken_;
    struct LoadOutput {epub::EditModel model_;std::optional<WorkspaceRead> workspace_;};
    epub::EditModel model_;QFutureWatcher<LoadOutput> worker_;
    QFutureWatcher<epub::EditOutput> validation_;QByteArray validationToken_,validatedToken_,validatedBytes_;bool saveAfter_=false,saveAsAfter_=true,nativeValidating_=false;
    std::shared_ptr<std::atomic_bool> cancel_,validationCancel_;
    qint64 exportRuns_=0,exportJoins_=0;
    QTextView* text_=nullptr;QLabel* image_=nullptr;QStackedWidget* sourceStack_=nullptr;QWidget* sourcePanel_=nullptr;QWidget* recoveryBar_=nullptr;QLabel* recoveryText_=nullptr;
    QString current_,error_,message_,draftMessage_,previewMessage_;QStringList protectedPaths_;QList<QByteArray> identities_;QByteArray baseToken_,reference_;
    bool ready_=false,updating_=false,sourceComposing_=false,commitRestore_=false,commitFocus_=false,sourceReadOnly_=false;
    bool bookUndoPriority_=false,bookRedoPriority_=false,recoveryDismissed_=false;
    QString commitResource_;int commitPosition_=0,commitAnchor_=0,commitHorizontal_=0;ScrollTop commitTop_;
    EpubResourceModel* resourceModel_=nullptr;EpubResourceFilter* resourceFilter_=nullptr;QTreeView* tree_=nullptr;QLineEdit* treeFilter_=nullptr;QLabel* treeSummary_=nullptr;QTabBar* tabs_=nullptr;
    QSplitter *outerSplitter_=nullptr,*workSplitter_=nullptr,*previewSplitter_=nullptr;QWidget *treePanel_=nullptr,*previewPanel_=nullptr;QTimer layoutTimer_;bool layoutRestored_=false;
    QMap<QString,QAction*> actions_;QList<QAction*> toolbarActions_,menuActions_;QMenu *validateMenu_=nullptr,*structureMenu_=nullptr,*draftMenu_=nullptr;
    QWidget* statusStrip_=nullptr;QLabel *statusValidation_=nullptr,*statusMessage_=nullptr,*statusDraft_=nullptr,*statusCaret_=nullptr,*statusFormat_=nullptr;QToolButton* statusProblems_=nullptr;
    struct DraftSession {std::atomic_bool cancelled_=false,discard_=false;};
    std::shared_ptr<DraftSession> draftSession_=std::make_shared<DraftSession>();
    QFutureWatcher<epub::DraftWrite> draftWriter_;
    QFutureWatcher<epub::DraftRead> draftReader_;
    QFutureWatcher<QList<epub::DraftInfo>> draftFinder_;
    QTimer draftTimer_;
    QString recoveryRoot_,sourcePath_,recoverySession_,recoveryPath_,recoveryLocator_,recoveryError_,pendingRecoveryPath_,readingRecoveryPath_,recoveredFrom_;
    QByteArray sourceHashAtOpen_,draftWrittenToken_,draftWritingToken_;QList<QPair<QString,QString>> recoveryEntries_;qint64 draftSavedAt_=0;
    std::optional<epub::DraftSnapshot> pendingRecovery_;
    bool recoveryEnabled_=hc::defaults::edit::ViewValue("textView/recoveryEnabled").toBool(),recoverySourceChanged_=false,recoveryReadingSourceChanged_=false,discardedRecovery_=false;
    QStackedLayout* previewStack_=nullptr;QLabel *previewChip_=nullptr,*previewChapterLabel_=nullptr;
    qint64 previewUpdatedAt_=0;
    std::optional<WebProcessRuntime> previewRuntime_;std::unique_ptr<QTemporaryDir> previewDirectory_;
    QFutureWatcher<epub::EditOutput> previewWorker_;QTimer previewTimer_;
    EpubProcessView *previewView_=nullptr,*previewCandidate_=nullptr;QList<QPointer<EpubProcessView>> previewRetiring_;
    std::shared_ptr<std::atomic_bool> previewCancel_;QByteArray previewWorkToken_,previewCandidateToken_,previewActiveToken_;
    // Content identity the current previewEpoch_ was opened for. Changed without a new identity
    // (flush on save or chapter switch) keeps the epoch and the preview work in flight.
    QByteArray previewEpochToken_;
    quint64 previewEpoch_=0,previewWorkEpoch_=0,previewCandidateEpoch_=0;bool previewClosing_=false,previewPending_=false,previewSyncing_=false;
    QString previewError_,previewSettings_;int previewChapter_=-1,previewPreferredChapter_=-1,previewRestoreChapter_=-1,previewWidth_=0;qint64 previewNavigationSerial_=-1,previewCandidateSerial_=-2;
    bool previewCandidateInputRequested_=false,previewRecoveryPosition_=false;
};
}
